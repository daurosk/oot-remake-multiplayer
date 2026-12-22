// SPDX-License-Identifier: GPL-3.0-or-later
// tooling-crash-record-boss-brains-0144 (row 1313, reports/rca-crash-null-node-800e9a54-0144.md): the boss table's brain
// state (CoopBossNative::Table::CrashNote) kept in the crash block, so the next crash record names the copy and its brain
// verb (its coop_note lines; patch-v4 0068 hos_crash_note, a host_sym row of Longshot 4 only: a v3 game has neither the
// row nor such an export, and finds nothing). Rebuilt every kFrames frames and handed over only when it changed; co-op
// off: the note emptied once (a later solo crash names no stale boss). Not found: asked again every kRetry frames while
// co-op is on. Called from the module's frame (coop_hookshot.cpp Frame, HOS_COOP_SITE_FRAME), one thread.
#pragma once

#include <cstddef>
#include <cstdint>

#include "coop_boss_native.h"
#include "coop_call_note.h"   // fix-crash-own-call-note-0144: the game call in flight (RunCalls)
#include "coop_host_sym.h"

namespace CoopCrashNote {

inline constexpr std::size_t kCap = 1536;       // (host/hos_crash_record.h HOS_CRASH_NOTE_CAP)
inline constexpr std::uint32_t kFrames = 10;
inline constexpr std::uint32_t kRetry = 600;

// fix-crash-own-call-note-0144: the note is kept by CoopCallNote::The() (the boss text as its rest, our game call in
// flight as its last line); this finds the sink and refreshes the rest.
inline void Frame(bool on) {
    CoopCallNote::Note& note = CoopCallNote::The();
    static std::uint32_t frame = 0;
    static bool was_on = false;
    ++frame;
    // fix-brain-root-null-c9a58-0152: asked at co-op's first frame too (only every kRetry frames before: a crash up to
    // 20 s after joining had no note).
    const bool began = on && !was_on;
    was_on = on;
    if (note.sink() == nullptr) {
        if (!on || (!began && frame % kRetry != 1)) return;
        note.SetSink(reinterpret_cast<CoopCallNote::Sink>(CoopHostSym::Find("hos_crash_note")));
        if (note.sink() == nullptr) return;
    }
    if (!on) {
        note.Clear();
        return;
    }
    if (frame % kFrames != 0) return;
    note.SetRest(CoopBossNative::TheTable().CrashNote(kCap - CoopCallNote::kLineCap));
}

} // namespace CoopCrashNote
