// design-pause-run-v2 phase 3 (reports/design-pause-run-v2-appendix.md D): the actors whose type-0 pause the event
// run's gate REFUSED in the event running now (hookshot/src/coop_event_run_module.cpp Wrap). The game's non-member
// walk (f_80f66e20) asks that pause only for an actor that is in no event and has no opt-out, so a refused actor is
// "not our event's": it follows its owner at once (CoopGuard::Local::follows), is never guessed into our event
// (Sync::EventPartnerWhy own_ai / townsperson) and gives a boss no own time (CoopBossNative::Table::SetEvent's keeps_running, per actor).
//
// Header only, as coop_event_shield.h: the module adds on each refusal, lichii/hook reads. The emulator builds
// lichii/hook without hookshot/src; there nothing is ever added and every rule stays as before (softlock-safe: an
// actor that was never refused keeps issue 144's 8 m rule).
//
// Cleared when the game's event word falls (the event ended), when a scene load starts and when the host's option
// leaves force (CoopEventRun::Frame). Not used on the release side (phase 0 07:22: the release is a no-op).
#pragma once

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <unordered_set>

namespace CoopEventRefused {

// Entries kept at most; when full nothing more is added (those actors wait as today).
inline constexpr std::size_t kCap = 4096;

class Set {
public:
    // A refusal (the pause wrap, any game thread). False when full (not added).
    bool Add(std::uint64_t actor) {
        std::lock_guard lock(mutex_);
        if (actors_.contains(actor)) return true;
        if (actors_.size() >= kCap) {
            ++full_;
            return false;
        }
        actors_.insert(actor);
        return true;
    }
    bool Has(std::uint64_t actor) const {
        std::lock_guard lock(mutex_);
        return actors_.contains(actor);
    }
    std::size_t Size() const {
        std::lock_guard lock(mutex_);
        return actors_.size();
    }
    // Refusals not added because the set was full, since the last Forget.
    std::size_t Full() const {
        std::lock_guard lock(mutex_);
        return full_;
    }
    // Returns how many were dropped.
    std::size_t Forget() {
        std::lock_guard lock(mutex_);
        const std::size_t n = actors_.size();
        actors_.clear();
        full_ = 0;
        return n;
    }

private:
    mutable std::mutex mutex_;
    std::unordered_set<std::uint64_t> actors_;
    std::size_t full_ = 0;
};

inline Set& TheSet() {
    static Set set;
    return set;
}

// When the set is forgotten (CoopEventRun::Frame, once a frame): the event word fell (true -> false), a scene load
// began (false -> true), or the option left force. Edges only, so refusals asked in the frames before our event
// word reads true are kept for the event.
class Forgetter {
public:
    bool Frame(bool event_running, bool scene_loading, bool in_force) {
        const bool forget = (was_event_ && !event_running) || (!was_loading_ && scene_loading) || !in_force;
        was_event_ = event_running;
        was_loading_ = scene_loading;
        return forget;
    }

private:
    bool was_event_ = false;
    bool was_loading_ = false;
};

}  // namespace CoopEventRefused
