find_package(Threads REQUIRED)

add_executable(coop_server_tests
  ../main.cpp
  session_test.cpp
  boss_parts_test.cpp
  heroes_villains_test.cpp
  options_test.cpp
  loopback_test.cpp
  relay_test.cpp
  ban_list_test.cpp
  known_players_test.cpp
  player_id_test.cpp
  upnp_test.cpp
  nat_test.cpp
  nat_loopback_test.cpp
  pcp_test.cpp
  test_delay_test.cpp
  console_out_test.cpp
  bind_guard_test.cpp
  exit_line_test.cpp
)
# upnp_test runs a fake router on its own thread.
target_link_libraries(coop_server_tests PRIVATE coop_server_lib doctest::doctest coop_warnings Threads::Threads)
# session_test.cpp holds so many tests that MSVC runs out of object sections (C1128) without /bigobj.
if(MSVC)
  target_compile_options(coop_server_tests PRIVATE /bigobj)
endif()
coop_add_doctests(coop_server_tests)

# The real program starts, listens on a free port and stops by itself. Every test that starts a listener gives
# --bind 127.0.0.1: a program that listens on all addresses makes Windows Defender Firewall ask about its path.
add_test(NAME server_starts_and_stops COMMAND coop_server --port 0 --bind 127.0.0.1 --password test-pass --run-for-ms 200)
# Every session has a join password (it also encrypts): none is refused.
add_test(NAME server_refuses_to_start_without_password COMMAND coop_server --port 0 --run-for-ms 200)
set_tests_properties(server_refuses_to_start_without_password PROPERTIES PASS_REGULAR_EXPRESSION "join password is needed")
add_test(NAME server_refuses_bad_arguments COMMAND coop_server --frobnicate)
set_tests_properties(server_refuses_bad_arguments PROPERTIES WILL_FAIL TRUE)
# The relay starts and stops the same way; --upnp without a password or
# --allow is refused before anything opens.
add_test(NAME relay_starts_and_stops COMMAND coop_server --relay --port 0 --bind 127.0.0.1 --run-for-ms 200)
add_test(NAME server_refuses_upnp_without_access_control COMMAND coop_server --port 0 --upnp --run-for-ms 200)
set_tests_properties(server_refuses_upnp_without_access_control PROPERTIES WILL_FAIL TRUE)
# --allow is not enough for --upnp: the forward needs the join password.
add_test(NAME server_refuses_upnp_with_only_allow COMMAND coop_server --port 0 --upnp --allow 25.1.2.3 --run-for-ms 200)
set_tests_properties(server_refuses_upnp_with_only_allow PROPERTIES WILL_FAIL TRUE)
# A relay needs a join password; --allow is not enough (every relayed guest is 127.0.0.1).
add_test(NAME server_refuses_relay_without_password COMMAND coop_server --port 0 --relay-via 127.0.0.1:27530 --allow 25.1.2.3 --run-for-ms 200)
set_tests_properties(server_refuses_relay_without_password PROPERTIES WILL_FAIL TRUE)
# The test-only delay (server/test_delay.hpp) is refused without OOT_COOP_TEST=1
# and starts with it.
add_test(NAME server_refuses_test_delay_without_test_env COMMAND coop_server --port 0 --password test-pass --test-delay-ms 250 --run-for-ms 200)
set_tests_properties(server_refuses_test_delay_without_test_env PROPERTIES PASS_REGULAR_EXPRESSION "for tests only" ENVIRONMENT "OOT_COOP_TEST=")
add_test(NAME server_starts_with_test_delay COMMAND coop_server --port 0 --bind 127.0.0.1 --password test-pass --test-delay-ms 250 --test-jitter-ms 60 --run-for-ms 200)
set_tests_properties(server_starts_with_test_delay PROPERTIES PASS_REGULAR_EXPRESSION "TEST DELAY on: 250 ms" ENVIRONMENT "OOT_COOP_TEST=1")
add_test(NAME server_refuses_test_loss_without_test_env COMMAND coop_server --port 0 --password test-pass --test-loss-pct 5 --test-rate-kbps 256 --run-for-ms 200)
set_tests_properties(server_refuses_test_loss_without_test_env PROPERTIES PASS_REGULAR_EXPRESSION "for tests only" ENVIRONMENT "OOT_COOP_TEST=")
add_test(NAME server_starts_with_test_loss COMMAND coop_server --port 0 --bind 127.0.0.1 --password test-pass --test-loss-pct 5 --test-rate-kbps 256 --run-for-ms 200)
set_tests_properties(server_starts_with_test_loss PROPERTIES PASS_REGULAR_EXPRESSION "loss 5% of unreliable each way, rate 256 kbit/s" ENVIRONMENT "OOT_COOP_TEST=1")
# rca-server-silent-exit-0144: one line on every way out (server/exit_line.hpp). A log without a last
# 'stopping:' / 'ended:' line was killed from outside.
add_test(NAME server_says_why_it_stops COMMAND coop_server --port 0 --bind 127.0.0.1 --password test-pass --run-for-ms 200)
set_tests_properties(server_says_why_it_stops PROPERTIES PASS_REGULAR_EXPRESSION "coop_server: stopping: --run-for-ms ran out; 0 player\\(s\\)")
add_test(NAME relay_says_why_it_stops COMMAND coop_server --relay --port 0 --bind 127.0.0.1 --run-for-ms 200)
set_tests_properties(relay_says_why_it_stops PROPERTIES PASS_REGULAR_EXPRESSION "coop_server: relay stopping: --run-for-ms ran out; ")
if(NOT WIN32)
  add_test(NAME server_says_sigterm COMMAND sh -c "\"$1\" --port 0 --bind 127.0.0.1 --password test-pass --run-for-ms 20000 & pid=$!; sleep 1; kill -TERM $pid; wait $pid" sh $<TARGET_FILE:coop_server>)
  set_tests_properties(server_says_sigterm PROPERTIES PASS_REGULAR_EXPRESSION "coop_server: stopping: SIGTERM; 0 player\\(s\\)" TIMEOUT 30)
endif()
# --list-rooms (server/room_list_json.hpp): asks and ends, never a server. No relay there: one plain reason, no list.
add_test(NAME list_rooms_without_relay COMMAND coop_server --list-rooms 127.0.0.1:1)
set_tests_properties(list_rooms_without_relay PROPERTIES PASS_REGULAR_EXPRESSION "coop_server: --list-rooms: no answer from the relay" TIMEOUT 30)
add_test(NAME list_rooms_without_relay_fails COMMAND coop_server --list-rooms 127.0.0.1:1)
set_tests_properties(list_rooms_without_relay_fails PROPERTIES WILL_FAIL TRUE TIMEOUT 30)
add_test(NAME list_rooms_takes_the_relay_alone COMMAND coop_server --list-rooms 127.0.0.1:1 --port 0)
set_tests_properties(list_rooms_takes_the_relay_alone PROPERTIES PASS_REGULAR_EXPRESSION "needs the relay's address alone" TIMEOUT 30)
