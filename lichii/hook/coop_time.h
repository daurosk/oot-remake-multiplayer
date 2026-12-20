// SPDX-License-Identifier: GPL-3.0-or-later
//
// Time of day, the same in every game (docs/time.md): reads the game's clock
// on the present thread and sets it with the game's own setter on its calc
// thread (a caller of the svc cave). The rules are in coop_time_sync.h.
// LICHII_COOP_TIME=0 turns it off; LICHII_COOP_DEBUG_TIME=1 logs the clock.
#pragma once

#include <cstdint>
#include <optional>

namespace Core {
class System;
}
namespace coop::host {
class Session;
}
namespace coop::net {
struct Event;
}

namespace CoopTime {

// Present thread, once per presented frame. `main_base` 0 when the game is
// not up; `session` null when not connected.
// `in_event`: our Link is in an event (cutscene, talk): no clock nudge then.
void Frame(Core::System& system, std::uint64_t main_base, coop::host::Session* session,
           std::uint64_t server_now_us, bool in_event = false, bool paused = false);

// Network thread, from the session's on_event.
void OnEvent(const coop::net::Event& event);

// Any thread (Hookshot's world hook, the wrap of the game's time function
// main+0xeee640, on the game's thread): the game set its clock to `seconds`
// since midnight; `mode` and `days` are the function's other arguments (1 and
// -1 from the AI node's set), for the log.
void OnGameSet(std::uint32_t seconds, std::uint32_t mode, std::int32_t days);

// Any thread (tests only: the play-test bridge's `settime`): set our clock to `seconds` since midnight at the next
// frame, as a Sun's Song would, in solo or in a session. False for a time of a day or more. In a session the set goes to
// every game as a jump, and each game opens its clock gate first (issue 385): only a game in a test run (SetTestRun).
bool RequestSet(std::uint32_t seconds);
// Any thread: this game is a test run (the play-test bridge is on: hookshot coop_playtest.cpp Start). Only then is a
// heard test gate bit (time_of_day::test_gate) honoured: a player's game never opens its clock gate for it and never
// writes those save flags (owl flag, first adult night flag) for another game's settime. Off by default.
void SetTestRun(bool on);

// U15 (Biggoron's Claim Check wait): present thread, asks the game's calc thread for the stamp the game's own
// OneShotGameDataSetDayTimeStruct node writes into a GameData UInt (the clock's in-game minutes, the low word of
// [WorldMgr + 0x578]'s virtual slot 5), with the svc cave. Works with time sharing off too.
void WantDayTimeStamp(std::uint64_t main_base);
// Present thread: the stamp read since the last WantDayTimeStamp, taken once; nothing while none came.
std::optional<std::uint32_t> TakeDayTimeStamp();

// Any thread (design-rogue-field-arena F2, the night swap): the game's clock as last read on the present thread
// (seconds since midnight), read at most once a second in solo too; nothing until one read.
std::optional<std::uint32_t> ClockSeconds();

// A save was just loaded in this game (issue 159: a guest's load is not sent
// as a jump; it takes the host's clock again).
void SaveLoaded(std::uint64_t server_now_us);
// Our Link cannot be read this frame (any load or reload).
void Loading(std::uint64_t server_now_us);

} // namespace CoopTime
