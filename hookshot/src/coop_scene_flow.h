// SPDX-License-Identifier: GPL-3.0-or-later
// The game's scene flow as co-op reads it each frame, and what co-op does not do while a map change is underway (rows
// 860 890, fix-load-scene-no-map-0143; docs/hookshot.md "Load scene with no map").
//
// The game's step SeqExecuteBancBasedResourceMgrRequestLoadCurrentScene reads the current map (Banc+0x38) unchecked; run
// after a DeleteMap and before a new map it read guest 0x150 and the game closed (patch 0090 / patches-v4 0051 now send
// it to its own exit and count it). Two co-op drivers can put the menu's way to the title in the middle of a map change,
// which solo never does: (A) our own to-title drive after a join with a file loaded (CoopPauseTab::ToTitle: taps through
// the pause menu, then the question's Title Screen), and (B) in a session the world runs under the menu
// (CoopPauseWorld::WorldRuns), so a map change of the game's own can be waiting under it while the player picks System's
// Title Screen or Load. So while a map change is underway (the game's Sequence_IsLoadingBanc, or an event's map change
// waiting for its load: Sequence_ControlInEvent == ChangeBancOnEvent, docs/scenes.md, for kEventWaitMaxMs), (A) holds its
// taps and its answer, and (B) keeps the player's A on System's buttons and its question from the game until the load
// has run (solo: WorldRuns is false, nothing changes). The twin of RefuseMapChangeUnderMenu: once our drive pressed Title
// Screen, no map change event of ours (Dm_SY_BancChangeGo: a respawn, /teleport, an arrival retry) is started.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace CoopSceneFlow {

// The game's scene flow this frame.
struct Flow {
    bool loading = false;            // Sequence_IsLoadingBanc (BeforeChangeBanc sets it while a scene loads)
    bool event_load_waits = false;   // Sequence_ControlInEvent == ChangeBancOnEvent: an event asked its map change's load
};
constexpr bool MapChangeUnderway(Flow f) { return f.loading || f.event_load_waits; }
// An event's map change counts as underway this long at most. Sequence_ControlInEvent is the game's enum, never seen
// going back to Idle in a run (docs/scenes.md "Run (integrate-p10-2)": a loading zone left it Idle throughout), so a
// ChangeBancOnEvent left standing must not hold the way to the title or System's A for good; past this the game patch
// is what covers the step. Sequence_IsLoadingBanc (the game's own load, read as CoopStuckLoad does) has no such cap.
inline constexpr std::int64_t kEventWaitMaxMs = 10000;
constexpr bool EventWaitCounts(bool waits, std::int64_t waited_ms) { return waits && waited_ms < kEventWaitMaxMs; }

// (A) our to-title drive: no tap and no answer to the title question while a map change is underway.
constexpr bool ToTitleWaits(bool underway) { return underway; }
// (B) the player's A on System's buttons (Title Screen, Load, ...) or on System's question is kept from the game while the
// world runs under the menu and a map change is underway.
// Second reason (fix-title-stuck-session-world-0144): `hold_pending` (CoopPauseWorld::TitleHoldPending: System's question
// up in a session with the option in force, the world's hold not yet seen in force, at most 1 s a question): the A on
// the question (`on_question`) waits, so the answer never reaches a running world. fix-title-stuck-root-0144: the module
// passes System's buttons too as `on_question` (the latch begins at the page), and the wait is held-and-quiet, 8 s at most.
constexpr bool KeepMenuPick(bool world_runs, bool underway, bool on_pick, bool hold_pending = false, bool on_question = false) {
    return (world_runs && underway && on_pick) || (hold_pending && on_question);
}
// The twin of CoopPauseWorld::RefuseMapChangeUnderMenu: our drive has pressed Title Screen (phase 2: the question
// comes; 3: answered), so no map change event is started under the way to the title.
inline bool RefuseMapChangeToTitle(std::string_view event_name, int to_title_phase) {
    return to_title_phase >= 2 && event_name == "Dm_SY_BancChangeGo";
}

// The module's line when the game patch skipped the step (once a run): the flow's state as co-op saw it.
struct Report {
    int hits = 0;                 // the guard's count
    int to_title_phase = 0;       // CoopPauseTab's drive: 0 none, 1 to System's Title Screen, 2 pressed, 3 answered
    const char* menu = "none";    // CoopPauseWorld::MenuName of the menu kind in front
    bool world_runs = false;      // CoopPauseWorld::WorldRuns
    Flow flow;                    // this frame's
    std::int64_t load_began_ago_ms = -1, load_ended_ago_ms = -1;   // the last scene load's (-1: none seen)
};
constexpr bool SayGuard(int hits, bool said) { return hits > 0 && !said; }
inline std::string Ago(std::int64_t ms) { return ms < 0 ? std::string("never") : std::to_string(ms) + " ms ago"; }
inline std::string GuardLine(const Report& r) {
    static const char* const kPhase[] = {"none", "to System's Title Screen", "Title Screen pressed", "answered"};
    const char* phase = r.to_title_phase >= 0 && r.to_title_phase <= 3 ? kPhase[r.to_title_phase] : "?";
    return std::string("coop: scene flow: the game's RequestLoadCurrentScene ran with no map, skipped by the game patch (") +
           std::to_string(r.hits) + " so far): to-title " + phase + ", menu " + r.menu + ", world runs " +
           (r.world_runs ? "yes" : "no") + ", Sequence_IsLoadingBanc " + (r.flow.loading ? "on" : "off") +
           ", an event's map change waits " + (r.flow.event_load_waits ? "yes" : "no") + ", last scene load began " +
           Ago(r.load_began_ago_ms) + ", ended " + Ago(r.load_ended_ago_ms);
}

// Runtime (coop_scene_flow.cpp). Any thread.
// The frame site (coop_hookshot.cpp), each frame: the flow read off the game's flags.
void SetFlow(Flow f) noexcept;
bool Underway() noexcept;
// The flow as last set (SetFlow), raw (the event wait's cap not applied), for log lines. Any thread.
Flow FlowNow() noexcept;
// The game patch's count (the host function hos_coop_scene_guard_hits; 0 on a game without patch 0090 / patches-v4 0051).
int GuardHits() noexcept;
// After SetFlow: one line (GuardLine) the first time the count is above 0 in this run, with the to-title drive's phase
// (CoopPauseTab::ToTitlePhase), the menu kind in front and WorldRuns (CoopPauseWorld), read here.
void PollGuard() noexcept;

}  // namespace CoopSceneFlow
