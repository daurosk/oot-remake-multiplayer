// owner8 form control, phase 1 (reports/design-owner8-form-control-2.md section 2, review rule B1): what the form's
// own character controller is told each frame, as Link's actions tell his: where to head, and to stand when the stick
// is at rest. The speed while moving stays the kind's own (its Walk / Run module or its clip); nothing here writes one.
// Pure: no game memory. The calls themselves (the controller's own slots 0x50 / 0x78) are made by
// coop_enemy_forms_game.cpp through the call queue, only on the proven controller class (addr below).
#pragma once

#include <array>
#include <cstdint>
#include <optional>

namespace CoopFormDrive {

// The game's ONE character controller class (design-owner8-form-control-2 resolve item 2; dump f_7100539cd0 /
// f_7100539e20 / f_7100539df0): cct = [[[[[actor+0x270]+0x50]+0x20]+0x10]+8] (CoopLiftPlayer carried_gravity::kChain),
// its mover inner = [cct+0x28]: wanted direction inner+0x1c0 (3 x f32), wanted speed inner+0x1d8 (m/s).
// Slot 0x50 (cct, const f32x3* unit dir): writes the direction, inner+0x20 |= 2 when it changed, inner+0x310 |= 1.
// Slot 0x78 (cct, const f32x3* v): |v| under a tiny value -> slot 0x70 (speed 0), the direction untouched; else
// slot 0x50 (v / |v|) then slot 0x70 (|v|). So a zero vector = "wanted speed 0".
namespace addr {
inline constexpr std::uint64_t kControllerVtable = 0x4c34f10;  // main+ (thrown_velocity::kControllerVtable)
inline constexpr std::uint64_t kSlotSetDir = 0x50;
inline constexpr std::uint64_t kSetDir = 0x539e20;             // main+
inline constexpr std::uint64_t kSlotSetVelocity = 0x78;
inline constexpr std::uint64_t kSetVelocity = 0x539cd0;        // main+ (thrown_velocity::kSetLinearVelocity)
inline constexpr std::uint64_t kMover = 0x28;                  // cct -> its mover (a POINTER step)
inline constexpr std::uint64_t kMoverDir = 0x1c0;              // mover+ wanted direction (3 x f32)
inline constexpr std::uint64_t kMoverSpeed = 0x1d8;            // mover+ wanted speed (f32, m/s)
// actor -> cct (the getter QueryPhysicsCctGetForwardSpeedMps main+0x2aa9e40; CoopLiftPlayer::carried_gravity::kChain)
inline constexpr std::array<std::uint64_t, 5> kChain{0x270, 0x50, 0x20, 0x10, 8};
}  // namespace addr

// scrub-owner-change-0152: an enemy copy that stood still when it became ours, and its controller is still told to
// walk (mover+0x1d8): a speed our own AI set while the owner's places held the body (a Deku Scrub's Flee sets it each
// frame and takes it back only within 0.2 m of its home; the owner's Dive came first, and no later action of the scrub
// touches it). As a copy it did nothing; as ours it slides the body to the next wall. True: clear it once.
inline constexpr float kLeftoverSpeed = 0.05f;  // m/s
inline bool LeftoverSpeed(bool stood_still, std::optional<float> wanted_speed) {
    return stood_still && wanted_speed && (*wanted_speed > kLeftoverSpeed || *wanted_speed < -kLeftoverSpeed);
}

// The most the head direction is turned from the body's facing in one frame (degrees). The kinds' walk modules turn
// into Turn / QuickTurn when the place is outside their in-range angle (QueryCalcSubsTwoVecAngleXZ /
// SelectorRangeAntiChattering, design-form-move-tools/walktree.txt:75, :147, :350); the range values are not printed
// there, so the design's cap is used for every kind until a kind's own (Kind::turn_deg) is read.
inline constexpr float kTurnDegPerFrame = 24.0f;

enum class Want : std::uint8_t { none, head, stop };

struct Out {
    Want want = Want::none;
    // head: the flat unit direction (x, 0, z) for slot 0x50 (yaw = atan2(x, z)); stop: (0, 0, 0) for slot 0x78.
    std::array<float, 3> dir{};
    bool operator==(const Out&) const = default;
};

struct In {
    bool held = false;                     // the player's stick is past the dead zone and ours (not no_input)
    std::optional<float> stick_yaw;        // radians, atan2(x, z) (Pad::stick_yaw)
    std::optional<float> facing_yaw;      // the BODY's facing, radians (B1: the walk's turn test is against it)
    float turn_deg = kTurnDegPerFrame;     // the kind's cap (<= 0: kTurnDegPerFrame)
    bool busy = false;                     // an ability, hop, hit reaction, pose, world verb or retry holds slot 0
    bool hop_now = false;                  // a hop / circle kind: its own move turns it; never headed
    bool rest_verb = false;                // slot 0 holds the kind's Wait / Walk / Run (no world verb)
};

// The frame's want: busy -> none; held -> head (from the facing, turned toward the stick by at most turn_deg) unless
// a hop kind or a yaw is unread; at rest -> stop on EVERY frame while slot 0 holds a rest verb.
Out Step(const In& in);

// `from` turned toward `to` by at most `max_deg` (radians in and out, the short way round).
float TurnToward(float from, float to, float max_deg);
// The angle between two yaws, degrees 0..180.
float AngleDeg(float a, float b);
// Only the proven class is called: the controller's vtable is main+kControllerVtable and the slot to call reads the
// proven function (head: slot 0x50 = main+kSetDir; stop: slot 0x78 = main+kSetVelocity). Else no call (today's ask).
bool CallOk(std::uint64_t main, std::uint64_t vtable, std::uint64_t function, Want want);
// The flat unit vector of a yaw.
std::array<float, 3> DirOf(float yaw);

// The probe lines F2 / F3 (design section 2): which frames of a run (walk start or rest start) print, at most kLines a
// run kind per form. Step(in_run) is called every frame; it answers the run's frame number on a printing frame.
class Probe {
public:
    static constexpr int kLines = 8;
    explicit Probe(std::array<std::uint32_t, 5> at) : at_(at) {}
    std::optional<std::uint32_t> Step(bool in_run);
    void Reset() { frame_.reset(); lines_ = 0; }

private:
    std::array<std::uint32_t, 5> at_;
    std::optional<std::uint32_t> frame_;  // this run's frame (none: not in a run)
    int lines_ = 0;
};
inline constexpr std::array<std::uint32_t, 5> kWalkProbeAt{0, 3, 6, 12, 30};
inline constexpr std::array<std::uint32_t, 5> kRestProbeAt{0, 3, 6, 12, 60};
// F3: body speed over this at rest frame 60 with wanted 0 = "STOP FAILED" (the push is outside the mover).
inline constexpr float kStopFailedMps = 0.15f;

}  // namespace CoopFormDrive
