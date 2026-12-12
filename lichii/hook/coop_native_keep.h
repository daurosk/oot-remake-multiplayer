// SPDX-License-Identifier: GPL-3.0-or-later
//
// Row 405 (owner, rc7: "the game gets desynced for a little bit then syncs back and it looks like things just
// teleported"; "I ran across the field and sometimes the puppet teleported forward").
//
// Another player's REAL Player (row 11, the native copy) walks by itself: its player's move stick is handed to it
// each game frame (coop_player_input.h Queue) and the game's own Player code moves it. Nothing kept it on its
// player's place except a put-back past kNativeFarM (1.5 m), at once and unlogged (Director, coop_puppet.cpp). Any
// difference between the two games (frame times, a merged or repeated stick frame, a slope, a step) adds up while
// they run, so it drifted a metre and a half off unseen, then jumped there in one frame: a teleport, forward when
// it had fallen behind.
//
// Keep: each game frame the real Player is moved a little toward where its player is (the same place their puppet
// would be drawn), on the ground plane only (its own Player code keeps it on the floor), and only past a dead band
// (the stick moves it; the band is the small lead the live stick has over the show delay's place). At most
// kNudgeMaxMps, so a step of it is never seen (a 60 fps frame: 6.7 cm at most). Past the far distance it waits
// (design-native-keep-patience-0142): the nudge goes on and a timer runs; it is put there only once it has stayed
// past the far distance for kFarWaitMs (another floor, a body that does not follow), or at once past kFarNowM (a
// real stray: a warp, a lost second). No emulator code: tests/lichii/native_keep_test.cpp.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>
#include <string_view>

namespace CoopNativeKeep {

using Vec3 = std::array<float, 3>;  // x, y (up), z

// Off by this much on the ground plane, nothing is done (metres).
inline constexpr float kDeadM = 0.3f;
// What is past the dead band closes by 1 - e^(-dt/kTauMs) a frame.
inline constexpr float kTauMs = 150.0f;
// And by at most this many metres a second.
inline constexpr float kNudgeMaxMps = 4.0f;
// A frame counts as at most this (a hitch, a load: no big step after it).
inline constexpr double kMaxStepMs = 50.0;
// design-native-keep-patience-0142 (row 405, owner rc7: "sometimes the puppet teleported forward"): the put-back
// at the far distance was instant and had no memory, so a gap the nudge closes in under half a second (2 m at
// 4 m/s: ~0.45 s) was shown as a teleport. Past the far distance (in space) the nudge goes on and a timer runs;
// put there only once the gap has stayed past it this long (a height gap: another floor, which no ground nudge
// closes), or at once past kFarNowM. Our starting values, not the game's: the proof line's waits tune them.
inline constexpr double kFarWaitMs = 600.0;
inline constexpr float kFarNowM = 6.0f;

enum class Kind { none, nudge, snap };
// What this frame did to the far timer (the proof line counts them).
enum class Wait { none, started, closed, put };

struct Keep {
    Kind kind = Kind::none;
    Vec3 to{};         // where to put it (nudge, snap)
    float gap = 0.0f;  // how far off it was (nudge: on the ground plane; snap: in space)
    double far_ms = 0.0;  // the far timer after this frame: how long it has been past the far distance (0: not)
    Wait wait = Wait::none;
};

inline float Distance(const Vec3& a, const Vec3& b) {
    const float x = a[0] - b[0], y = a[1] - b[1], z = a[2] - b[2];
    return std::sqrt(x * x + y * y + z * z);
}

// `at`: where the real Player is now; `want`: where its player is (taken to this frame); `dt_ms`: since the last
// call (0 on the first: no nudge, and past `far_m` put there at once: no wait from before a swap or a join);
// `far_m`: past this, the wait (the Director's kNativeFarM); `far_ms`: the far timer the last call returned
// (Keep::far_ms; 0 after any clear of the caller's).
// Row 432 (owner rc13: "the puppet is extremely jumpy when looking at another player moving around"): the nudge
// is the place only, never a move of its own on top. rc9..rc13 added the real Player's own velocity x dt to it
// (2ddb9cb69, for a setter thought to land after the Player's own move). It lands before it: the Player then moved
// its own step again from there, twice a frame, so a running Player (already a little ahead: its stick plays before
// the show delay's place) ran off up to 1.5 m and was put back at once, ~1.6 m, up to 6 times in 5 s (owner rc13 B:
// "38 of 300 frames nudged (ground gap max 1.49 m), 4 put there at once (max 1.68 m)"; rc8 without it: no put-back,
// gap max 0.94 m). tests/lichii/native_keep_test.cpp "row 432".
inline Keep Step(const Vec3& at, const Vec3& want, double dt_ms, float far_m, double far_ms) {
    Keep k;
    for (float v : at) {
        if (!std::isfinite(v)) return k;
    }
    for (float v : want) {
        if (!std::isfinite(v)) return k;
    }
    const bool waiting = far_ms > 0.0;
    const float d = Distance(at, want);
    if (d > far_m) {
        const double waited = waiting && dt_ms > 0.0 ? far_ms + dt_ms : (dt_ms > 0.0 ? dt_ms : 0.0);
        if (!(dt_ms > 0.0) || d > kFarNowM || waited >= kFarWaitMs) {
            k.kind = Kind::snap;
            k.to = want;
            k.gap = d;
            k.wait = waiting ? Wait::put : Wait::none;
            return k;  // (far_ms 0: put there, a new start)
        }
        k.far_ms = waited;
        k.wait = waiting ? Wait::none : Wait::started;
    } else if (waiting) {
        k.wait = Wait::closed;  // back under the far distance by itself: no put-back
    }
    const float dx = want[0] - at[0], dz = want[2] - at[2];
    const float h = std::sqrt(dx * dx + dz * dz);
    if (h <= kDeadM || !(dt_ms > 0.0)) return k;  // (a wait on a height gap alone: the timer only)
    const double dt = std::min(dt_ms, kMaxStepMs);
    const float excess = h - kDeadM;
    const float close = excess * (1.0f - std::exp(-static_cast<float>(dt) / kTauMs));
    const float step = std::min(close, kNudgeMaxMps * static_cast<float>(dt) / 1000.0f);
    k.kind = Kind::nudge;
    k.gap = h;
    k.to = at;
    k.to[0] += dx / h * step;
    k.to[2] += dz / h * step;
    return k;
}

// JUMP (owner rc0130-cand 7c3cbe93f: "when I jump on my screen, the puppet doesn't jump"). While its player holds
// something (a carried player, a Cucco or other object, a bomb) their REAL Player stays shown whatever their command
// (Planner: third_lifter; any other player in the air is shown by their look donor). It gets the move stick only
// (CoopPlayerInput::MovementOnly: no button, so no jump of its own; its own ledge hop only when its own path, up to
// 0.8 m off its player's, leaves the same ledge in the same frame) and the keep above moves it on the ground plane
// only, so it stayed on the floor through its player's jump, ledge hop or fall.
//
// In the air (InAir): the Director puts it on its player's whole place each frame with the game's setter, gravity 0,
// and what its Lifter holds goes up and down with it. The body's own jump is not asked for: it would need a button
// on a body that may have none, start from its own place and frame, and never cover a fall or a knock-back; the
// player's own arc, already sent with every sample, is the one both screens must show.
//  - In: its player's command is an air one (AirCommand). Not by height alone: on a slope or a stair the body runs up
//    to 0.8 m off on the ground plane, 0.3 to 0.5 m in height, and a height rule would put it back in small jumps
//    there (row 432's "extremely jumpy"). Height alone only past kAirFarM while it holds (a command not on the list).
//  - Out: a ground command again, on their height (under kAirEndM) and their place no longer rising or falling
//    (under kAirEndMps): its own gravity and the keep above from there.
inline constexpr float kAirFarM = 0.75f;
inline constexpr float kAirEndM = 0.10f;
inline constexpr float kAirEndMps = 1.0f;
// The Player's AS commands off the ground (its command table, Player_Child / Player_Adult: "Jump", "JumpNearCriff",
// "JumpSand", "JumpStagger", "Fall", "FallSpiderWeb", "CliffHoldFall", "BackFlip", "SideStep", "CutJumpSt" /
// "CutJumpEd", "ClimbJump", "CliffHoldJump"...). The table has no carry jump of its own (the Lift* commands are
// LiftUp, LiftWait, LiftPut...: the arms, on the upper slot), so a holder's hop reads Jump -> Fall -> Land like any
// other. Every landing ("Land", "LandDamage", "SideStepLand", "CutJumpLand"...) is on the ground: the way out.
inline bool AirCommand(std::string_view name) {
    if (name.find("Land") != std::string_view::npos) return false;
    return name.find("Jump") != std::string_view::npos || name.find("Fall") != std::string_view::npos ||
           name == "BackFlip" || name == "SideStep";
}
// `was`: in the air on the frame before; `air_command`: AirCommand of its player's command; `holding`: its Lifter
// holds something; `dy`: their height over its own; `vy`: how fast their place rises (metres a second; 0 unknown).
inline bool InAir(bool was, bool air_command, bool holding, float dy, float vy) {
    if (!std::isfinite(dy) || !std::isfinite(vy)) return false;
    if (air_command) return true;
    const float gap = std::fabs(dy);
    if (!was) return holding && gap > kAirFarM;
    return gap >= kAirEndM || std::fabs(vy) > kAirEndMps;
}

// PLAYER CARRY (carry-fable-6; owner rc0130-cand 897ffd877: on the held player's screen the carrier moved when it
// jumped, never when it walked). A real Player whose Lifter holds a PLAYER is not moved by its stick, and the keep
// above was not run for it, so only the air put moved it. It is put on its player's whole place and facing every
// frame of that carry, in the air or not (an object's holder keeps the ground keep above: it walks by its stick).
inline bool WholePut(bool air, bool player_carry) { return air || player_carry; }

// The proof line: every kReportMs while anything was done, how often and how far it was off.
class Meter {
public:
    static constexpr std::uint64_t kReportMs = 5000;

    // JUMP: a frame its real Player was put on its player's place in the air (InAir); `dy` how far it was off.
    void Air(float dy) {
        ++air_;
        air_max_ = std::max(air_max_, std::fabs(dy));
    }
    // PLAYER CARRY: a frame it was put on its player's place because its Lifter holds a player; `gap` how far off.
    void Carry(float gap) {
        ++carry_;
        if (std::isfinite(gap)) carry_max_ = std::max(carry_max_, gap);
    }
    std::optional<std::string> Step(const Keep& k, std::uint64_t now_ms) {
        if (start_ms_ == 0 || now_ms < start_ms_) start_ms_ = now_ms;
        ++frames_;
        if (k.kind == Kind::nudge) {
            ++nudged_;
            nudge_max_ = std::max(nudge_max_, k.gap);
        } else if (k.kind == Kind::snap) {
            ++snapped_;
            snap_max_ = std::max(snap_max_, k.gap);
        }
        if (k.wait == Wait::started) ++waited_;
        if (k.wait == Wait::closed) ++closed_;
        if (k.wait == Wait::put) ++wait_put_;
        if (now_ms - start_ms_ < kReportMs) return std::nullopt;
        std::optional<std::string> line;
        if (nudged_ != 0 || snapped_ != 0 || waited_ != 0 || closed_ != 0 || air_ != 0 || carry_ != 0) {
            char buf[400];
            std::snprintf(buf, sizeof(buf),
                          "real Player kept on their place: %d of %d frames nudged (ground gap max %.2f m), "
                          "%d waited, %d closed by themselves, %d put there at once (max %.2f m; %d after a wait), "
                          "%d in the air with its player (height gap max %.2f m)",
                          nudged_, frames_, nudge_max_, waited_, closed_, snapped_, snap_max_, wait_put_, air_,
                          air_max_);
            line = buf;
            if (carry_ != 0) {
                std::snprintf(buf, sizeof(buf),
                              "; %d of %d frames put on their place and facing while its Lifter holds a player "
                              "(it was off by max %.2f m)",
                              carry_, frames_, carry_max_);
                *line += buf;
            }
        }
        *this = Meter();
        start_ms_ = now_ms;
        return line;
    }
    void Reset() { *this = Meter(); }

private:
    std::uint64_t start_ms_ = 0;
    int frames_ = 0;
    int nudged_ = 0;
    int snapped_ = 0;
    float nudge_max_ = 0.0f;
    float snap_max_ = 0.0f;
    int waited_ = 0;    // waits started (past the far distance, under kFarNowM)
    int closed_ = 0;    // waits that ended under the far distance with no put-back
    int wait_put_ = 0;  // waits that ended in a put-back
    int air_ = 0;
    float air_max_ = 0.0f;
    int carry_ = 0;
    float carry_max_ = 0.0f;
};

}  // namespace CoopNativeKeep
