// SPDX-License-Identifier: GPL-3.0-or-later
// Row 312 (patch 0062): the lift's mode word for Hookshot's action-prompt guard (coop_lift_prompt.h).
#include "coop_lift_prompt.h"

#include <atomic>

namespace CoopLiftPrompt {
namespace {
// A plain word (Hookshot's C reads it with __atomic_load_n); written here only through std::atomic_ref.
alignas(64) std::uint32_t g_word = 0;
std::atomic_ref<std::uint32_t> TheWord() { return std::atomic_ref<std::uint32_t>(g_word); }
std::atomic<bool> g_carried{false};
std::atomic<bool> g_form_hides{false};
void Store() {
    const Mode mode = ModeOf(g_carried.load(std::memory_order_relaxed), g_form_hides.load(std::memory_order_relaxed));
    TheWord().store(static_cast<std::uint32_t>(mode), std::memory_order_relaxed);
}
}  // namespace

void SetCarried(bool carried) {
    g_carried.store(carried, std::memory_order_relaxed);
    Store();
}

void SetFormHides(bool form_hides) {
    g_form_hides.store(form_hides, std::memory_order_relaxed);
    Store();
}

Mode Get() { return static_cast<Mode>(TheWord().load(std::memory_order_relaxed)); }

const std::uint32_t* Word() { return &g_word; }

}  // namespace CoopLiftPrompt
