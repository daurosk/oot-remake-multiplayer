// The camera while a form is on (row 458, reports/design-forms-camera-458.md phase 1): a big form (Moblin, Iron
// Knuckle, Big Octo) covers most of the screen, so the game's own camera is stretched back and aimed a little higher.
//
// The ONE mechanism: the game's gameplay view hook (hos_coop_view, patch 0019) hands us the game's own eye E and target
// T after its camera placed itself (follow, right stick, lock-on, walls). We hand back T' = T + (0, h, 0) and
// E' = T' + (E - T) * k: the direction, turning, lock-on framing and wall avoidance stay the game's; we scale only what
// it computed. k (distance factor) and h (look height) come from the kind's size (coop_enemy_forms_kinds.h
// `camera_radius_m`, the game's own museum framing radius) and glide over kGlideMs on swap in / out. At rest (k 1,
// h 0) Apply leaves the game's view untouched (bit for bit): Link and solo play without a form are the game's camera.
//
// Pure: no game memory. Y is up (coop_puppet.cpp parked[1] += kNativeParkLift; coop_fairy.cpp local[1] bob).
#pragma once

#include <array>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>

namespace CoopFormCamera {

// Tuning values (not addresses), the one place: design-forms-camera-458 section 2.
inline constexpr float kLinkSizedM = 2.0f;     // the radius of the kinds that are Link's size (Wolfos, ReDead, ...)
inline constexpr float kMaxFactor = 2.6f;      // Big Octo (5.5 m) capped from 2.75
inline constexpr float kHeightPerM = 0.35f;    // look height per metre of radius above kLinkSizedM
inline constexpr float kMaxHeightM = 1.2f;
inline constexpr std::uint64_t kGlideMs = 400; // swap in / out, smoothstep
// The wall rule: the game pulls its own eye in near a wall; our extra distance is scaled by how far out the game's own
// eye is: none at kWallNearM or closer, all of it from kWallNearM + kWallSpanM (N3: set from the logged distance).
inline constexpr double kWallNearM = 1.5;
inline constexpr double kWallSpanM = 2.0;
inline constexpr double kMinDistanceM = 0.1;   // an eye this close to the target: leave the game's view

// Phase 2 (design-forms-camera-458, N2: lock-on framing when stretched). GUESS until the owner's ZL check: the stretch
// stays while a lock is on (the game's own lock-on framing, scaled back and up like any view: both stay in view). The
// design's fallback, LICHII_COOP_FORM_CAMERA_LOCK_EASE=1 (read once): the factors glide back to 1 while a lock is on.
// The radius the Glide is stepped with: none (rest) while locked with the fallback on, else the form's.
std::optional<float> RadiusFor(std::optional<float> radius, bool locked, bool ease_on_lock);
bool LockEases();

struct Factors {
    float k = 1.0f;  // distance factor (>= 1: never closer than the game chose)
    float h = 0.0f;  // look height in metres (>= 0)
    bool AtRest() const { return k <= 1.001f && h <= 0.001f; }
};

// The kind's factors from its size: k = clamp(radius / kLinkSizedM, 1, kMaxFactor),
// h = clamp((radius - kLinkSizedM) * kHeightPerM, 0, kMaxHeightM). A radius of 0 (not set) or under kLinkSizedM: rest.
Factors FromRadius(float radius_m);

// How much of the factors the game's own eye distance lets through (0..1, the wall rule).
double Near(double game_distance_m);

// What Apply used, for the log line.
struct Used {
    double game_distance_m = 0;  // |E - T| as the game placed it
    double k = 1;                // the factors after the wall rule
    double h = 0;
};

// The stretch. false = the game's view is left as it is (at rest, the wall rule took it all, non-finite input, or the
// eye on the target); `used` is filled whenever the input is finite.
bool Apply(double eye[3], double target[3], Factors f, Used* used = nullptr);

// The glide between "none" (rest) and the current form's factors. One per game, stepped from hos_coop_view. That
// export's "one game thread, one call at a time" is the patch's word, not proven (reports/design-thread-audit.md U2):
// every method takes a leaf lock (nothing under it calls the game or logs, so a waiting lock adds no wait edge).
class Glide {
public:
    // One frame's whole answer under ONE lock (the view hook's call): Step's factors, TakeSettled, and the target and
    // radius the settled log line names, all from the same state.
    struct Frame {
        Factors factors;
        bool settled = false;
        Factors target;
        std::optional<float> radius;
    };
    Frame StepAll(std::optional<float> radius, bool event, std::uint64_t now_ms);

    // `radius`: the form's camera radius (none: no form). A new target (form on / off, kind changed) glides over
    // kGlideMs from the factors it has NOW (form -> form: no return to Link's in between). `event`: an event or
    // cutscene runs: rest at once, no glide (amendment A1: a cutscene camera is never stretched, also not by a glide
    // out). Returns the factors for this frame.
    Factors Step(std::optional<float> radius, bool event, std::uint64_t now_ms);
    Factors Now(std::uint64_t now_ms) const;
    Factors Target() const;
    std::optional<float> Radius() const;
    // Once per form: true the first time a glide to a non-rest target has ended (for the log line).
    bool TakeSettled(std::uint64_t now_ms);

private:
    Factors StepLocked(std::optional<float> radius, bool event, std::uint64_t now_ms);
    Factors NowLocked(std::uint64_t now_ms) const;
    bool TakeSettledLocked(std::uint64_t now_ms);

    mutable std::mutex mu_;  // leaf lock over the members below
    std::optional<float> want_;
    Factors from_;
    Factors to_;
    std::uint64_t start_ms_ = 0;
    bool note_ = false;  // a non-rest target not yet logged
};

Glide& TheGlide();

// design-form-move P1 (6): the view onto the body. Link is carried on the form, one setter call a frame; the game's
// camera follows Link. In the view hook, BEFORE the stretch above, while a form is live and no event runs:
// d = body place - Link place (both read there, the same moment), E += d, T += d, so the view is the one of a Link
// standing exactly on the body (design (c)). d over kMaxShiftM or not finite, an event, or a null pointer: no shift.
// `moved` gets |d| when shifted. Pure.
// fix-form-lockon-camera-0144: 3.0 -> 4.5. While ZL is held Link stands up to kLockCapM (2.5 m) flat out on the line to
// the target, height included (CoopFormAnchor::LockPlace), and is carried from the body's place of the forms caller's
// read, a frame before the view: a big form running away from its target or over a slope passed 3 m, and on those
// frames the view jumped ~3 m onto hidden Link and back (only while locked: Link is 0.35 m out otherwise).
inline constexpr double kMaxShiftM = 4.5;
bool ShiftOnto(double eye[3], double target[3], const std::array<float, 3>& body, const std::array<float, 3>& link,
               bool event, double* moved = nullptr);

// fix-form-swap-camera-again-0144 (owner rc-0144-7: "When I move as the form it doesn't follow smoothly"): with no ZL
// hold, hidden Link stands kLeadM (0.35 m) ahead of the body along its CURRENT facing (or the aim), put from the body's
// place a frame old. d = body - Link then carried that lead's swing on every turn and one frame's step on every start or
// stop (owner log, navi chop frames: Link's offset turned by up to 0.14 m a frame on turns and went 0.18 -> 0.35 m at a
// stop), and the shift put it into the view raw, past the game camera's own smoothing of Link's path. The forms caller
// publishes the lead it put him at (CoopEnemyFormsGame::ViewLead: Link's place - the body place he was put from), and
// the view is shifted from Link's place less that lead: d = the body's own step since the put, so the view follows the
// body as the game's camera follows Link. None (a ZL hold: the lock-on view looks from Link where he stands), not
// finite, or longer than kMaxLeadM (a stale value): Link's own place. Pure.
inline constexpr float kMaxLeadM = 0.6f;
std::array<float, 3> FollowRef(const std::array<float, 3>& link, const std::optional<std::array<float, 3>>& lead);

// fix-form-lockon-camera-0144 (owner rc-0144-3: "When I lock on as a form and move, the camera glitches a lot like it
// keeps resetting"): the shift above is enough for the game's follow camera, whose direction does not depend on where
// Link stands. The game's LOCK-ON camera turns with Link's bearing to the target (it looks from behind him at it), and
// hidden Link is not on the body: he stands r out toward the target (LockPlace) from the body's place as the forms
// caller read it a frame earlier, so while the form moves his bearing to the target wobbles against the body's, and the
// view turned with every wobble. With a live lock, BEFORE ShiftOnto, E and T are turned about Link's flat place by
// bearing(body -> lock) - bearing(Link -> lock) (yaw atan2(x, z), about the vertical axis): after the shift the view is
// the game's lock-on view of a Link standing on the body. Not turned (false): an event, a null pointer, a value not
// finite, the body or Link within kTurnMinM flat of the lock target (its bearing unread), or the target over kTurnMaxM
// flat from the body (not a lock this frame: a stale actor read). `turned_deg` gets the turn's size (0..180). Pure.
inline constexpr double kTurnMinM = 0.5;
inline constexpr double kTurnMaxM = 40.0;
bool TurnOnto(double eye[3], double target[3], const std::array<float, 3>& body, const std::array<float, 3>& link,
              const std::array<float, 3>& lock, bool event, double* turned_deg = nullptr);

// design-form-move P1 (3), fact 10: the camera's yaw = the flat direction of T - E (world yaw atan2(x, z), as the
// Driver's places). None: not finite, or the eye straight above / below the target.
std::optional<float> ViewYaw(const double eye[3], const double target[3]);
// The last view's yaw, published by the view hook (game thread) for the forms caller (calc thread): an atomic.
void PublishViewYaw(std::optional<float> yaw);
std::optional<float> LatestViewYaw();

// The "form view: shift mean M max X m over F frames" line, one per form (design-form-move P1 (7)): Step once a view
// with the form actor now (0: none) and the shift used (none: not shifted). A line when the form it counted ends or
// changes. Game thread only.
// fix-form-lockon-camera-0144: `turned` = TurnOnto's turn this view (none: no lock turn); the line then ends with
// "; lock turn mean A max B deg over N frames" when any frame of the form was turned.
class ShiftLog {
public:
    std::optional<std::string> Step(std::uint64_t form, std::optional<double> moved,
                                    std::optional<double> turned = std::nullopt);

private:
    std::uint64_t form_ = 0;
    std::uint64_t frames_ = 0;
    double sum_ = 0;
    double max_ = 0;
    std::uint64_t turn_frames_ = 0;
    double turn_sum_ = 0;
    double turn_max_ = 0;
};
ShiftLog& TheShiftLog();

}  // namespace CoopFormCamera
