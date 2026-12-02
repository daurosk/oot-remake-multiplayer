// SPDX-License-Identifier: GPL-3.0-or-later
//
// Carry seat P0 probe (coord reports/carry-design-b.md, MERGED PLAN; go/no-go for the seat-ride carry).
// Off unless LICHII_COOP_SEAT_PROBE=0|1 (the seat index to ride). One game, once a session: our real Link RIDES the
// first live young remote PUPPET (CoopPuppet_Child*, run with LICHII_COOP_NATIVE_PLAYER=0 so the remote is a puppet)
// that has a Ridable (the probe pack's RidableRef: tools/puppet_pack/build.py add_carry_seat) within kNearM, for
// kWatchFrames frames, then asks the rider to get off (mode 3), and judges. The rules only, no game code
// (tests/lichii/carry_seat_probe_test.cpp); Director::SeatProbeCall (coop_puppet.cpp) is the glue.
//
// The game's ride, read in main (not run before this probe):
// - AINB node OneShotPlayerRideOnLastRiddenAnimal, execute main+0x290f260: rider = [[player+0x270]+0x3a8]
//   (main+0x11dc750: component slot 117), then main+0x2e9d5c0(rider, link*, 1, 0, [main+0x4c7e618]).
//   The Player's own ReactionEaten action (main+0x27f7358) calls the same function the same way.
// - The function refuses (returns 0) unless the link resolves (main+0x379ca0: [link+8]+0x48 == [link+0x10],
//   actor = [link+8]+0x40) to an actor with a Ridable at [[actor+0x270]+0x3a0] (slot 116).
// - Its 2nd int is a mode: the Rider's message handler main+0x2e9fa60 maps three message kinds to modes 1, 2, 3;
//   mode 3 only acts while already riding ([rider+0x190] != -1): the probe tries it as the get-off.
// - While riding, the rider's own link cell is at rider+0x180: [rider+0x188] the record (+0x40 the ridden
//   actor), [rider+0x190] its generation (-1: none).
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <string>

namespace CoopCarrySeatProbe {

using Vec3 = std::array<float, 3>;

namespace addr {
inline constexpr std::uint64_t kRide = 0x2e9d5c0;         // (Rider*, link*, int mode, int seat, x4 = [kRideArgGot])
inline constexpr std::uint64_t kRideArgGot = 0x4c7e618;   // every caller loads x4 from this cell
inline constexpr std::uint64_t kComponentRider = 0x3a8;   // [actor+0x270]+0x3a8 (main+0x11dc750)
inline constexpr std::uint64_t kComponentRidable = 0x3a0; // [actor+0x270]+0x3a0 (checked by kRide)
inline constexpr std::uint64_t kRiderRecord = 0x188;      // the ridden actor's record (+0x40 the actor)
inline constexpr std::uint64_t kRiderGeneration = 0x190;  // u32, -1: riding nothing
inline constexpr std::uint64_t kRiderState = 0x38;        // u32 (kRide branches on == 1): logged only
inline constexpr std::uint64_t kRecordActor = 0x40;
inline constexpr std::int32_t kModeRide = 1;
inline constexpr std::int32_t kModeOff = 3;
}  // namespace addr

inline constexpr float kNearM = 2.5f;          // the puppet must be this near our Link to start
// reports/carry-ride-crash.md (decider): every crashing run rode a copy created that very frame, before its first
// dress. Start only once the same copy actor has been live this many frames (its first dress lands in ~1 s).
inline constexpr int kReadyFrames = 300;
inline constexpr int kRideTries = 3;           // ride calls, each followed by up to kMountFrames of waiting
// P0 seat 0 (21:25 UTC 12-02, seat0-212206): the ride is ASYNCHRONOUS. The 1st call takes the rider from state 0 to
// 1 (pending) and [rider+0x190] names nothing yet; 4 calls on 4 frames then an unbind while state 1 crashed the game
// (0xC0000005). So: one call, wait while state != 0; never unbind until the rider is back at state 0.
inline constexpr int kMountFrames = 120;       // wait for the ride after one call (state 1 = pending)
inline constexpr int kIdleWaitFrames = 240;    // before an unbind: the rider must be back at state 0
inline constexpr int kWatchFrames = 1200;      // ~20 s held
inline constexpr int kOffFrames = 120;         // after the get-off ask
inline constexpr float kGapPassM = 0.020f;     // |(our - host) - first held offset|, max over the watch
inline constexpr int kSettleFrames = 30;       // the first held frames (the mount animation) are not judged
inline constexpr float kMovedPassM = 0.5f;    // the host must walk this far while held (else the gap proves nothing)

// Restraint verbs of Player.action.root (ActionVerb enum, main's rodata order): verb 45 = RestraintRideOnEnemy is
// the one design-a read; a verb outside this set while riding is logged as "not restraint".
inline bool IsRestraintVerb(std::int32_t v) { return v == 45; }

// LICHII_COOP_SEAT_PROBE: "0" / "1" the seat index; unset or anything else: off.
inline std::optional<std::int32_t> SeatFromEnv(const char* v) {
    if (v == nullptr || v[1] != '\0' || (v[0] != '0' && v[0] != '1')) return std::nullopt;
    return v[0] - '0';
}

enum class Do { nothing, bind, ride, get_off, unbind };

struct Frame {
    bool host_ok = false;          // a live young puppet with a Ridable, within kNearM (only read before the ride)
    bool riding_host = false;      // [rider+0x190] != -1 and the record's actor is the host
    bool riding_any = false;       // [rider+0x190] != -1
    std::optional<Vec3> ours;      // our Link's place
    std::optional<Vec3> host;      // the host's place
    std::int32_t verb = -1;        // our Link's main action verb (-1 not read)
    std::int32_t rider_state = -1; // [rider+0x38] (-1 not read); 0 = idle
};

// The probe's steps and its judge. Each Frame() is one game frame of the Director.
class Probe {
public:
    enum class Stage { wait, bind, ride, mount, held, off, idle, done };

    Do Step(const Frame& f, std::string* say) {
        switch (stage_) {
        case Stage::wait:
            if (!f.host_ok) return Do::nothing;
            stage_ = Stage::bind;
            Say(say, "seat probe: host found, binding the link (seat " + std::to_string(seat_) + ")");
            return Do::bind;
        case Stage::bind:
            stage_ = Stage::ride;
            [[fallthrough]];
        case Stage::ride:
            if (f.riding_host) {
                stage_ = Stage::held;
                Say(say, "seat probe: rider holds the host after " + std::to_string(tries_) + " ride call(s) (seat " +
                             std::to_string(seat_) + ")");
                return Track(f, say);
            }
            if (tries_ >= kRideTries) {
                fail_ = "FAIL rider holds nothing after " + std::to_string(tries_) + " ride calls, " +
                        std::to_string(mount_waited_) + " frames waited" + (f.riding_any ? " (it rides another actor)" : "");
                return ToIdle(f, say);
            }
            ++tries_;
            mount_frames_ = 0;
            stage_ = Stage::mount;
            return Do::ride;
        case Stage::mount:
            ++mount_frames_;
            ++mount_waited_;
            if (f.riding_host) {
                stage_ = Stage::held;
                Say(say, "seat probe: rider holds the host after " + std::to_string(tries_) + " ride call(s), " +
                             std::to_string(mount_waited_) + " frame(s) (seat " + std::to_string(seat_) + ")");
                return Track(f, say);
            }
            if (f.riding_any) {
                fail_ = "FAIL the rider rides another actor";
                return ToIdle(f, say);
            }
            if (mount_frames_ == 1 || mount_frames_ % 30 == 0) {
                Say(say, "seat probe: waiting for the ride, frame " + std::to_string(mount_frames_) + ", rider state " +
                             std::to_string(f.rider_state));
            }
            if (f.rider_state != 0) {
                if (mount_frames_ < kMountFrames) return Do::nothing;  // pending: wait, never a 2nd call now
                fail_ = "FAIL the ride stayed pending (rider state " + std::to_string(f.rider_state) + ") for " +
                        std::to_string(kMountFrames) + " frames after call " + std::to_string(tries_);
                return ToIdle(f, say);
            }
            stage_ = Stage::ride;  // back at idle without riding (the game dropped it): one more call
            return Do::nothing;
        case Stage::idle:
            ++idle_frames_;
            if (f.rider_state == 0 && !f.riding_any) {
                Finish(say, fail_ + "; rider idle after " + std::to_string(idle_frames_) + " frames: link unbound");
                return Do::unbind;
            }
            if (idle_frames_ >= kIdleWaitFrames) {
                Finish(say, fail_ + "; rider NOT idle after " + std::to_string(kIdleWaitFrames) + " frames (state " +
                                std::to_string(f.rider_state) + "): link left bound (an unbind here crashed seat 0)");
                return Do::nothing;
            }
            return Do::nothing;
        case Stage::held:
            return Track(f, say);
        case Stage::off:
            ++off_frames_;
            if (!f.riding_any) {
                std::string where = f.ours ? Place(*f.ours) : std::string("not read");
                if (f.ours && f.host && (*f.ours)[1] < (*f.host)[1] - 0.5f) where += " (UNDER the host: check the floor)";
                fail_ = Verdict() + "; got off after " + std::to_string(off_frames_) + " frames at " + where;
                stage_ = Stage::idle;
                idle_frames_ = 0;
                return Do::nothing;
            }
            if (off_frames_ >= kOffFrames) {
                Finish(say, Verdict() + "; FAIL get-off: still riding " + std::to_string(kOffFrames) +
                                " frames after the mode-3 call (link left bound)");
                return Do::nothing;
            }
            return Do::nothing;
        case Stage::done:
            return Do::nothing;
        }
        return Do::nothing;
    }

    explicit Probe(std::int32_t seat) : seat_(seat) {}
    std::int32_t Seat() const { return seat_; }
    Stage Now() const { return stage_; }
    // The ride is asked or on (pending, riding, getting off, waiting for idle): the copy's Dress/Equip must not
    // change what the ride holds (reports/carry-ride-crash.md cause (b)).
    bool Holding() const { return stage_ == Stage::mount || stage_ == Stage::held || stage_ == Stage::off || stage_ == Stage::idle; }
    float GapMax() const { return gap_max_; }
    bool Passed() const { return passed_; }

private:
    // A failed mount: a pending rider is asked to get off first, then unbound only once it is idle again.
    Do ToIdle(const Frame& f, std::string* say) {
        stage_ = Stage::idle;
        idle_frames_ = 0;
        if (f.rider_state != 0) {
            Say(say, "seat probe: mount failed with the rider at state " + std::to_string(f.rider_state) +
                         ": get-off asked before any unbind");
            return Do::get_off;
        }
        return Do::nothing;
    }

    Do Track(const Frame& f, std::string* say) {
        ++held_frames_;
        if (!f.riding_host) {
            ++lost_frames_;
        }
        if (f.verb >= 0 && f.verb != last_verb_) {
            last_verb_ = f.verb;
            Say(say, "seat probe: verb " + std::to_string(f.verb) +
                         (IsRestraintVerb(f.verb) ? " (restraint)" : " (not restraint: verb-45 request is the P0b step)"));
            if (held_frames_ > kSettleFrames) ++verb_changes_;
            any_restraint_ = any_restraint_ || IsRestraintVerb(f.verb);
        }
        if (f.ours && f.host) {
            const Vec3 d{(*f.ours)[0] - (*f.host)[0], (*f.ours)[1] - (*f.host)[1], (*f.ours)[2] - (*f.host)[2]};
            if (held_frames_ == kSettleFrames) {
                offset_ = d;
                host0_ = *f.host;
                have_offset_ = true;
            } else if (have_offset_) {
                const float g = std::sqrt((d[0] - offset_[0]) * (d[0] - offset_[0]) +
                                          (d[1] - offset_[1]) * (d[1] - offset_[1]) +
                                          (d[2] - offset_[2]) * (d[2] - offset_[2]));
                gap_max_ = std::max(gap_max_, g);
                ++judged_;
            }
            if (have_offset_) moved_ = std::max(moved_, Dist(*f.host, host0_));
        }
        if (held_frames_ % 300 == 0) {
            Say(say, "seat probe: " + std::to_string(held_frames_) + " held frames, gap max " + Fixed(gap_max_) +
                         " m, host moved " + Fixed(moved_) + " m, lost " + std::to_string(lost_frames_));
        }
        if (held_frames_ >= kWatchFrames) {
            stage_ = Stage::off;
            return Do::get_off;
        }
        return Do::nothing;
    }

    std::string Verdict() {
        const bool gap_ok = judged_ > 0 && gap_max_ <= kGapPassM;
        passed_ = gap_ok && lost_frames_ == 0 && any_restraint_ && verb_changes_ == 0 && moved_ >= kMovedPassM;
        std::string v = std::to_string(held_frames_) + " frames, gap max " + Fixed(gap_max_) + " m (" +
                        (gap_ok ? "<= " : "> ") + Fixed(kGapPassM) + "), lost " + std::to_string(lost_frames_) +
                        ", verb " + std::to_string(last_verb_) + (any_restraint_ ? " restraint" : " NOT restraint") +
                        ", verb changes " + std::to_string(verb_changes_) + ", host moved " + Fixed(moved_) + " m" + (moved_ >= kMovedPassM ? "" : " (< 0.5: not judged, re-run)");
        return std::string(passed_ ? "PASS " : "FAIL ") + v;
    }

    void Finish(std::string* say, const std::string& text) {
        stage_ = Stage::done;
        Say(say, "seat probe: RESULT seat " + std::to_string(seat_) + ": " + text);
    }
    static void Say(std::string* say, const std::string& text) {
        if (say == nullptr) return;
        *say = say->empty() ? text : *say + " | " + text;  // (two lines in one frame: both kept)
    }
    static float Dist(const Vec3& a, const Vec3& b) {
        return std::sqrt((a[0] - b[0]) * (a[0] - b[0]) + (a[1] - b[1]) * (a[1] - b[1]) + (a[2] - b[2]) * (a[2] - b[2]));
    }
    static std::string Fixed(float v) {
        char b[32];
        std::snprintf(b, sizeof b, "%.3f", static_cast<double>(v));
        return b;
    }
    static std::string Place(const Vec3& p) {
        char b[96];
        std::snprintf(b, sizeof b, "%.2f %.2f %.2f", static_cast<double>(p[0]), static_cast<double>(p[1]),
                      static_cast<double>(p[2]));
        return b;
    }

    std::int32_t seat_ = 0;
    Stage stage_ = Stage::wait;
    int tries_ = 0, mount_frames_ = 0, mount_waited_ = 0, idle_frames_ = 0;
    std::string fail_;
    int held_frames_ = 0, lost_frames_ = 0, off_frames_ = 0, judged_ = 0, verb_changes_ = 0;
    std::int32_t last_verb_ = -1;
    bool any_restraint_ = false, have_offset_ = false, passed_ = false;
    Vec3 offset_{}, host0_{};
    float gap_max_ = 0.0f, moved_ = 0.0f;
};

}  // namespace CoopCarrySeatProbe
