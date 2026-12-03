// SPDX-License-Identifier: GPL-3.0-or-later
//
// design-342-forms PHASE F0, the probe (coord reports/design-342-forms.md section 6, appendix A items 1-9). PROBE KIT
// ONLY: off unless LICHII_COOP_FORM_PROBE is set (and the pack was built with COOP_FORMS_PROBE=1: the Stalchild form's
// three seats, tools/puppet_pack/enemy_forms.py probe_seat, and CoopFormCopy_Stalchild_Pvp). The rules only, no game
// code (tests/lichii/form_ride_probe_test.cpp); the glue is coop_enemy_forms_game.cpp (Caller::ProbeCall).
//
// LICHII_COOP_FORM_PROBE (one mode per game session; the run script runs one session per mode):
//   "0" | "1" | "2"      seat 0 (Morpha group type), 1 (horse), 2 (Like Like): become the Stalchild form, our Link
//                        rides it with the game's own ride call, walk 30 s (the boot script's stick drives the form),
//                        ask Walk then BasicAttack with the target set 90 degrees to the side (items 2, 3), a lock-on
//                        window (item 9), then the get-off (mode 3). Items 1, 4 and 9 are read from the per-10-frame
//                        lines while held.
//   "<seat>:delete"      as above but the form is deleted while ridden (no get-off first): item 5b.
//   "<seat>:void"        as above but held until the form is gone (the boot script walks it off a void): item 5a.
//   "<seat>:stay"        as above, the walk and asks left out: held kStayFrames then the get-off (item 7, counter room).
//   "buttons"            no form: our Link's pad word and main verb each time the word changes (item 6).
//   "pvp"                no form: CoopFormCopy_Stalchild_Pvp made 1.5 m ahead of our Link, asked BasicAttack 3 times,
//                        then a watch of Link's swings (item 8).
//
// The ride, as carry-seat-p0 read it (origin/carry-seat-p0 lichii/hook/coop_carry_seat_probe.h, its result
// offline/carry-seat-p0/result.txt): rider = [[link+0x270]+0x3a8]; main+0x2e9d5c0(rider, link cell*, mode, seat,
// [main+0x4c7e618]); the ride is ASYNCHRONOUS: one call, then wait while the rider state ([rider+0x38]) != 0; never
// unbind the link cell while the rider is not idle (an unbind at state 1 crashed carry seat 0). Each step is said
// BEFORE its call (a crash leaves no later line).
#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>
#include <string_view>

namespace CoopFormRideProbe {

using Vec3 = std::array<float, 3>;

namespace addr {
inline constexpr std::uint64_t kRide = 0x2e9d5c0;         // (Rider*, link*, int mode, int seat, x4 = [kRideArgGot])
inline constexpr std::uint64_t kRideArgGot = 0x4c7e618;   // every caller loads x4 from this cell
inline constexpr std::uint64_t kComponentRider = 0x3a8;   // [actor+0x270]+0x3a8 (main+0x11dc750)
inline constexpr std::uint64_t kComponentRidable = 0x3a0; // [actor+0x270]+0x3a0 (checked by kRide)
inline constexpr std::uint64_t kRiderRecord = 0x188;      // the ridden actor's record (+0x40 the actor)
inline constexpr std::uint64_t kRiderGeneration = 0x190;  // u32, -1: riding nothing
inline constexpr std::uint64_t kRiderState = 0x38;        // u32, 0 idle, 1 pending (carry-seat-p0)
inline constexpr std::uint64_t kRecordActor = 0x40;
inline constexpr std::int32_t kModeRide = 1;
inline constexpr std::int32_t kModeOff = 3;
// The link cell the ride call takes: 0x18 bytes (vtable, record, u32 generation + u8), in the Caller's own block.
inline constexpr std::uint64_t kLinkCellSize = 0x18;
// The 34-word taken record of a Life component (appendix A item 8) and the copy's 38-word incoming hit record
// (Life +0x240 .. +0x2d8, read as coop_objects.cpp ReadHitRecord: docs/protocol.md:848).
inline constexpr std::uint64_t kLifeTaken = 0x1b20;
inline constexpr std::size_t kLifeTakenWords = 34;
inline constexpr std::uint64_t kLifeHitRecord = 0x240;
inline constexpr std::size_t kLifeHitRecordWords = 38;
}  // namespace addr

// Verbs (the game's ActionVerb enum, coop_enemy_forms_game.h notes): Walk 1, BasicAttack 112.
inline constexpr std::int32_t kVerbWalk = 1;
inline constexpr std::int32_t kVerbBasicAttack = 112;

inline constexpr int kLinkSettleFrames = 300;   // Link known this long (the load and the boot script's warp settle)
inline constexpr int kFormReadyFrames = 120;    // the form live this long before the bind (carry: never a fresh actor)
inline constexpr int kStartTimeoutFrames = 600; // the form never went live after the start ask
inline constexpr int kMountFrames = 120;        // one ride call, then wait while pending
inline constexpr int kWalkFrames = 1800;        // 30 s held, the boot script walks the form
inline constexpr int kAskGapFrames = 90;        // after each ask (Walk, BasicAttack): the facing is logged meanwhile
inline constexpr int kLockFrames = 600;         // item 9: the boot script holds Target on a sign, then an enemy
inline constexpr int kStayFrames = 600;         // item 7: 10 s in the counter room
inline constexpr int kVoidMaxFrames = 3600;     // item 5a: wait this long for the form to go
inline constexpr int kAfterFrames = 120;        // items 5a/5b: Link's verb, place and hearts this long after
inline constexpr int kOffFrames = 120;          // after the get-off ask
inline constexpr int kIdleWaitFrames = 240;     // before an unbind: the rider back at state 0
inline constexpr int kLogEvery = 10;            // the held line's period (frames)
inline constexpr int kSettleFrames = 30;        // the first held frames (the mount) are not judged for the gap
inline constexpr float kSideM = 3.0f;           // item 3: the attack's set point, this far to the form's side
inline constexpr float kPvpAheadM = 1.5f;       // item 8: the copy's place ahead of Link
inline constexpr int kPvpAsks = 3;              // item 8: BasicAttack asks (Link idle, shield up, walking away)
inline constexpr int kPvpAskGapFrames = 240;    // between them (the boot script changes Link's stance meanwhile)
inline constexpr int kPvpSwingFrames = 900;     // item 8: Link's swings (and a bomb) at the copy

enum class Mode { seat, buttons, pvp };
enum class End { off, del, void_out, stay };

struct Config {
    Mode mode = Mode::seat;
    std::int32_t seat = 0;
    End end = End::off;
};

// LICHII_COOP_FORM_PROBE as above; unset or anything else: off.
inline std::optional<Config> ConfigFromEnv(const char* v) {
    if (v == nullptr) return std::nullopt;
    const std::string_view s(v);
    if (s == "buttons") return Config{Mode::buttons, 0, End::off};
    if (s == "pvp") return Config{Mode::pvp, 0, End::off};
    if (s.empty() || s[0] < '0' || s[0] > '2') return std::nullopt;
    Config c;
    c.seat = s[0] - '0';
    if (s.size() == 1) return c;
    if (s[1] != ':') return std::nullopt;
    const std::string_view e = s.substr(2);
    if (e == "off") c.end = End::off;
    else if (e == "delete") c.end = End::del;
    else if (e == "void") c.end = End::void_out;
    else if (e == "stay") c.end = End::stay;
    else return std::nullopt;
    return c;
}

inline const char* EndName(End e) {
    switch (e) {
    case End::off: return "get-off";
    case End::del: return "delete while ridden";
    case End::void_out: return "walk off a void";
    case End::stay: return "counter-room stay";
    }
    return "?";
}

enum class Do {
    nothing,
    start_form,    // the forms' own start (the Session's toggle), kind row 0 = the Stalchild
    bind,          // write the link cell, third_hold::kBind(cell, form, 0)
    ride,          // kRide(rider, cell, kModeRide, seat, x4)
    ask_walk,      // the form's request action verb, Walk, node 0
    ask_attack,    // the form's request action verb, BasicAttack, node 0, place kSideM to its side
    get_off,       // kRide(rider, cell, kModeOff, seat, x4)
    delete_form,   // the forms' own end (the Session's toggle): the director deletes the form, no get-off first
    unbind,        // base vtable, third_hold::kUnbind(cell): only with the rider idle
    spawn_copy,    // pvp: CoopFormCopy_Stalchild_Pvp kPvpAheadM ahead of Link
    copy_attack,   // pvp: the copy's request action verb, BasicAttack, node 0
};

struct Frame {
    bool link = false;             // our Link found
    bool form_live = false;        // the form (seat modes) / the copy (pvp) is live
    bool riding_form = false;      // [rider+0x190] != -1 and the record's actor is the form
    bool riding_any = false;       // [rider+0x190] != -1
    std::int32_t rider_state = -1; // [rider+0x38] (-1 not read)
    std::optional<Vec3> ours;      // Link's place
    std::optional<Vec3> form;      // the form's (or copy's) place
    std::int32_t verb = -1;        // Link's main action verb (-1 not read)
};

class Probe {
public:
    enum class Stage { settle, starting, ready, bind, mount, walk, ask_walk, ask_attack, lock, stay, until_gone, off,
                       after, idle, pvp_spawn, pvp_ask, pvp_swing, watch, done };

    explicit Probe(Config c) : cfg_(c) {
        stage_ = c.mode == Mode::buttons ? Stage::watch : Stage::settle;
    }
    const Config& Cfg() const { return cfg_; }
    Stage Now() const { return stage_; }
    // The form is (being) ridden: the forms' per-frame put of Link on the form stays off (design: no put of Link).
    bool Holding() const {
        return cfg_.mode == Mode::seat && stage_ >= Stage::bind && stage_ <= Stage::idle && stage_ != Stage::after;
    }
    // A held line is due this frame (the glue logs Link's verb, the gap, the camera, the rider state, the lock-on
    // target, Navi's place).
    bool LogDue() const {
        return (stage_ >= Stage::walk && stage_ <= Stage::after) || stage_ == Stage::pvp_ask || stage_ == Stage::pvp_swing
                   ? stage_frames_ % kLogEvery == 0
                   : false;
    }
    float GapMax() const { return gap_max_; }
    int CopyAsks() const { return asks_; }

    Do Step(const Frame& f, std::string* say) {
        ++stage_frames_;
        if (f.riding_any && stage_ >= Stage::walk && stage_ <= Stage::off) Track(f);
        switch (stage_) {
        case Stage::settle:
            if (!f.link) { stage_frames_ = 0; return Do::nothing; }
            if (stage_frames_ < kLinkSettleFrames) return Do::nothing;
            if (cfg_.mode == Mode::pvp) {
                Go(Stage::pvp_spawn, say, "pvp: making CoopFormCopy_Stalchild_Pvp 1.5 m ahead of our Link");
                return Do::spawn_copy;
            }
            Go(Stage::starting, say, "starting the Stalchild form (seat " + std::to_string(cfg_.seat) + ", end: " +
                                         EndName(cfg_.end) + ")");
            return Do::start_form;
        case Stage::starting:
            if (f.form_live) { Go(Stage::ready, say, "the form is live: waiting " + std::to_string(kFormReadyFrames) + " frames"); return Do::nothing; }
            if (stage_frames_ >= kStartTimeoutFrames) Finish(say, "NO-GO item 1: the form never went live");
            return Do::nothing;
        case Stage::ready:
            if (!f.form_live) { Finish(say, "NO-GO item 1: the form went before the bind"); return Do::nothing; }
            if (stage_frames_ < kFormReadyFrames) return Do::nothing;
            Go(Stage::bind, say, "binding the link cell to the form, then ONE ride call (seat " + std::to_string(cfg_.seat) + ")");
            return Do::bind;
        case Stage::bind:
            Go(Stage::mount, say, "ride call mode 1 seat " + std::to_string(cfg_.seat) + " (rider state " +
                                      std::to_string(f.rider_state) + ")");
            return Do::ride;
        case Stage::mount:
            if (f.riding_form) {
                Go(Stage::walk, say, "RIDING: the rider holds the form after " + std::to_string(stage_frames_) +
                                         " frame(s) (seat " + std::to_string(cfg_.seat) + ")");
                if (cfg_.end == End::stay) stage_ = Stage::stay;
                return Do::nothing;
            }
            if (f.riding_any) return ToIdle(f, say, "NO-GO item 1: the rider rides another actor");
            if (stage_frames_ == 1 || stage_frames_ % 30 == 0) {
                Say(say, "waiting for the ride, frame " + std::to_string(stage_frames_) + ", rider state " +
                             std::to_string(f.rider_state));
            }
            if (f.rider_state != 0 && stage_frames_ < kMountFrames) return Do::nothing;
            return ToIdle(f, say, f.rider_state != 0 ? "NO-GO item 1: the ride stayed pending (rider state " +
                                                           std::to_string(f.rider_state) + ") " +
                                                           std::to_string(kMountFrames) + " frames"
                                                     : "NO-GO item 1: the rider went back to idle without riding");
        case Stage::walk:
            if (Lost(f, say)) return Do::nothing;
            if (stage_frames_ < kWalkFrames) return Do::nothing;
            Go(Stage::ask_walk, say, "item 2: asking Walk, node 0");
            return Do::ask_walk;
        case Stage::ask_walk:
            if (Lost(f, say)) return Do::nothing;
            if (stage_frames_ < kAskGapFrames) return Do::nothing;
            Go(Stage::ask_attack, say, "items 2+3: asking BasicAttack, node 0, the set point 90 degrees to the side");
            return Do::ask_attack;
        case Stage::ask_attack:
            if (Lost(f, say)) return Do::nothing;
            if (stage_frames_ < kAskGapFrames) return Do::nothing;
            Go(Stage::lock, say, "item 9: lock-on window " + std::to_string(kLockFrames) + " frames (Target on a sign, then an enemy)");
            return Do::nothing;
        case Stage::lock:
            if (Lost(f, say)) return Do::nothing;
            if (stage_frames_ < kLockFrames) return Do::nothing;
            return Ending(f, say);
        case Stage::stay:
            if (Lost(f, say)) return Do::nothing;
            if (stage_frames_ < kStayFrames) return Do::nothing;
            return Ending(f, say);
        case Stage::until_gone:
            if (!f.form_live || !f.riding_any) {
                Go(Stage::after, say, std::string("item 5a: the form gone=") + (f.form_live ? "0" : "1") + " riding=" +
                                          (f.riding_any ? "1" : "0") + " after " + std::to_string(stage_frames_) +
                                          " frames; Link watched " + std::to_string(kAfterFrames) + " frames");
                return Do::nothing;
            }
            if (stage_frames_ >= kVoidMaxFrames) return ToIdle(f, say, "item 5a NOT RUN: the form never left in " + std::to_string(kVoidMaxFrames) + " frames");
            return Do::nothing;
        case Stage::off:
            if (!f.riding_any) {
                Go(Stage::idle, say, "got off after " + std::to_string(stage_frames_) + " frames at " + Place(f.ours) +
                                         " (form at " + Place(f.form) + ")");
                return Do::nothing;
            }
            if (stage_frames_ >= kOffFrames) {
                Finish(say, Verdict() + "; NO-GO get-off: still riding " + std::to_string(kOffFrames) +
                                " frames after the mode-3 call (link left bound)");
            }
            return Do::nothing;
        case Stage::after:
            if (stage_frames_ < kAfterFrames) return Do::nothing;
            Go(Stage::idle, say, "after-watch done");
            return Do::nothing;
        case Stage::idle:
            if (f.rider_state == 0 && !f.riding_any) {
                Finish(say, Verdict() + "; rider idle after " + std::to_string(stage_frames_) + " frames: link unbound");
                return Do::unbind;
            }
            if (stage_frames_ >= kIdleWaitFrames) {
                Finish(say, Verdict() + "; rider NOT idle after " + std::to_string(kIdleWaitFrames) + " frames (state " +
                                std::to_string(f.rider_state) + "): link left bound");
            }
            return Do::nothing;
        case Stage::pvp_spawn:
            if (f.form_live && stage_frames_ >= kFormReadyFrames) {
                Go(Stage::pvp_ask, say, "pvp: copy live; BasicAttack ask 1 of 3 (Link idle)");
                ++asks_;
                return Do::copy_attack;
            }
            if (stage_frames_ >= kStartTimeoutFrames) Finish(say, "NO-GO item 8: the _Pvp copy never went live");
            return Do::nothing;
        case Stage::pvp_ask:
            if (!f.form_live) { Finish(say, "item 8: the copy went during the asks"); return Do::nothing; }
            if (stage_frames_ < kPvpAskGapFrames) return Do::nothing;
            if (asks_ < kPvpAsks) {
                ++asks_;
                Go(Stage::pvp_ask, say, "pvp: BasicAttack ask " + std::to_string(asks_) + " of 3 (" +
                                            (asks_ == 2 ? "shield up" : "walking away") + ")");
                return Do::copy_attack;
            }
            Go(Stage::pvp_swing, say, "pvp: Link's swings at the copy, " + std::to_string(kPvpSwingFrames) + " frames");
            return Do::nothing;
        case Stage::pvp_swing:
            if (stage_frames_ >= kPvpSwingFrames) Finish(say, "item 8: swing watch done (read the per-step lines)");
            return Do::nothing;
        case Stage::watch:
        case Stage::done:
            return Do::nothing;
        }
        return Do::nothing;
    }

private:
    Do Ending(const Frame& f, std::string* say) {
        switch (cfg_.end) {
        case End::off:
        case End::stay:
            Go(Stage::off, say, "get-off call mode 3 (" + Verdict() + ")");
            return Do::get_off;
        case End::del:
            Go(Stage::after, say, "item 5b: deleting the form while ridden (no get-off); Link watched " +
                                      std::to_string(kAfterFrames) + " frames");
            return Do::delete_form;
        case End::void_out:
            Go(Stage::until_gone, say, "item 5a: walk the form off the void now");
            return Do::nothing;
        }
        (void)f;
        return Do::nothing;
    }
    // The rider let go of the form by itself while held: said once, then the after-watch.
    bool Lost(const Frame& f, std::string* say) {
        if (f.riding_form) return false;
        Go(Stage::after, say, std::string("the rider LET GO by itself (riding any=") + (f.riding_any ? "1" : "0") +
                                  ", form live=" + (f.form_live ? "1" : "0") + ", rider state " +
                                  std::to_string(f.rider_state) + ")");
        return true;
    }
    Do ToIdle(const Frame& f, std::string* say, const std::string& why) {
        Go(Stage::idle, say, why);
        if (f.rider_state != 0 || f.riding_any) {
            Say(say, "rider at state " + std::to_string(f.rider_state) + ": get-off asked before any unbind");
            return Do::get_off;
        }
        return Do::nothing;
    }
    void Track(const Frame& f) {
        ++held_;
        if (!f.ours || !f.form) return;
        const Vec3 d{(*f.ours)[0] - (*f.form)[0], (*f.ours)[1] - (*f.form)[1], (*f.ours)[2] - (*f.form)[2]};
        if (held_ == kSettleFrames) {
            offset_ = d;
            have_offset_ = true;
        } else if (have_offset_) {
            const float g = std::sqrt((d[0] - offset_[0]) * (d[0] - offset_[0]) + (d[1] - offset_[1]) * (d[1] - offset_[1]) +
                                      (d[2] - offset_[2]) * (d[2] - offset_[2]));
            if (g > gap_max_) gap_max_ = g;
        }
        if (f.verb >= 0 && f.verb != last_verb_) {
            last_verb_ = f.verb;
            if (held_ > kSettleFrames) ++verb_changes_;
        }
    }
    std::string Verdict() const {
        return std::to_string(held_) + " held frames, gap max " + Fixed(gap_max_) + " m, Link verb " +
               std::to_string(last_verb_) + ", verb changes " + std::to_string(verb_changes_);
    }
    void Go(Stage s, std::string* say, const std::string& text) {
        stage_ = s;
        stage_frames_ = 0;
        Say(say, text);
    }
    void Finish(std::string* say, const std::string& text) {
        stage_ = Stage::done;
        Say(say, "RESULT " + ModeName() + ": " + text);
    }
    std::string ModeName() const {
        if (cfg_.mode == Mode::pvp) return "pvp";
        if (cfg_.mode == Mode::buttons) return "buttons";
        return "seat " + std::to_string(cfg_.seat) + " (" + EndName(cfg_.end) + ")";
    }
    static void Say(std::string* say, const std::string& text) {
        if (say == nullptr) return;
        *say = say->empty() ? text : *say + " | " + text;
    }
    static std::string Fixed(float v) {
        char b[32];
        std::snprintf(b, sizeof b, "%.3f", static_cast<double>(v));
        return b;
    }

public:
    static std::string Place(const std::optional<Vec3>& p) {
        if (!p) return "not read";
        char b[96];
        std::snprintf(b, sizeof b, "%.2f %.2f %.2f", static_cast<double>((*p)[0]), static_cast<double>((*p)[1]),
                      static_cast<double>((*p)[2]));
        return b;
    }
    // Item 3: the set point kSideM to the right of a facing (x, z on the ground; y kept).
    static Vec3 SidePoint(const Vec3& at, float face_x, float face_z) {
        const float n = std::sqrt(face_x * face_x + face_z * face_z);
        if (n < 1e-4f) return {at[0] + kSideM, at[1], at[2]};
        return {at[0] - face_z / n * kSideM, at[1], at[2] + face_x / n * kSideM};
    }

private:
    Config cfg_;
    Stage stage_ = Stage::settle;
    int stage_frames_ = 0;
    int held_ = 0, verb_changes_ = 0, asks_ = 0;
    std::int32_t last_verb_ = -1;
    bool have_offset_ = false;
    Vec3 offset_{};
    float gap_max_ = 0.0f;
};

}  // namespace CoopFormRideProbe
