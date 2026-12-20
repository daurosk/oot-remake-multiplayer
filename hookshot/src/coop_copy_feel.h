// Copy feel (reports/design-copy-feel-guards-0142.md phase 1: count only; hos_coop_copy_feel.h, Hookshot patch 0092).
// The Player's code asks the ONE pad, camera and HUD of this game for rumble, a camera shake and a HUD notice with no
// "is this the viewer's Player" test, so another player's Link (a native copy, a seat's Link) updated in our game would
// rumble our pad, shake our camera and put notices on our HUD. Patch 0092 wraps the three requests; 0089's filter
// calls the module only while a copy context note is open (coop_copy_ctx.h), and the table counts a request made inside
// a note by its kind (copy, seat, named) and names each caller once. Phase 2 refuses a request only once a play has
// counted it (the design's "no guard without a count"); nothing here changes what the game does.
// Phase 2 (patch 0096, v4 0078; LICHII_COOP_COPY_CTX_REFUSE on unless 0): a request made inside a COPY's update (a
// seat's Link and a named-only actor keep theirs) is refused: the module puts the function's own "nothing" answer in
// x0 (x1) at phase 0 and 0089's filter skips the call (return 1); the row's refuse switch puts it back to count.
//
// Threads: Count runs on the game's threads and fibers (relaxed atomics, no lock); Now / Line on the frame step.
#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "hos_coop_copy_feel.h"
#include "hos_coop_copy_shot.h"

namespace CoopCopyFeel {

inline constexpr std::size_t kFeels = 4;   // the three feel requests and (patches-v4 0082) the shoot node
inline constexpr std::size_t kKinds = 3;      // = CoopCopyCtx::kKinds: copy, seat, named (its Kind order)
inline constexpr std::size_t kCallers = 256;  // distinct (request, caller, kind) named in the log (more: counted)

struct Row {
    std::uint32_t id;        // the wrap id (hos_coop_copy_feel.h)
    std::string_view name;   // as the log says it
    bool refuse;             // phase 2: refused in a copy's update (false: counted only, the fallback)
    std::uint64_t x0;        // the function's own "nothing" answer (hos_coop_copy_feel.h): x0, and x1 when two_regs
    bool two_regs;
    // design-native-copies-uses-0144 U3: a void function (the shoot node): x0 (x1) are left as they are; the module
    // writes the node's own done state instead (coop_hookshot.cpp CopyCtxWrite, hos_coop_copy_shot.h).
    bool keep_x0 = false;
};
inline constexpr std::array<Row, kFeels> kRows{
    Row{HOS_COOP_WRAP_FEEL_RUMBLE, "rumble", true, 0, true},                   // x0:x1 0:0, rumble off (main+0xa448f8)
    Row{HOS_COOP_WRAP_FEEL_SHAKE, "camera shake", true, 0xffffffffu, false},   // w0 -1, no shake (main+0x2b8d354)
    Row{HOS_COOP_WRAP_FEEL_NOTICE, "HUD notice", true, 0, false},              // w0 0, nothing queued (main+0x4b427c)
    // U3 (patches-v4 0082): a copy's shot is never woken here (the owner's stand-in is the one shot); node set done.
    Row{HOS_COOP_WRAP_COPY_SHOOT, "shot", true, 0, false, true},              // void (main+0x29408a0)
};

// The row of a wrap id; nullopt for any other id (a save setter's).
std::optional<std::size_t> RowOf(std::uint32_t id);

// A request from a caller not seen before (for this request and kind): what the log line names.
struct NewCaller {
    std::size_t row = 0;
    std::uint64_t caller = 0;   // the return address (x30) at the request's entry
    std::uint32_t kind = 0;     // the note's kind bits
    std::uint64_t actor = 0;    // the note's actor
    bool refused = false;       // phase 2: skipped with its "nothing" answer
};

using Totals = std::array<std::array<std::uint64_t, kKinds>, kFeels>;
using Refused = std::array<std::uint64_t, kFeels>;

class Counters {
public:
    // A request (row) made inside a note (kind index as CoopCopyCtx::KindOf, its bits, its actor) from caller:
    // counted; a (row, caller, kind index) not seen before comes back once.
    std::optional<NewCaller> Count(std::size_t row, std::size_t kind, std::uint32_t bits, std::uint64_t actor,
                                   std::uint64_t caller);
    Totals Now() const;
    // Phase 2: a request of this row skipped (counted by Count as well).
    void Refuse(std::size_t row) {
        if (row < kFeels) refused_[row].fetch_add(1, std::memory_order_relaxed);
    }
    Refused RefusedNow() const;
    std::uint64_t Callers() const { return callers_n_.load(std::memory_order_relaxed); }
    bool CallersFull() const { return callers_full_.load(std::memory_order_relaxed) != 0; }

private:
    std::array<std::array<std::atomic<std::uint64_t>, kKinds>, kFeels> n_{};
    std::array<std::atomic<std::uint64_t>, kCallers> keys_{};
    std::array<std::atomic<std::uint64_t>, kFeels> refused_{};
    std::atomic<std::uint64_t> callers_n_{0}, callers_full_{0};
};

// The summary line (totals since the start): "copy ctx: feel (totals): rumble copy 3 seat 0 named 0; camera shake
// ...; HUD notice ...; callers 4" (phase 2 adds "; refused rumble 3 camera shake 0 HUD notice 0" once any was). The
// frame step says it when the totals changed.
std::string Line(const Totals& t, std::uint64_t callers, bool callers_full, const Refused& refused = {});

}  // namespace CoopCopyFeel
