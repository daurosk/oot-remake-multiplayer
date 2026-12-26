// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// design-boss-copies-0152 P5: a boss (and each boss part) is drawn on the other players' screens by its owner's bones.
// A copy that only plays its owner's animation is always a few frames off, and each correction is a step one can see.
//
// - Owner: the calc thread reads each of our bosses' bones with its place (OnCalcFrame, the read our forms use); with an
//   OBJECT_SAMPLE of it goes one OBJECT_POSE of the same stamp, from the read whose place is the sample's (Outgoing).
//   Only while another player is in our place. Over the byte budget fewer poses go, never fewer bones.
// - Copy: the poses are kept per OBJECT id (Track: two enemies of one model never share one), blended at the time the
//   copy's place is shown at (Show, from CoopObjects::Place) and written at the skeleton's world build
//   (CoopPose::StageBody). Its own animation plays on under them: its effects and sounds start from it.
// - In and out over kFadeUs. Out: no pose for kQuietUs, its death, our own event, its own reaction (GiveWay), ours now.
//
// No boss is named anywhere. Off (no read, no write, nothing sent) without a session, alone in a place, without the world
// build wrap (nothing drawn), and with LICHII_COOP_BOSS_BONES=0. Tested in tests/lichii/boss_bones_test.cpp.

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <vector>

#include "coop/protocol/messages/objects.hpp"
#include "coop_pose.h"

namespace CoopBossBones {

namespace proto = coop::protocol;

// Start values, not measured in a game (design "Changes 2").
inline constexpr std::size_t kOwnerBytes = 60'000;    // a second, all bosses of one owner, as it leaves that owner
inline constexpr std::size_t kRelayBytes = 180'000;   // a second, one owner's bones to all receivers (the server's own
                                                      // cap: SessionConfig::object_pose_relay_bytes_per_second)
inline constexpr std::uint64_t kWholeUs = 450'000;    // every bone goes whole again within this (and one send)
inline constexpr std::size_t kFirstSends = 4;         // the first sends carry all bones whole, split over so many
inline constexpr std::uint64_t kPartsWaitUs = 600'000;  // a bone whose move and size never came has none on the wire
inline constexpr std::uint64_t kSlowestUs = 100'000;  // a boss that cannot have a pose this often gets none at all
inline constexpr std::uint64_t kFadeUs = 100'000;     // in and out
inline constexpr std::uint64_t kQuietUs = 250'000;    // no pose this long: back to the animation
inline constexpr std::uint64_t kCaptureUs = 100'000;  // a read older than this is not sent
inline constexpr std::size_t kKeepPoses = 32;         // ~1 s at 30 a second: past the longest delay a copy is shown at
inline constexpr float kFrameSlack = 12.0f;           // frames a copy's own animation may be off under the bones
inline constexpr int kUnitStep = 2;                   // a move or size changed: more than this many wire units
inline constexpr int kTold = 2;                       // a changed value goes at least this often (one may be lost)

// How often a boss's sample, and its pose, may go (Sync::SampleStepUs): with one other player at each walk (~33 ms: the
// step is under two frames, so an early walk is not skipped), 20 a second up to three, 15 from four on.
constexpr std::uint64_t StepUs(std::size_t watchers) {
    return watchers <= 1 ? 25'000 : watchers <= 3 ? 50'000 : 60'000;
}
// The bytes a second an owner's poses may take with so many receivers.
constexpr std::size_t BudgetFor(std::size_t watchers) {
    const std::size_t share = kRelayBytes * 9 / 10 / (watchers == 0 ? 1 : watchers);
    return share < kOwnerBytes ? share : kOwnerBytes;
}

// Every bone of a body, by index; the parts a bone has.
using Body = std::vector<CoopPose::BonePose>;

// ---- the owner's stream of one object
class Encoder {
public:
    // The pose to send for `body` now; its bones list may be empty (nothing changed: the pose still says "the same").
    proto::ObjectPose Next(std::uint32_t skeleton, const Body& body, std::uint64_t now_us);
    static std::size_t WireBytes(const proto::ObjectPose& pose);

private:
    struct Bone {
        proto::PoseBone sent;  // as last told
        int rotation_told = 0, translation_told = 0, scale_told = 0;
        bool whole = false;    // told whole once
    };
    std::uint32_t skeleton_ = 0;
    std::vector<Bone> bones_;
    std::size_t cursor_ = 0;     // the next bone to go whole
    std::size_t started_ = 0;    // bones told whole since the start (up to all)
    std::uint64_t last_us_ = 0;
};

// Which of our bosses get poses: by bytes, the bosses before their parts, each at least one every kSlowestUs.
struct Load {
    proto::ObjectId id;
    bool part = false;
    std::size_t bytes = 0;  // of one pose
    bool on = false;        // had poses so far (kept a little over the budget, so it does not flap)
};
std::vector<proto::ObjectId> Fit(std::vector<Load> loads, std::size_t bytes_per_second);

// ---- the copy's side: one object's poses
class Track {
public:
    enum class Took { yes, late, stale };
    Took Add(const proto::ObjectPose& pose, std::uint64_t now_us);
    // The bones at the owner's time `t`, blended from the two poses around it, the newest held up to kQuietUs past it.
    // nullopt: not every bone has come, no pose that old, or none for too long.
    std::optional<CoopPose::Pose> At(std::uint64_t t) const;
    bool Whole() const { return whole_; }
    std::uint8_t Player() const { return player_; }
    std::uint16_t Epoch() const { return epoch_; }
    std::uint64_t HeardUs() const { return heard_us_; }
    std::uint64_t NewestUs() const { return poses_.empty() ? 0 : poses_.back().time; }

private:
    struct Kept {
        std::uint64_t time = 0;
        Body body;
    };
    void Start(const proto::ObjectPose& pose);
    std::uint8_t player_ = 0;
    std::uint16_t epoch_ = 0;
    std::uint32_t skeleton_ = 0;
    proto::SampleTime newest_;
    std::uint64_t heard_us_ = 0;
    Body body_;                              // every bone as last told
    std::vector<std::uint64_t> first_us_;    // when each bone was first told (0: never)
    std::vector<std::uint8_t> parts_came_;   // its move or size came
    bool whole_ = false;
    std::deque<Kept> poses_;
};

// How much of the bones is shown: up and down over kFadeUs.
class Fade {
public:
    float Step(bool on, std::uint64_t now_us);
    float Weight() const { return weight_; }

private:
    float weight_ = 0.0f;
    std::uint64_t last_us_ = 0;
};

// ---- the game's side. Off until the game turns it on (tests of other parts never see it).
void SetOn(bool on);
bool On();

// Present thread, after each walk: our bosses and parts another player may see (none: nothing is read).
struct Source {
    std::uint64_t actor = 0;
    proto::ObjectId id;
    bool part = false;
};
void SetSources(std::vector<Source> sources);
// Present thread: the poses that go with this walk's samples of our bosses.
std::vector<proto::ObjectPose> Outgoing(const std::vector<proto::ObjectSample>& samples, std::size_t watchers,
                                        std::uint64_t now_us, std::uint64_t steady_us);
// Network thread: a received pose; `now_us` on the server's clock.
void Receive(const proto::ObjectPose& pose, std::uint64_t now_us);

// Present thread, each frame the copies are placed: the copies whose place we put, each with its owner and the owner's
// time it is shown at. A copy not named any more fades back to its animation.
struct Shown {
    std::uint64_t actor = 0;
    proto::ObjectId id;
    std::uint8_t owner = 0;
    std::uint64_t t = 0;
};
void Show(std::vector<Shown> shown, std::uint64_t steady_us);
// Any thread: this copy plays a reaction of its own (its stun or death) that its owner's animation does not cover
// either: the bones give way while this keeps being said.
void GiveWay(std::uint64_t actor, std::uint64_t steady_us);
// Any thread: this copy is drawn by its owner's bones now (more than half).
bool Drives(std::uint64_t actor);

// Calc thread, each frame between CoopPose::OnCalcFrame and CoopPose::PublishPoses.
void OnCalcFrame(CoopPuppet::Guest& guest, std::uint64_t steady_us);
// No session, or another scene.
void Reset();

// Since the last take: for the log.
struct Counts {
    std::size_t sent = 0, sent_bytes = 0, left_out = 0;  // left out: over the budget (a later one goes)
    std::size_t received = 0, late = 0, written = 0, refused = 0;
    std::size_t frames = 0;                    // calc frames that read or wrote one
    std::uint64_t cost_us = 0, cost_most_us = 0;  // what they took, all and the longest
};
Counts TakeCounts();

}  // namespace CoopBossBones
