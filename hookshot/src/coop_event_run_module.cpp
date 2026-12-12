// design-pause-run-v2 phase 1: the module's side of the event run (coop_event_run.h). Wraps 43 / 44 (patch 0067:
// f_800c6740 and f_800c66a0, the pause of one actor) come here from CoopHookshot::Wrap. The first test is one atomic
// read (the host's option in force: a session only); solo and co-op idle pass every call through unchanged.
// Refused = phase 0 answers 1 (the game's function is not run) and phase 1 sets x0 0: the function's own "already
// held" answer, nothing written (no bit, no queue, no deferred request at +0x4ac, no "on pause" call).
#include "coop_event_run.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <utility>

#include "coop_event_refused.h"  // phase 3 (appendix D): the actors refused in this event
#include "coop_event_shield.h"
#include "coop_link_sound.h"  // design-fix-coop-sfx-dropout: the system-actor pauses kept (the sound count line)
#include "coop_native_ui.h"
#include "coop_pause_world_mode.h"
#include "coop_log_quiet.h"
#include "hos_coop_api.h"

namespace CoopEventRun {
namespace {

const HosCoopApi* g_api = nullptr;

bool Read(std::uint64_t a, void* out, std::size_t n) {
    return g_api != nullptr && g_api->read != nullptr && g_api->read(a, out, n) != 0;
}
void Log(const std::string& line) {
    // (co-op's family: the crash report's filter skips the line, lichii/hook/coop_log_quiet.h CoopFamily)
    if (g_api != nullptr && g_api->log != nullptr) g_api->log(CoopLogQuiet::CoopFamily(line).c_str());
}
std::uint64_t NowMs() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                          std::chrono::steady_clock::now().time_since_epoch())
                                          .count());
}

// The kept latch and the log's counts (game threads: the request wrap and the pause wraps). The pause wraps only
// try the lock: when another thread holds it they use the last answer (g_kept).
std::mutex g_mutex;
KeptLatch g_latch;
std::atomic<bool> g_kept{false};
std::string g_current;            // the last taken request's name: the refusals are counted for it
std::uint64_t g_current_refused = 0;
std::uint64_t g_current_thorough = 0;   // of them, kind 4 (phase 2: the hide-thoroughly cutscenes)
std::set<std::string> g_said;     // event names logged this session
bool g_was_in_force = false;
std::atomic<std::uint64_t> g_refused_total{0};
std::atomic<std::uint32_t> g_other_kinds_said{0};   // bit k: "other pause kind k" logged

bool KeptNow() {
    std::unique_lock lock(g_mutex, std::try_to_lock);
    if (!lock.owns_lock()) return g_kept.load(std::memory_order_relaxed);
    const bool kept = g_latch.Kept(CoopEventShield::EventRunning().load(std::memory_order_relaxed),
                                   CoopNativeUi::SceneLoading(), NowMs());
    g_kept.store(kept, std::memory_order_relaxed);
    if (g_latch.FellBack()) Log("coop: event run: kept " + g_latch.Name() + ": end not seen, latch by load/30 s");
    return kept;
}

// (the lock is held) The line for the event whose refusals were counted, once per event name per session.
void FlushLocked() {
    if (g_current_refused != 0 && g_said.insert(g_current).second) {
        Log("coop: event run: " + (g_current.empty() ? std::string("(an event with no request name)") : g_current) +
            " type 0: " + std::to_string(g_current_refused) + " non-member pauses refused" +
            (g_current_thorough != 0 ? " (" + std::to_string(g_current_thorough) + " of kind 4, hide thoroughly)" : std::string()) +
            " (actors kept running), link shielded " +
            (CoopEventShield::ShieldOn().load(std::memory_order_relaxed) ? "1" : "0"));
    }
    g_current_refused = 0;
    g_current_thorough = 0;
}

}  // namespace

void Init(const void* api) {
    g_api = static_cast<const HosCoopApi*>(api);
}

void Frame() {
    // Every frame (the frame site, after the scene load flag is set): the latch sees every load's start and end, so
    // its no-run fallback (appendix B) ends at the load's end, not only after 30 s; the pause wraps use g_kept too.
    if (CoopPauseWorldMode::InForce() || g_kept.load(std::memory_order_relaxed)) KeptNow();
    // Phase 3 (appendix D3): the refused set lives for one event: forgotten when the event word falls, a load
    // begins or the option leaves force.
    static CoopEventRefused::Forgetter forgetter;
    if (forgetter.Frame(CoopEventShield::EventRunning().load(std::memory_order_relaxed), CoopNativeUi::SceneLoading(),
                        CoopPauseWorldMode::InForce())) {
        CoopEventRefused::TheSet().Forget();
    }
}

void NoteRequest(std::string_view name, bool taken) {
    const bool in_force = CoopPauseWorldMode::InForce();
    std::lock_guard lock(g_mutex);
    if (in_force != g_was_in_force) {
        g_was_in_force = in_force;
        if (!in_force) FlushLocked(), g_said.clear();  // (a session's lines are said again in the next)
    }
    g_latch.Request(name, taken, NowMs());
    g_kept.store(g_latch.On(), std::memory_order_relaxed);
    if (!taken) return;
    FlushLocked();
    g_current.assign(name);
}

int Wrap(std::uint32_t /*id*/, int phase, std::uint64_t* x) {
    thread_local bool refused = false;
    if (phase == 1) {
        if (std::exchange(refused, false)) x[0] = 0;  // (the function's own "held / pending": nothing was written)
        return 0;
    }
    if (!CoopPauseWorldMode::InForce()) return 0;  // solo, co-op idle, option off: the game's pause (one atomic read)
    const auto kind = static_cast<std::uint32_t>(x[1]);
    const std::uint64_t site = x[30] - (g_api != nullptr ? g_api->main_base : 0);  // (main+ of the caller's return)
    if (!RefusedKind(kind, site)) {
        // v1's appendix line for the other kinds (system B; kinds 0 and 4 are the event run's): once per kind per process, with the asking site.
        const std::uint32_t bit = kind < 32 ? 1u << kind : 0u;
        if (bit != 0 && (g_other_kinds_said.fetch_or(bit, std::memory_order_relaxed) & bit) == 0) {
            char where[32];
            std::snprintf(where, sizeof where, "main+%#llx", static_cast<unsigned long long>(site));
            Log("coop: event run: other pause kind " + std::to_string(kind) + " from " + where +
                " (the game's pause applies)");
        }
        return 0;
    }
    const bool load = CoopNativeUi::SceneLoading();
    const bool kept = KeptNow();
    const bool member = (load || kept) ? true : IsMember(Read, x[0]);
    if (EventRunPlan(true, kind, site, member, load, kept) != Answer::refuse) return 0;
    // Owner8 minimap: the game's system actors keep the game's pause (coop_event_run.h SystemActorName). An actor
    // whose name cannot be read is refused as before (the walk's NPCs and enemies all have one).
    if (std::string name; SystemActorAt(Read, x[0], &name)) {
        // design-fix-coop-sfx-dropout phase 1: counted for the sound count line (K; only while a copy is listed),
        // with the event the pause came under (the last taken request's name; "" when the lock is busy).
        if (CoopLinkSound::CopyListed()) {
            std::string event;
            if (std::unique_lock lock(g_mutex, std::try_to_lock); lock.owns_lock()) event = g_current;
            CoopLinkSound::NoteSystemPauseKept(name, event);
        }
        static std::mutex said_lock;
        static std::set<std::string> said;
        if (std::unique_lock lock(said_lock, std::try_to_lock); lock.owns_lock() && said.insert(name).second) {
            Log("coop: event run: " + name + " keeps the game's pause (kind " + std::to_string(kind) +
                ": a system actor; the HUD follows its event pause)");
        }
        return 0;
    }
    refused = true;
    CoopEventShield::GateLive().store(true, std::memory_order_relaxed);
    CoopEventRefused::TheSet().Add(x[0]);  // phase 3: this actor is no part of the event (it follows its owner)
    if (g_refused_total.fetch_add(1, std::memory_order_relaxed) == 0) {
        Log("coop: event run: the first non-member pause refused (type 0/4): events stop only their own cast while the "
            "host's World runs option is in force");
    }
    if (std::unique_lock lock(g_mutex, std::try_to_lock); lock.owns_lock()) {
        ++g_current_refused;
        if (kind == kHideThoroughlyKind) ++g_current_thorough;
    }
    return 1;  // (the game's function is not run; phase 1 answers 0)
}

}  // namespace CoopEventRun
