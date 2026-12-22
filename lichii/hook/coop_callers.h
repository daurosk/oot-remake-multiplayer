// SPDX-License-Identifier: GPL-3.0-or-later
//
// The game function callers (the puppet director first, then fairies, spawns,
// live events ... by order) and the one stepper both runtimes use to ask them
// for calls. No emulator or Hookshot code here:
// - the emulator's cave asks one call at a time through `svc #0xf4`
//   (coop_svc.cpp: Next);
// - Hookshot's frame hook makes the calls itself (hookshot/src: RunFrame).
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>

#include "coop_puppet.h"

namespace CoopCallers {

// Once a frame a caller is asked with after_call false; each call it returns
// is made, and it is asked again with after_call true and the call's x0 in
// `result`; nothing means done for this frame. Runs on the game's calc thread;
// keep it short.
using Caller = std::function<std::optional<CoopPuppet::Call>(
    CoopPuppet::Guest& guest, bool after_call, std::uint64_t result, std::uint64_t now_ms)>;

// Adds a caller; lower orders go first, equal orders in the order added. The
// puppet director is always asked before all of them. Any thread, also from
// inside a caller's own step; it is first asked in the next frame.
void Add(int order, Caller caller);

// The next call to make, for a runtime that makes one call per question. Pass
// after_call true and the last call's x0 when the last question returned a
// call; false to start a frame. Nothing: no more calls this frame.
std::optional<CoopPuppet::Call> Next(CoopPuppet::Guest& guest, bool after_call,
                                     std::uint64_t result, std::uint64_t now_ms);

// One frame's calls, for a runtime that can call game functions itself:
// asks Next until it says nothing or `max_calls` were made. `invoke` makes a
// call and returns its x0, or nothing when it could not (the frame then ends
// there). Returns how many calls were made.
std::size_t RunFrame(CoopPuppet::Guest& guest, std::uint64_t now_ms, std::size_t max_calls,
                     const std::function<std::optional<std::uint64_t>(const CoopPuppet::Call&)>& invoke);

// Looks G3: the guard a runtime puts directly around its game call for a call with Call::hold_one. It reads that
// byte; when it is not 1 it writes 1, and on leaving the scope (the call returned, failed or threw) it writes back
// the value it read. Nothing between the two writes but the game call itself on this thread; a call never made (the
// frame's max_calls, a refused call) never sets it, and nothing is left set when the module stops. A byte that
// cannot be read is left alone (`held()` false: the runtime does not make the call).
class HoldOne {
public:
    HoldOne(CoopPuppet::Guest& guest, const CoopPuppet::Call& call);
    ~HoldOne();
    HoldOne(const HoldOne&) = delete;
    HoldOne& operator=(const HoldOne&) = delete;
    bool held() const { return ok_; }

private:
    CoopPuppet::Guest& guest_;
    std::uint64_t at_ = 0;
    std::uint8_t was_ = 0;
    bool written_ = false;
    bool ok_ = true;
};
// The runtimes' invoke with that guard: `raw` makes the game call (x0, or nothing when it could not), inside a
// HoldOne for the call. A hold_one byte that cannot be read: not made, nothing (the frame ends there, as a failed call).
std::optional<std::uint64_t> Invoke(CoopPuppet::Guest& guest, const CoopPuppet::Call& call,
                                    const std::function<std::optional<std::uint64_t>(const CoopPuppet::Call&)>& raw);
// fix-crash-own-call-note-0144: the order of the caller whose call is being made (the one the last Next asked; 0: the
// puppet director). The calc thread, between Next and the next Next (inside RunFrame's invoke).
int CurrentOrder();
// design-element-fx-0152 P2: where a call's result returned in memory (the callee's x8) lands this frame: 128 bytes, read
// right after the call. A runtime that knows the place says it before its RunFrame; 0: this one does not (the
// emulator's cave). The calc thread.
void SetResultPlace(std::uint64_t at);
std::uint64_t ResultPlace();
// Tests only: the callers added so far are dropped, and who is asked first is
// `first` (the puppet director by default; a test sets a stand-in).
void ResetForTest(Caller first = {});

} // namespace CoopCallers
