// SPDX-License-Identifier: GPL-3.0-or-later
//
// No puppet pack (player report, 0.11.0): the other players then show as their
// names only, and the only hint was a line in longshot_log.txt. This says it in
// the co-op chat once per game run, when another player is first shown, with
// what to do. Only the Longshot module turns it on (Enable): the emulator's
// kit says it in its start window. Header only, standard C++ only.
#pragma once

#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

namespace CoopPackNotice {

// The kit's start file per system: the Windows kit's Start Squadala.bat, the Linux kit's start-squadala.sh.
#ifdef _WIN32
inline constexpr const char* kText =
    "No puppet pack: other players show as names only. Close the game and run Start Squadala.bat again.";
#else
inline constexpr const char* kText =
    "No puppet pack: other players show as names only. Close the game and run start-squadala.sh again.";
#endif

// design-no-pack-visible-players-0143: other players show as the game's own pause-menu Link (the stand-in), said once
// when the first stand-in is made. kText (names only) is then said only when even the stand-in cannot be made.
#ifdef _WIN32
inline constexpr const char* kTextStandIn =
    "No puppet pack: other players show as a plain Link, without their look, items or moves. Close the game and run "
    "Start Squadala.bat again.";
#else
inline constexpr const char* kTextStandIn =
    "No puppet pack: other players show as a plain Link, without their look, items or moves. Close the game and run "
    "start-squadala.sh again.";
#endif

// The players' Director's stand-in state (CoopPuppet::Director::StandInNotice). The default is the switch 0 case
// (LICHII_COOP_STANDIN=0: names only, today's one line).
struct Bodies {
    bool made = false;        // a stand-in was made in this run
    bool names_only = false;  // an age's stand-in failed too (rung 4)
    bool off = true;          // no stand-ins (the test switch 0)
    bool shown = false;       // phase 2: a stand-in is shown now
};

// design-no-pack-visible-players-0143 phase 2 (Longshot only): a pack made while this game ran waits in
// _coop-puppet.new (CoopProfileMods::PackWaiting) and the next kit start puts it in. Said once per run, only while a
// stand-in is shown and someone is there to see; looked for no more than every kReadyLookMs.
#ifdef _WIN32
inline constexpr const char* kTextReady =
    "Your puppet pack is ready. Close the game and run Start Squadala.bat again to see the other players fully.";
#else
inline constexpr const char* kTextReady =
    "Your puppet pack is ready. Close the game and run start-squadala.sh again to see the other players fully.";
#endif
inline constexpr std::uint64_t kReadyLookMs = 10000;
// Whether a made pack waits for the next start (the Longshot module sets it: SetPackWaiting; none = never asked).
using PackWaitingFn = bool (*)();

// The once-per-run decision, apart for the tests.
class Once {
public:
    // `pack`: a puppet pack is loaded. `others`: another player is shown now.
    // True the first time there is no pack and someone to see; never again.
    bool Due(bool pack, bool others) {
        if (said_ || pack || !others) {
            return false;
        }
        said_ = true;
        return true;
    }

private:
    bool said_ = false;
};

namespace detail {
inline std::atomic<int>& State() {  // 0 off, 1 on with a pack, 2 on without one
    static std::atomic<int> s{0};
    return s;
}
inline Once& TheOnce() {
    static Once o;
    return o;
}
inline std::atomic<bool>& StandInSaid() {
    static std::atomic<bool> s{false};
    return s;
}
inline std::atomic<PackWaitingFn>& Waiting() {
    static std::atomic<PackWaitingFn> f{nullptr};
    return f;
}
inline std::atomic<bool>& ReadySaid() {
    static std::atomic<bool> s{false};
    return s;
}
inline std::atomic<std::uint64_t>& ReadyNextMs() {  // the next look (0: at once)
    static std::atomic<std::uint64_t> s{0};
    return s;
}
// Tests only: a new run (the once-per-run lines unsaid).
inline void ResetForTests() {
    TheOnce() = Once{};
    StandInSaid().store(false);
    ReadySaid().store(false);
    ReadyNextMs().store(0);
}
}  // namespace detail

// The module's start, once: `pack` is whether the puppet pack is there (Longshot
// indexes its mod files once at start, so it does not change while it runs).
inline void Enable(bool pack) { detail::State().store(pack ? 1 : 2); }
// Phase 2: the Longshot module's look for a waiting pack (the emulator never sets one: no ready line there).
inline void SetPackWaiting(PackWaitingFn fn) { detail::Waiting().store(fn); }

// The game's own start file (longshot.exe in the kit's game folder, or a Longshot the player built) started by hand
// instead of the kit's start file (player report 225, 0.11.8): the launcher is what makes the puppet pack, the
// size tables and the Discord status, and keeps the game and the kit the same version. Said once per run, in the
// chat, at once (not only when someone is shown). The module turns it on when the launcher's marker is missing.
#ifdef _WIN32
inline constexpr const char* kDirectText =
    "This game was not started with Start Squadala.bat. Close it and start the kit with Start Squadala.bat "
    "(you do not need your own Longshot build: the kit builds its own game).";
#else
inline constexpr const char* kDirectText =
    "This game was not started with start-squadala.sh. Close it and start the kit with start-squadala.sh "
    "(you do not need your own Longshot build: the kit builds its own game).";
#endif

namespace detail {
inline std::atomic<bool>& DirectOn() {
    static std::atomic<bool> s{false};
    return s;
}
inline std::atomic<bool>& DirectSaid() {
    static std::atomic<bool> s{false};
    return s;
}
}  // namespace detail

inline void EnableDirect(bool on) { detail::DirectOn().store(on); }

// Solo, with no session and so no chat box: the title's own hint line under its buttons says it (coop_title.cpp).
inline bool DirectOn() { return detail::DirectOn().load(std::memory_order_relaxed); }
inline constexpr const char* kDirectHint =
    "Not started with Start Squadala: close the game and start the kit with Start Squadala.";

// Present thread, once per frame: the lines to add to the chat, or nothing. At most two pack lines in a run: the
// stand-in line when the first stand-in is made (with a pack too: one the game will not use, rule (b)), and the
// names-only line only after a stand-in failed (or, with the stand-in switched off, today's rule).
// Phase 2: the ready line once, while a stand-in is shown and a made pack waits ('now_ms': a steady clock).
inline std::vector<std::string> TakeLines(bool others, const Bodies& bodies = {}, std::uint64_t now_ms = 0) {
    if (detail::DirectOn().load(std::memory_order_relaxed) && !detail::DirectSaid().exchange(true)) {
        return {kDirectText};
    }
    const int s = detail::State().load(std::memory_order_relaxed);
    if (s == 0 || !others) {
        return {};
    }
    if (bodies.off) {
        if (!detail::TheOnce().Due(s == 1, others)) return {};
        return {kText};
    }
    std::vector<std::string> lines;
    if (bodies.made && !detail::StandInSaid().exchange(true)) lines.emplace_back(kTextStandIn);
    if (bodies.names_only && detail::TheOnce().Due(false, others)) lines.emplace_back(kText);
    if (const PackWaitingFn waiting = detail::Waiting().load(); waiting != nullptr && bodies.shown &&
        !detail::ReadySaid().load(std::memory_order_relaxed) && now_ms >= detail::ReadyNextMs().load()) {
        detail::ReadyNextMs().store(now_ms + kReadyLookMs);
        if (waiting() && !detail::ReadySaid().exchange(true)) lines.emplace_back(kTextReady);
    }
    return lines;
}

}  // namespace CoopPackNotice
