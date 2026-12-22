// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_callers.h"

#include <algorithm>
#include <mutex>
#include <utility>
#include <vector>

namespace CoopCallers {
namespace {

struct Callers {
    // fix-frame-deadlock-throw-0152: a caller's own step may Add another caller (a copy that starts to burn: the
    // Mover's step -> CoopBurnLookGame::Copies -> Add). One mutex for both was locked twice by the calc thread
    // ("resource deadlock would occur"): every frame of the burn then ended there, with no call of anyone's made.
    std::mutex mutex;           // one question at a time; held while the callers run
    std::mutex added_mutex;     // `added` only; nothing is called while it is held, so Add is safe from anywhere
    std::vector<std::pair<int, Caller>> added;   // by Add; they join the list as the next frame starts
    std::vector<std::pair<int, Caller>> list;
    Caller first;               // empty: the puppet director
    std::size_t current = 0;    // who made the last call (the calc thread only)
};

Callers& The() {
    static Callers callers;
    return callers;
}

// (mutex held, at a frame's start: `current` names a place in the list only within a frame)
void TakeAdded(Callers& c) {
    std::vector<std::pair<int, Caller>> added;
    {
        std::lock_guard lock(c.added_mutex);
        added.swap(c.added);
    }
    for (auto& a : added) {
        const auto at = std::upper_bound(
            c.list.begin(), c.list.end(), a.first,
            [](int o, const std::pair<int, Caller>& e) { return o < e.first; });
        c.list.insert(at, std::move(a));
    }
}

} // namespace

void Add(int order, Caller caller) {
    Callers& c = The();
    std::lock_guard lock(c.added_mutex);
    c.added.emplace_back(order, std::move(caller));
}

std::optional<CoopPuppet::Call> Next(CoopPuppet::Guest& guest, bool after_call,
                                     std::uint64_t result, std::uint64_t now_ms) {
    Callers& c = The();
    std::lock_guard lock(c.mutex);
    if (!after_call) {
        TakeAdded(c);
    }
    // Caller 0 is the puppet director, then the others by order. Each is asked
    // once a frame (after_call false) when its turn comes and gets the result
    // of each call it made; the turn passes on when it has no more calls.
    const auto step = [&](std::size_t i, bool after, std::uint64_t r) {
        if (i == 0) {
            return c.first ? c.first(guest, after, r, now_ms)
                           : CoopPuppet::TheDirector().Step(guest, after, r, now_ms);
        }
        return c.list[i - 1].second(guest, after, r, now_ms);
    };
    const std::size_t count = c.list.size() + 1;
    std::optional<CoopPuppet::Call> call;
    std::size_t i = 0;
    if (after_call && c.current < count) {
        call = step(c.current, true, result);
        i = c.current + 1;
    }
    for (; !call && i < count; ++i) {
        call = step(i, false, 0);
        c.current = i;
    }
    return call;
}

std::size_t RunFrame(CoopPuppet::Guest& guest, std::uint64_t now_ms, std::size_t max_calls,
                     const std::function<std::optional<std::uint64_t>(const CoopPuppet::Call&)>& invoke) {
    std::size_t made = 0;
    auto call = Next(guest, false, 0, now_ms);
    while (call && made < max_calls) {
        const auto x0 = invoke(*call);
        if (!x0) {
            break;
        }
        ++made;
        call = Next(guest, true, *x0, now_ms);
    }
    return made;
}

HoldOne::HoldOne(CoopPuppet::Guest& guest, const CoopPuppet::Call& call) : guest_(guest), at_(call.hold_one) {
    if (at_ == 0) return;
    if (!guest_.Read(at_, &was_, 1)) {
        ok_ = false;
        return;
    }
    if (was_ != 1) {
        const std::uint8_t one = 1;
        written_ = guest_.Write(at_, &one, 1);
        ok_ = written_;
    }
}

HoldOne::~HoldOne() {
    if (written_) guest_.Write(at_, &was_, 1);
}

std::optional<std::uint64_t> Invoke(CoopPuppet::Guest& guest, const CoopPuppet::Call& call,
                                    const std::function<std::optional<std::uint64_t>(const CoopPuppet::Call&)>& raw) {
    const HoldOne hold(guest, call);
    if (!hold.held()) return std::nullopt;
    return raw(call);
}

int CurrentOrder() {
    Callers& c = The();
    std::lock_guard lock(c.mutex);
    return c.current == 0 || c.current > c.list.size() ? 0 : c.list[c.current - 1].first;
}

namespace {
std::uint64_t g_result_place = 0;  // (the calc thread only)
}  // namespace

void SetResultPlace(std::uint64_t at) { g_result_place = at; }
std::uint64_t ResultPlace() { return g_result_place; }

void ResetForTest(Caller first) {
    Callers& c = The();
    std::lock_guard lock(c.mutex);
    {
        std::lock_guard added(c.added_mutex);
        c.added.clear();
    }
    c.list.clear();
    c.first = std::move(first);
    c.current = 0;
}

} // namespace CoopCallers
