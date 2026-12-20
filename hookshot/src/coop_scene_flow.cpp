// SPDX-License-Identifier: GPL-3.0-or-later
// coop_scene_flow.h: the scene flow's state for the gates, and the game patch's count read for its one log line.
#include "coop_scene_flow.h"

#include <atomic>
#include <chrono>

#include "common/logging.h"
#include "coop_host_sym.h"
#include "coop_pause_tab.h"
#include "coop_pause_world.h"

namespace CoopSceneFlow {
namespace {

std::atomic<bool> g_loading{false}, g_event_load_waits{false};
std::atomic<std::int64_t> g_began_ms{-1}, g_ended_ms{-1}, g_waits_since_ms{-1};
std::atomic<bool> g_said{false};

std::int64_t NowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

using HitsFn = int (*)();
HitsFn Hits() {
    // (looked up once: an export of a v3 game's exe, a host_sym row on v4; none on a game without the patch)
    static const HitsFn fn = reinterpret_cast<HitsFn>(CoopHostSym::Find("hos_coop_scene_guard_hits"));
    return fn;
}

}  // namespace

void SetFlow(Flow f) noexcept {
    const bool was = g_loading.exchange(f.loading);
    if (f.loading != was) (f.loading ? g_began_ms : g_ended_ms).store(NowMs());
    if (g_event_load_waits.exchange(f.event_load_waits) != f.event_load_waits) {
        g_waits_since_ms.store(f.event_load_waits ? NowMs() : -1);
    }
}

bool Underway() noexcept {
    const std::int64_t since = g_waits_since_ms.load();
    const bool waits = since >= 0 && EventWaitCounts(g_event_load_waits.load(), NowMs() - since);
    return MapChangeUnderway(Flow{g_loading.load(), waits});
}

Flow FlowNow() noexcept {
    return Flow{g_loading.load(), g_event_load_waits.load()};
}

int GuardHits() noexcept {
    const HitsFn fn = Hits();
    return fn != nullptr ? fn() : 0;
}

void PollGuard() noexcept {
    if (g_said.load(std::memory_order_relaxed)) return;
    const int hits = GuardHits();
    if (!SayGuard(hits, false) || g_said.exchange(true)) return;
    try {
        const std::int64_t now = NowMs(), began = g_began_ms.load(), ended = g_ended_ms.load();
        Report r;
        r.hits = hits, r.to_title_phase = CoopPauseTab::ToTitlePhase();
        r.menu = CoopPauseWorld::MenuName(CoopPauseWorld::RunsKind()), r.world_runs = CoopPauseWorld::WorldRuns();
        r.flow = Flow{g_loading.load(), g_event_load_waits.load()};
        r.load_began_ago_ms = began < 0 ? -1 : now - began;
        r.load_ended_ago_ms = ended < 0 ? -1 : now - ended;
        LOG_INFO(Core, "{}", GuardLine(r));
    } catch (...) {
    }
}

}  // namespace CoopSceneFlow
