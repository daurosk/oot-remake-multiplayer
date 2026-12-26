// fix-create-oom-crash-0144: one create gate for a scene, shared by the puppets' Director and the fairies' (Navi) Director.
//
// The game's actor memory runs out in a full scene (Castle Town Market: dozens of NPCs). The game then drops most
// creates (state 4, Director::Pending::drop), but one of its own paths does not check: when the actor's effect user
// gets no array from its heap (tryAlloc at main+0x871a3c returns 0), the binder at main+0x32b6d0 still writes into it, a
// write at guest 0 (crash lr 0x8034b858; reports/rca-crash-create-8034b858-0144-2.md). Every create we repeat into a
// full scene is another try at that path: before this gate each slot asked again every 1-5 s on its own, a native and
// its _Carry donor together, so a few players in the Market made hundreds of drops and a crash per ~66-321 of them.
//
// - Back-off: a state-4 drop in a scene starts ONE wait for every create in that scene (5 s, then 10 s at most); a new
//   scene (the load frees the memory), a create the game made, or a body of ours deleted (memory freed) starts again
//   at none. fix-regress-lichii-0144: 10 s at most, no longer 40 s: hookshot patch 0094 now guards the game's own
//   unchecked path (no write at guest 0), so the wait only spaces the tries; one heavy create in flight and 5-10 s
//   between drops is still far below v0.14.3's every slot every 1-5 s, and a player's body is never held out longer
//   than one 10 s wait plus its own create.
//   fix-create-oom-guard-v4-0152 (row 2571): the copies' Director (coop_spawn.cpp: shots, enemies, drops) shares it too;
//   Longshot 4's guard of the game's path is patches-v4 0106.
// - One heavy create in flight: a Player-effect body (a puppet copy or a real Player copy) or a Navi look copy is
//   asked only while no other heavy create is waiting for the game's answer (any Director sharing the gate). Players'
//   bodies first: a Navi look copy does not take the claim while a player's body wants one (WantPlayerBody).
// Any thread (a mutex); the Directors call it from their own frame.
#pragma once

#include <algorithm>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>

namespace CoopCreateGate {

inline constexpr std::uint64_t kFirstWaitMs = 5000;
inline constexpr std::uint64_t kMaxWaitMs = 10000;
// A player's body that wanted the claim this recently keeps a Navi look copy from taking it (the Directors ask each frame).
inline constexpr std::uint64_t kPlayerFirstMs = 1000;
// A heavy create's claim not given back (its Director or slot went before the answer) ends by itself after this: longer
// than the Director's create timeout (10 s), so a slow answer is never overtaken.
inline constexpr std::uint64_t kClaimMaxMs = 15000;

class Gate {
public:
    struct Drop {
        std::uint64_t wait_ms = 0;  // the wait this drop began
        int drops = 0;              // drops in this scene so far (1: the first)
    };
    // A create the game dropped (state 4) in `scene`: every create there waits (kFirstWaitMs, doubled each drop up to
    // kMaxWaitMs).
    Drop Dropped(const std::string& scene, std::uint64_t now_ms) {
        std::lock_guard lock(mutex_);
        Scene(scene);
        step_ms_ = step_ms_ == 0 ? kFirstWaitMs : std::min(step_ms_ * 2, kMaxWaitMs);
        until_ms_ = std::max(until_ms_, now_ms + step_ms_);
        return Drop{step_ms_, ++drops_};
    }
    // What is left of the scene's wait (0: creates may go).
    std::uint64_t WaitLeft(const std::string& scene, std::uint64_t now_ms) {
        std::lock_guard lock(mutex_);
        Scene(scene);
        return now_ms < until_ms_ ? until_ms_ - now_ms : 0;
    }
    // A create the game made (taken), or a body of ours it deleted, in `scene`: there was (or now is) room, so the
    // back-off starts again at none (a drop after this waits kFirstWaitMs). The claim is kept (Release gives it back).
    void Room(const std::string& scene) {
        std::lock_guard lock(mutex_);
        Scene(scene);
        step_ms_ = 0;
        until_ms_ = 0;
    }
    // A player's body (not a Navi look copy) wants a heavy create now (waiting at the back-off or the claim).
    void WantPlayerBody(std::uint64_t now_ms) {
        std::lock_guard lock(mutex_);
        player_want_ms_ = now_ms;
        player_wanted_ = true;
    }
    // One heavy create in flight: true when `owner`'s slot may ask (it holds the claim now), false while another's
    // create waits for its answer. `navi`: a Navi look copy, which waits while a player's body wants the claim.
    bool Claim(const void* owner, std::uint8_t slot, std::uint64_t now_ms, bool navi = false) {
        std::lock_guard lock(mutex_);
        if (owner_ != nullptr && !(owner_ == owner && slot_ == slot) && now_ms < claim_ms_ + kClaimMaxMs) return false;
        if (navi && player_wanted_ && now_ms < player_want_ms_ + kPlayerFirstMs && !(owner_ == owner && slot_ == slot)) {
            return false;
        }
        owner_ = owner;
        slot_ = slot;
        claim_ms_ = now_ms;
        return true;
    }
    // The slot's heavy create was answered (made, dropped, refused, timed out) or never asked: the claim is free.
    void Release(const void* owner, std::uint8_t slot) {
        std::lock_guard lock(mutex_);
        if (owner_ == owner && slot_ == slot) owner_ = nullptr;
    }
    bool Holds(const void* owner, std::uint8_t slot) const {
        std::lock_guard lock(mutex_);
        return owner_ == owner && slot_ == slot;
    }
    int DropsHere() const {
        std::lock_guard lock(mutex_);
        return drops_;
    }

private:
    // A new scene (never the empty name of a load): no wait, no drops, no claim kept from the last one.
    void Scene(const std::string& scene) {
        if (scene.empty() || scene == scene_) return;
        scene_ = scene;
        step_ms_ = 0;
        until_ms_ = 0;
        drops_ = 0;
        owner_ = nullptr;
        player_wanted_ = false;
    }

    mutable std::mutex mutex_;
    std::string scene_;
    std::uint64_t step_ms_ = 0;
    std::uint64_t until_ms_ = 0;
    int drops_ = 0;
    const void* owner_ = nullptr;
    std::uint8_t slot_ = 0;
    std::uint64_t claim_ms_ = 0;
    std::uint64_t player_want_ms_ = 0;
    bool player_wanted_ = false;
};

// The game's one gate: the puppets' and the fairies' Directors share it (coop_puppet.cpp, coop_fairy.cpp). A Director
// made alone (tests) has a gate of its own.
inline std::shared_ptr<Gate> Shared() {
    static const std::shared_ptr<Gate> gate = std::make_shared<Gate>();
    return gate;
}

}  // namespace CoopCreateGate
