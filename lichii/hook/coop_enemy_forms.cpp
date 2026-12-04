// SPDX-License-Identifier: GPL-3.0-or-later
//
// Enemy forms, the pure part (coop_enemy_forms.h).

#include "coop_enemy_forms.h"

#include <algorithm>
#include <cmath>

namespace CoopEnemyForms {

std::optional<std::string_view> FormActorFor(std::string_view enemy, const std::set<std::string>& pack_forms) {
    for (const Form& f : kForms) {
        if (f.enemy == enemy && pack_forms.contains(std::string(f.actor))) {
            return f.actor;
        }
    }
    return std::nullopt;
}

std::set<std::string> PackFormsIn(std::string_view manifest) {
    // tools/puppet_pack/build.py: "forms": [{"actor": "CoopForm_<Enemy>", "from": ..., ...}], only in a pack made
    // with --enemy-forms. A name counts only after the "forms" key (the same name nowhere else in the manifest).
    std::set<std::string> out;
    const std::size_t key = manifest.find("\"forms\"");
    if (key == std::string_view::npos) {
        return out;
    }
    const std::string_view rest = manifest.substr(key);
    for (const Form& f : kForms) {
        const std::string quoted = "\"" + std::string(f.actor) + "\"";
        if (rest.find(quoted) != std::string_view::npos) {
            out.insert(std::string(f.actor));
        }
    }
    return out;
}

bool HoldToggle::Step(bool held, std::uint64_t now_ms) {
    if (!held) {
        since_ms_.reset();
        fired_ = false;
        return false;
    }
    if (!since_ms_) {
        since_ms_ = now_ms;
    }
    if (!fired_ && now_ms - *since_ms_ >= kHoldMs) {
        fired_ = true;
        return true;
    }
    return false;
}

bool StickArmed(const ArmWorld& w) {
    if (w.form_on) {
        return true;
    }
    if (!w.switch_on || !w.form_in_pack || !w.killed || !w.in_play || w.event || w.menu) {
        return false;
    }
    if (w.link_known) {
        return (w.child || w.adult_ok) && w.link_life && *w.link_life > 0;
    }
    return (w.adult_ok || !w.reading_adult.value_or(false)) && w.reading_life.value_or(1) > 0;
}

StickButton::Out StickButton::Step(bool held, std::uint64_t now_ms, bool armed, bool stick_r) {
    Out out;
    if (!held) {
        hold_.Reset();
        fired_ = ours_ = game_ = false;
        return out;
    }
    if (!armed) {
        // A hold under way is dropped, so arming again starts afresh; an armed one stays kept until let go.
        hold_.Reset();
        fired_ = true;  // (still held when armed again: never a toggle)
        if (!ours_) {
            game_ = true;
        }
        out.to_game = !ours_;
        return out;
    }
    if (!game_ && !fired_ && stick_r) {
        // R3: both sticks in is OOTRR's Spawn enemies chord; the hold is the game's (as the strip's, ui::Strip).
        hold_.Reset();
        fired_ = true;
        ours_ = false;
        game_ = true;
    }
    if (game_) {
        out.to_game = true;  // (a hold that began unarmed, or R3, stays the game's until let go)
        return out;
    }
    ours_ = true;
    if (!fired_) {
        out.toggle = hold_.Step(true, now_ms);
        fired_ = out.toggle;
    }
    return out;
}

static_assert(kKinds[0].attack == Ask{.verb = verb::kBasicAttack} && kKinds[0].sink == verb::kDisappear &&
              kKinds[0].rise == verb::kAppear && kKinds[0].walk == verb::kWalk && kKinds[0].run == verb::kRun);

Dir DirFor(float x, float y) {
    if (!std::isfinite(x) || !std::isfinite(y) || std::hypot(x, y) < kDirMin) {
        return Dir::none;
    }
    if (std::fabs(y) >= std::fabs(x)) {
        return y > 0 ? Dir::forward : Dir::back;
    }
    return x > 0 ? Dir::right : Dir::left;
}

std::string_view DirName(Dir d) {
    switch (d) {
    case Dir::none:
        return "none";
    case Dir::back:
        return "back";
    case Dir::left:
        return "left";
    case Dir::right:
        return "right";
    case Dir::forward:
        return "forward";
    }
    return "?";
}

std::string_view Driver::ButtonName(Button b) {
    switch (b) {
    case Button::attack:
        return "Y/B";
    case Button::attack2:
        return "X";
    case Button::special:
        return "ZR";
    case Button::jump:
        return "A";
    case Button::evade:
        return "R";
    case Button::pose:
        return "L";
    }
    return "?";
}

bool Driver::Refuses(const Ask& a) const {
    for (const auto& [v, name] : refused_) {
        if (v == a.verb && name == a.variant) {
            return true;
        }
    }
    return false;
}

std::optional<Ask> Driver::AskOf(Button b, Dir dir) const {
    const Kind& k = *kind_;
    Ask a{};
    switch (b) {
    case Button::attack:
        a = k.attack;
        break;
    case Button::attack2:
        a = k.attack2;
        break;
    case Button::special:
        a = k.special;
        break;
    case Button::jump:
        a = k.Hides() ? Ask{} : k.jump;
        break;
    case Button::evade:
        switch (dir) {
        case Dir::none:
            a = k.evade;
            break;
        case Dir::back:
            a = k.evade_back.Empty() ? k.evade : k.evade_back;  // (only back falls to the back step)
            break;
        case Dir::left:
            a = k.evade_left;
            break;
        case Dir::right:
            a = k.evade_right;
            break;
        case Dir::forward:
            a = k.evade_fwd;
            break;
        }
        break;
    case Button::pose:
        if (pose_ < k.PoseCount()) {
            a = k.poses[pose_].ask;
        }
        break;
    }
    if (a.Empty() || (a.needs_target && !kTargetSlotLive) || Refuses(a)) {
        return std::nullopt;
    }
    return a;
}

std::uint64_t Driver::CountFor(Button b) const {
    const Kind& k = *kind_;
    std::uint64_t n = k.attack_frames;
    if (b == Button::jump) {
        n = k.a_frames;
    } else if (b == Button::evade || b == Button::pose) {
        n = k.r_frames;
    }
    return std::max<std::uint64_t>(n != 0 ? n : k.attack_frames, 1);
}

std::int32_t Driver::WantFor(float speed, float top) const {
    const Kind& k = *kind_;
    if (!(speed >= kStandOfTop * top)) {
        return verb::kWait;  // (also a speed that is not a number)
    }
    if (k.run != 0 && speed >= kRunOfTop * top) {
        return k.run;
    }
    return k.walk;
}

std::array<float, 3> Driver::Ahead(const Pad& pad, float m) const {
    if (!pad.facing_yaw) {
        return pad.link_at;
    }
    const float y = *pad.facing_yaw;
    return {pad.link_at[0] + m * std::sin(y), pad.link_at[1], pad.link_at[2] + m * std::cos(y)};
}

std::optional<Move> Driver::Ability(const Ask& a, std::uint64_t frames, const Pad& pad) {
    Move m;
    m.verb = a.verb;
    m.variant = a.variant;
    m.start_over = last_ability_ == a.verb && last_variant_ == a.variant;
    if (kind_->places) {
        // At Link's lock-on target (ZL), as the enemy's own AI puts its foe there, else just ahead of his facing.
        m.place = pad.lock_at ? *pad.lock_at : Ahead(pad, kAbilityAheadM);
    }
    asked_ = m;
    asked_frames_ = std::max<std::uint64_t>(frames, 1);
    return asked_;
}

std::optional<Move> Driver::PressFor(Button b, Dir dir, const Pad& pad) {
    const Kind& k = *kind_;
    if (b == Button::jump && k.Hides()) {
        // The hide pair (A): sink, and sunk, rise; with no place (as P1's Stalchild).
        Move m;
        m.verb = sunk_ ? k.rise : k.sink;
        asked_ = m;
        asked_frames_ = CountFor(Button::jump);
        asked_button_ = b;
        return asked_;
    }
    if (sunk_) {
        return std::nullopt;
    }
    const auto a = AskOf(b, dir);
    if (!a) {
        return std::nullopt;
    }
    auto m = Ability(*a, CountFor(b), pad);
    asked_button_ = b;
    if (b == Button::pose) {
        asked_pose_ = true;
        const Ask& leave = k.poses[pose_].leave;
        if (!leave.Empty()) {
            asked_leave_ = leave;
        }
    }
    return m;
}

std::optional<Move> Driver::Locomotion(std::int32_t want, const Pad& pad) {
    Move m;
    m.verb = want;
    if (want != verb::kWait) {
        m.place = Ahead(pad, kAheadM);  // (far ahead: the carried body never arrives and stops)
    }
    asked_ = m;
    asked_frames_ = 0;
    asked_button_.reset();
    return asked_;
}

std::optional<Move> Driver::Step(const Pad& pad, std::uint64_t frame, std::optional<Slot> slot) {
    step_frame_ = frame;
    if (!retry_) {
        asked_pose_ = false;
        asked_leave_.reset();
        asked_button_.reset();
    }
    if (retry_) {
        asked_ = std::exchange(retry_, std::nullopt);
        asked_frames_ = retry_frames_;
        return asked_;
    }
    const Kind& k = *kind_;
    // Link's locomotion want, held kHoldFrames before it counts.
    const std::int32_t raw = WantFor(pad.speed, TopFor(pad.top));
    if (raw != raw_) {
        raw_ = raw;
        raw_from_ = frame;
    }
    if (frame - raw_from_ + 1 >= kHoldFrames) {
        want_ = raw_;
    }
    // N2: the taken locomotion verb seen in the slot, then gone from it while still wanted.
    if (loco_ != 0 && slot && !playing_) {
        if (slot->verb == loco_) {
            loco_seen_ = true;
        } else if (loco_seen_ && want_ == loco_) {
            left_ = Left{loco_, frame - loco_at_, slot->verb};
            loco_seen_ = false;
        }
    }
    if (appear_due_) {
        appear_due_ = false;  // (a busy answer asks it again through retry_)
        Move m;
        m.verb = k.appear;
        asked_ = m;
        asked_frames_ = kAppearFrames;
        posed_.reset();
        return asked_;
    }
    // design-forms-pvp-hit P2: a PvP hit on our form: its small-hit reaction cuts what plays (as a hit enemy's does),
    // with no place, for kHitFrames; not under the ground (sunk) and never again once the game refused it.
    if (pad.hit && !sunk_ && !hit_refused_) {
        if (playing_) {
            ended_ = Ended{playing_->verb, playing_->variant, frame - playing_->from, playing_->seen};
            playing_.reset();
        }
        kept_.reset();
        after_.reset();
        posed_.reset();  // (the reaction takes the body out of its pose, as the game's own)
        loco_ = 0;  // (the locomotion want is asked again after it)
        Move m;
        m.verb = verb::kInterruptSmallHit;
        m.start_over = last_ability_ == m.verb;
        asked_ = m;
        asked_frames_ = kHitFrames;
        return asked_;
    }
    // This frame's press (A first for a sinking kind: sunk, only A brings it up); a button whose Ask is empty on
    // this kind is no press (it never hides another's).
    std::optional<Button> press;
    const Dir dir = pad.evade ? pad.dir : Dir::none;
    if (k.Hides() && pad.sink) {
        press = Button::jump;
    } else if (!sunk_) {
        const std::array<std::pair<bool, Button>, 6> order{{{pad.attack, Button::attack},
                                                            {pad.attack2, Button::attack2},
                                                            {pad.special, Button::special},
                                                            {pad.sink, Button::jump},
                                                            {pad.evade, Button::evade},
                                                            {pad.pose, Button::pose}}};
        for (const auto& [pressed, b] : order) {
            // (posed: L asks the leave even when the pose list has no next pose to ask)
            if (pressed && (AskOf(b, dir) || (b == Button::pose && posed_))) {
                press = b;
                break;
            }
        }
    }
    // An ability plays its frames: nothing asked meanwhile (no locomotion cutting it); a press is kept for its end.
    if (playing_) {
        Play& now = *playing_;
        if (slot && slot->verb == now.verb) {
            now.seen = true;
        }
        const std::uint64_t frames = frame - now.from;
        if (frames < now.frames) {
            if (press) {
                kept_ = Kept{*press, frame, dir};
            }
            return std::nullopt;
        }
        ended_ = Ended{now.verb, now.variant, frames, now.seen};
        playing_.reset();
        loco_ = 0;  // (the locomotion want is asked again now, whatever was asked before the ability)
    }
    // A reaction the game plays on the form (a hit, Fall, Land) plays whole: nothing asked until it leaves.
    if (slot && slot->world) {
        if (press) {
            kept_ = Kept{*press, frame, dir};
        }
        return std::nullopt;
    }
    Dir press_dir = dir;
    if (!press && after_) {
        press = after_->button;  // (the press that asked a pose's leave: its move now, whatever its age)
        press_dir = after_->dir;
    } else if (!press && kept_ && frame - kept_->frame <= kPressKeepFrames) {
        press = kept_->button;
        press_dir = kept_->dir;
    }
    after_.reset();
    kept_.reset();
    if (posed_ && !sunk_) {
        // Posed (a Sit-type pose): L, any other button or a stick want first asks the pose's leave, the body never
        // snapping out of it; the other button's move follows at the leave's end. At rest: nothing asked, it sits.
        if (press || want_ != verb::kWait) {
            const Ask leave = *posed_;
            if (press && *press != Button::pose) {
                after_ = Kept{*press, frame, press_dir};
            }
            auto m = Ability(leave, CountFor(Button::pose), pad);
            asked_button_ = Button::pose;
            return m;
        }
        return std::nullopt;
    }
    if (press) {
        if (auto m = PressFor(*press, press_dir, pad)) {
            return m;
        }
    }
    if (sunk_) {
        return std::nullopt;  // under the ground: only A brings it up (the game's Stalchild walks only above)
    }
    if (want_ != loco_) {
        return Locomotion(want_, pad);
    }
    if (slot && slot->verb != want_ && frame - loco_at_ >= kReaskFrames) {
        return Locomotion(want_, pad);  // (N2: the slot left the want; asked again at most every kReaskFrames)
    }
    return std::nullopt;
}

void Driver::Answer(bool taken, std::uint64_t frame) {
    if (!asked_) {
        return;
    }
    if (!taken) {
        retry_ = std::exchange(asked_, std::nullopt);
        retry_frames_ = asked_frames_;
        return;
    }
    const Kind& k = *kind_;
    const std::int32_t v = asked_->verb;
    if (asked_frames_ == 0) {
        loco_ = v;
        loco_at_ = frame;
        loco_seen_ = false;
    } else {
        last_ability_ = v;
        last_variant_ = asked_->variant;
        if (k.Hides() && asked_button_ == Button::jump && (v == k.sink || v == k.rise)) {
            sunk_ = v == k.sink;
        } else if (k.Hides() && v == k.rise && !asked_button_) {
            sunk_ = false;  // (the made form's Appear: it is above ground)
        }
        if (posed_ && asked_button_ == Button::pose && asked_->verb == posed_->verb &&
            asked_->variant == posed_->variant) {
            posed_.reset();  // (its leave was taken: standing again)
        } else if (asked_pose_) {
            pose_ = k.PoseCount() != 0 ? (pose_ + 1) % k.PoseCount() : 0;
            if (asked_leave_) {
                posed_ = asked_leave_;
            }
        }
        playing_ = Play{v, asked_->variant, frame, asked_frames_, false};
    }
    asked_.reset();
}

void Driver::Refused(bool lasting) {
    if (asked_ && asked_frames_ != 0 && asked_->verb == verb::kInterruptSmallHit) {
        hit_refused_ = true;  // design-forms-pvp-hit P2: the kind's action root lacks it
    }
    if (lasting && asked_ && asked_frames_ != 0 && asked_button_ &&
        !(asked_button_ == Button::jump && kind_->Hides())) {
        // design-form-actions-all P1: a row's command the game refused: that button stays empty for this form (no
        // other move put there); a pose's leave refused: the pose is left by the next stick or button as any move.
        refused_.emplace_back(asked_->verb, asked_->variant);
        if (posed_ && asked_->verb == posed_->verb && asked_->variant == posed_->variant) {
            posed_.reset();
        }
        if (asked_pose_ && kind_->PoseCount() != 0) {
            pose_ = (pose_ + 1) % kind_->PoseCount();
        }
    }
    if (asked_ && asked_frames_ == 0) {
        loco_ = asked_->verb;  // (asked again only by the re-ask rule, never every frame)
        loco_at_ = step_frame_;
        loco_seen_ = false;
    }
    asked_.reset();
}

std::optional<Stick> StickOnGround(const std::array<float, 16>& m, float stick_x, float stick_y) {
    for (const float v : m) {
        if (!std::isfinite(v)) {
            return std::nullopt;
        }
    }
    if (!std::isfinite(stick_x) || !std::isfinite(stick_y)) {
        return std::nullopt;
    }
    // (As MoveAxes: forward from the w row, right from the x row less its part along forward.)
    double fx = m[12], fz = m[14];
    const double fl = std::hypot(fx, fz);
    if (!(fl > 1e-6)) {
        return std::nullopt;
    }
    fx /= fl, fz /= fl;
    double rx = m[0], rz = m[2];
    const double along = rx * fx + rz * fz;
    rx -= along * fx, rz -= along * fz;
    const double rl = std::hypot(rx, rz);
    if (!(rl > 1e-6 * std::max(1.0, std::hypot(static_cast<double>(m[0]), static_cast<double>(m[2]))))) {
        return std::nullopt;
    }
    rx /= rl, rz /= rl;
    const double length = std::min(1.0, std::hypot(static_cast<double>(stick_x), static_cast<double>(stick_y)));
    Stick s;
    s.length = static_cast<float>(length);
    const double dx = stick_x * rx + stick_y * fx, dz = stick_x * rz + stick_y * fz;
    s.yaw = static_cast<float>(std::hypot(dx, dz) > 1e-9 ? std::atan2(dx, dz) : std::atan2(fx, fz));
    return s;
}

std::string_view LeaveName(Leave l) {
    switch (l) {
    case Leave::none: return "none";
    case Leave::not_made: return "the form actor was not made";
    case Leave::no_driver: return "the form's AI named no node to ask moves with";
    case Leave::button: return "the form button";
    case Leave::link_dead: return "Link's life ran out";
    case Leave::form_gone: return "the form's actor went";
    case Leave::do_action: return "a door, ladder, crawlspace or talk";
    case Leave::event: return "an event";
    case Leave::scene: return "a scene change";
    case Leave::void_out: return "a void out";
    case Leave::switch_off: return "forms turned off";
    }
    return "?";
}

Leave LeaveFor(const World& w) {
    // Order: what the game does to Link first (his death, the void, the scene, an event), then the player's own.
    if (!w.switch_on) {
        return Leave::switch_off;
    }
    if (w.link_life && *w.link_life <= 0) {
        return Leave::link_dead;
    }
    if (w.void_out) {
        return Leave::void_out;
    }
    if (w.scene_changed) {
        return Leave::scene;
    }
    if (w.event) {
        return Leave::event;
    }
    if (!w.form_live) {
        return Leave::form_gone;
    }
    if (SendsBackToLink(w.do_action) && w.a_pressed) {
        return Leave::do_action;
    }
    if (w.toggle) {
        return Leave::button;
    }
    return Leave::none;
}

NoStart CanStart(const StartWorld& w) {
    if (!w.switch_on) {
        return NoStart::switch_off;
    }
    if (!w.form_in_pack) {
        return NoStart::not_in_pack;
    }
    if (!w.killed) {
        return NoStart::not_killed;
    }
    if (!w.link_life || *w.link_life <= 0) {
        return NoStart::dead;
    }
    if (w.carried) {
        return NoStart::carried;
    }
    if (w.lifting) {
        return NoStart::carrying;
    }
    if (w.event) {
        return NoStart::event;
    }
    if (w.menu) {
        return NoStart::menu;
    }
    if (!w.on_ground) {
        return NoStart::in_air;
    }
    if (!w.child && !w.adult_ok) {
        return NoStart::adult;
    }
    return NoStart::none;
}

std::string_view NoStartName(NoStart n) {
    switch (n) {
    case NoStart::none: return "none";
    case NoStart::switch_off: return "forms are off";
    case NoStart::not_in_pack: return "the puppet pack has no form actor (made before forms, or with them off)";
    case NoStart::not_killed: return "not enough kills of this kind on this save yet";
    case NoStart::event: return "an event";
    case NoStart::menu: return "a menu";
    case NoStart::in_air: return "not on the ground";
    case NoStart::adult: return "adult Link (this form is the child's: the Stalchild)";
    case NoStart::dead: return "no life";
    case NoStart::carrying: return "holding something";
    case NoStart::carried: return "being carried";
    }
    return "?";
}

Hearts::Out Hearts::Step(std::optional<std::int32_t> form_life) {
    Out out;
    if (!form_life) {
        return out;
    }
    if (!raised_) {
        raised_ = true;
        out.write_form = kFormLife;
        return out;
    }
    if (!base_) {
        if (*form_life > 0) {
            base_ = *form_life;  // (what the game kept of kFormLife)
        }
        return out;
    }
    if (*form_life < *base_) {
        out.hurt_link = *base_ - std::max(*form_life, std::int32_t{0});
        out.write_form = *base_;
    } else if (*form_life > *base_) {
        base_ = *form_life;
    }
    return out;
}

Session::Out Session::Step(const In& in, std::uint64_t now_ms) {
    Out out;
    bool started = false;
    if (state_ == State::off) {
        if (in.toggle) {
            started = true;
            const NoStart why = in.link_known ? CanStart(in.start) : NoStart::event;
            if (why != NoStart::none) {
                out.refused = why;
                return out;
            }
            state_ = State::making;
            since_ms_ = now_ms;
            at_ = in.link;
            scene_ = in.scene;
            ++epoch_;
        } else {
            return out;
        }
    }
    World w;
    w.toggle = in.toggle && !started;  // (a second hold while it is being made: back to Link too)
    w.link_life = in.start.link_life;
    w.form_live = state_ == State::making || in.form_live;
    w.do_action = state_ == State::live ? in.do_action : action::kNone;
    w.a_pressed = in.a_pressed;
    w.event = in.start.event;
    w.scene_changed = in.scene != scene_;
    w.switch_on = in.start.switch_on;
    Leave left = LeaveFor(w);
    if (left == Leave::none && state_ == State::making) {
        if (in.form_live && in.node) {
            state_ = State::live;
        } else if (in.form_live && now_ms - since_ms_ >= kMakeMs + kNodeMs) {
            left = Leave::no_driver;
        } else if (!in.form_live && now_ms - since_ms_ >= kMakeMs) {
            left = Leave::not_made;
        }
    }
    if (left != Leave::none) {
        state_ = State::off;
        out.left = left;
        return out;
    }
    out.want = true;
    out.epoch = epoch_;
    out.at = at_;
    return out;
}

bool NoHit::Marked(std::uint64_t body, std::uint32_t before) {
    if (!Ours(body)) {
        ours_.push_back(body);
    }
    return before == 0;
}

bool NoHit::Ours(std::uint64_t body) const {
    return std::find(ours_.begin(), ours_.end(), body) != ours_.end();
}

}  // namespace CoopEnemyForms
