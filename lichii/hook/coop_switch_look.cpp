// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_switch_look.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "coop/protocol/codec.hpp"
#include "coop_copy_awake.h"
#include "coop_fairy.h"
#include "coop_logic_set.h"
#include "coop_ocarina.h"
#include "coop_pivot.h"

namespace CoopSwitchLook {

namespace {
constexpr std::size_t kMaxNotes = 64;       // waiting for the walk at most
constexpr std::size_t kPlaySize = 0x30;     // the play request (as coop_rogue_chest_lid.cpp), its texts after it
constexpr std::size_t kTextSize = 0x10;
// A cell for each command: a slot keeps the pointer to its command's name, so a text in use is never overwritten.
constexpr std::array<std::string_view, 6> kCommands{"OnWait",      "OffWait",     "Button_Pushed",
                                                    "Button_Wait", "Lock_Locked", "Lock_Wait"};
constexpr std::size_t kOnWait = 0, kOffWait = 1, kButtonPushed = 2, kButtonWait = 3, kLockLocked = 4, kLockWait = 5;

struct Name {
    std::string_view actor;
    Kind kind;
};
constexpr Name kNames[] = {
    {"Obj_StepSwitch_A_01", Kind::latch_plate},
    {"Obj_StepSwitch_A_04", Kind::latch_plate},
    {"Obj_StepSwitch_A_05", Kind::latch_plate},
    {"Obj_DiveSwitch_A_01", Kind::latch_plate},
    {"Obj_StepSwitch_A_02", Kind::timed_plate},
    {"Obj_InsideJabu_Jabu_StepSwitch_A_03", Kind::weight_plate},
    {"Obj_EyeSwitch_A_02", Kind::eye},
    {"Obj_EyeSwitch_A_03", Kind::eye},
    {"Obj_EyeSwitch_GlassTruth_A_02", Kind::eye},
    {"Obj_EyeSwitch_A_05", Kind::timed_eye},
    {"Obj_HammerSwitch_A_01", Kind::hammer},
    {"Obj_SwitchHit_A_02", Kind::crystal},
    {"Obj_SwitchHit_A_03", Kind::crystal},
    {"Obj_SwitchHit_A_05", Kind::crystal},
    {"Obj_InsideJabu_Jabu_SwitchHit_A_01", Kind::crystal},
    {"Obj_InsideJabu_Jabu_SwitchHit_A_02", Kind::crystal},
    {"Obj_InsideJabu_Jabu_SwitchHit_A_03", Kind::crystal},
};

std::optional<std::uint8_t> OnState(CoopPuppet::Guest& guest, std::uint64_t actor) {
    const auto plug = CoopLogicSet::BoolPlug(guest, actor, coop::protocol::flag_hash("OnState"));
    return plug ? plug->value : std::nullopt;
}

std::vector<std::string> Commands(CoopPuppet::Guest& guest, std::uint64_t actor) {
    return CoopOcarina::AsSlotCommands(
        [&guest](std::uint64_t at) -> std::optional<std::uint64_t> {
            std::uint64_t v = 0;
            return guest.Read(at, &v, 8) ? std::optional(v) : std::nullopt;
        },
        actor);
}

// The slot of a plate's button or lock part, by the command it shows now.
std::optional<std::size_t> PartSlot(const std::vector<std::string>& commands, bool lock) {
    for (std::size_t i = 0; i < commands.size(); ++i) {
        const std::string& c = commands[i];
        if (lock ? c.starts_with("Lock") : c.starts_with("Button_") || c.starts_with("Push")) return i;
    }
    return std::nullopt;
}

// The actor's constraint of this name, or 0.
std::uint64_t ConstraintOf(CoopPuppet::Guest& guest, std::uint64_t actor, std::string_view named) {
    std::uint64_t at = actor;
    for (const std::uint64_t step : {slider::kActorParts, slider::kPartPhysics, slider::kPhysics, slider::kConstraintSet,
                                     slider::kConstraints}) {
        if (!guest.Read(at + step, &at, 8) || at == 0) return 0;
    }
    std::int32_t count = 0;
    std::uint64_t items = 0;
    if (!guest.Read(at + slider::kListCount, &count, 4) || !guest.Read(at + slider::kListItems, &items, 8) || items == 0) {
        return 0;
    }
    const std::uint32_t name = coop::protocol::flag_hash(named);
    for (std::int32_t i = 0; i < count && i < 32; ++i) {
        std::uint64_t item = 0, constraint = 0;
        std::uint32_t hash = 0;
        if (!guest.Read(items + 8 * static_cast<std::uint64_t>(i), &item, 8) || item == 0 ||
            !guest.Read(item + slider::kItemName, &hash, 4) || hash != name) {
            continue;
        }
        return guest.Read(item + slider::kItemConstraint, &constraint, 8) ? constraint : 0;
    }
    return 0;
}

// The constraint of the plate's button, or 0.
std::uint64_t SliderOf(CoopPuppet::Guest& guest, std::uint64_t actor) {
    return ConstraintOf(guest, actor, "SwitchSlider");
}

// A body's motion type as its setter reads it: the one asked for and not done yet first.
std::optional<std::uint32_t> MotionOf(CoopPuppet::Guest& guest, std::uint64_t body) {
    std::uint64_t pending = 0, flags = 0;
    if (!guest.Read(body + slider::kBodyPending, &pending, 8)) return std::nullopt;
    if (pending != 0) {
        std::uint32_t motion = 0;
        if (!guest.Read(pending + slider::kPendingFlags, &flags, 8)) return std::nullopt;
        if ((flags & 4) != 0) return guest.Read(pending + slider::kPendingMotion, &motion, 4) ? std::optional(motion) : std::nullopt;
    }
    if (!guest.Read(body + slider::kBodyFlags, &flags, 8)) return std::nullopt;
    return (flags & 0x40) != 0 ? 0u : (flags & 0x80) != 0 ? slider::kFollowsBone : slider::kDynamic;
}

// The button's body and the slope fixed to it by the constraint Button: the one body both constraints have is the button.
// Without that constraint the slider's only dynamic body, and no slope. 0 for one not found.
std::array<std::uint64_t, 2> ButtonBodies(CoopPuppet::Guest& guest, std::uint64_t actor, std::uint64_t constraint) {
    std::uint64_t on[2] = {}, fixed[2] = {};
    for (std::size_t i = 0; i < 2; ++i) guest.Read(constraint + slider::kBodies[i], &on[i], 8);
    if (const std::uint64_t slope = ConstraintOf(guest, actor, "Button"); slope != 0 && slope != constraint) {
        for (std::size_t i = 0; i < 2; ++i) guest.Read(slope + slider::kBodies[i], &fixed[i], 8);
        for (const std::uint64_t b : on) {
            if (b != 0 && (b == fixed[0]) != (b == fixed[1])) return {b, b == fixed[0] ? fixed[1] : fixed[0]};
        }
    }
    const bool first = on[0] != 0 && MotionOf(guest, on[0]) == slider::kDynamic;
    const bool second = on[1] != 0 && MotionOf(guest, on[1]) == slider::kDynamic;
    return {first == second ? 0 : on[first ? 0 : 1], 0};
}

std::optional<float> BodyY(CoopPuppet::Guest& guest, std::uint64_t constraint, std::size_t body) {
    std::uint64_t at = 0;
    float y = 0.0f;
    if (constraint == 0 || !guest.Read(constraint + slider::kBodies[body], &at, 8) || at == 0 ||
        !guest.Read(at + slider::kBodyY, &y, 4)) {
        return std::nullopt;
    }
    return y;
}

// How far the button is below where it was (`before`): of its two bodies the one that moved. Nothing when one that was
// read before is not now.
std::optional<float> Lowered(CoopPuppet::Guest& guest, std::uint64_t constraint, const std::optional<float> (&before)[2]) {
    std::optional<float> low;
    for (std::size_t i = 0; i < 2; ++i) {
        if (!before[i]) continue;
        const auto y = BodyY(guest, constraint, i);
        if (!y) return std::nullopt;
        low = std::max(low.value_or(0.0f), *before[i] - *y);
    }
    return low;
}

std::string Joined(const std::vector<std::string>& commands) {
    std::string out;
    for (const std::string& c : commands) out += (out.empty() ? "" : ", ") + c;
    return out.empty() ? "none read" : out;
}
}  // namespace

Kind KindOf(std::string_view actor) {
    for (const Name& n : kNames) {
        if (n.actor == actor) return n.kind;
    }
    return Kind::none;
}

bool Latches(Kind kind) { return kind == Kind::latch_plate || kind == Kind::hammer || kind == Kind::crystal; }

bool ShowsUp(const std::vector<std::string>& shown) {
    const auto slot = PartSlot(shown, false);
    return slot && shown[*slot] == kCommands[kButtonWait];
}

bool ForEvent(Kind kind) { return Latches(kind) || kind == Kind::eye; }

bool Events::Rose(std::uint64_t address, std::string_view event, bool played, bool others_here) {
    const auto [it, first] = states_.try_emplace({address, event});
    State& s = it->second;
    if (!first && played && !s.played && others_here) s.rose = true;
    if (!played) s.rose = false;
    s.played = played;
    s.walk = walk_;
    return s.rose;
}

void Events::End() {
    std::erase_if(states_, [this](const auto& kv) { return kv.second.walk != walk_; });
}

void Looker::Release(State& s, std::uint64_t now_ms) {
    s.held = false;
    s.let_go = true;
    s.step = 0;
    s.since_ms = now_ms;
}

void Looker::Want(const std::vector<Look>& on, const std::vector<Look>& here, std::uint64_t main,
                  std::uint64_t now_ms) {
    std::lock_guard lock(mutex_);
    plates_.clear();
    for (const Look& l : here) {  // (each of these kinds is one actor name)
        const Kind kind = KindOf(l.name);
        if (kind == Kind::timed_plate || kind == Kind::weight_plate) plates_.emplace_back(kind, l.address);
    }
    main_ = main;
    wanted_ms_ = now_ms;
    for (auto& kv : states_) {
        bool still = false;
        for (const Look& l : on) still = still || (l.address == kv.first && l.name == kv.second.name);
        if (kv.second.held && !still) {
            Release(kv.second, now_ms);
            if (kv.second.told) awake_[kv.first] = now_ms + kAwakeMs;
        }
        if (!kv.second.held) {  // let go: our own player on it now has its slider put back at once
            kv.second.on_it = std::any_of(here.begin(), here.end(), [&kv](const Look& l) {
                return l.ours && l.address == kv.first && l.name == kv.second.name;
            });
        }
    }
    for (const Look& l : on) {
        const Kind kind = KindOf(l.name);
        if (l.address == 0 || kind == Kind::none) continue;
        State& s = states_[l.address];
        if (s.held && s.name == l.name) {
            s.ours = s.ours || l.ours;
            s.on_it = l.ours;
            if (s.look_only && !l.look_only && !s.no_input) {  // held from now on: told by its input after all
                s.look_only = false;
                s.step = 0;
                s.since_ms = now_ms;
                awake_[l.address] = now_ms + kAwakeMs;
            }
            continue;
        }
        // Pressed again before the let-go was played: what we changed is still to be undone, by the way it was told.
        const State before = s.let_go && s.name == l.name ? s : State{};
        s = State{};
        s.told = before.told;
        s.ours = l.ours || before.ours;
        s.on_it = l.ours;
        s.slid = before.slid;
        s.up_end = before.up_end;
        s.pressed_end = before.pressed_end;
        s.y[0] = before.y[0];
        s.y[1] = before.y[1];
        s.bodies[0] = before.bodies[0];
        s.bodies[1] = before.bodies[1];
        s.rise_ms = before.rise_ms;
        s.look_only = l.look_only && (kind == Kind::timed_plate || kind == Kind::weight_plate) &&
                      !(before.told && !before.look_only && before.step == 0);  // (its BootUp is still 1)
        s.name = l.name;
        s.kind = kind;
        s.held = true;
        s.since_ms = now_ms;
        awake_[l.address] = now_ms + kAwakeMs;
    }
}

std::vector<std::uint64_t> Looker::Awake(std::uint64_t now_ms) {
    std::lock_guard lock(mutex_);
    std::erase_if(awake_, [now_ms](const auto& a) { return now_ms > a.second; });
    std::vector<std::uint64_t> out;
    for (const auto& a : awake_) out.push_back(a.first);
    const bool over = out.size() > CoopCopyAwake::kLookCap;
    if (over && !over_) {
        notes_.push_back("switch look: " + std::to_string(out.size()) + " switches to keep awake, only " +
                         std::to_string(CoopCopyAwake::kLookCap) + " are: the rest may look unpressed when far");
    }
    over_ = over;
    return out;
}

std::vector<std::string> Looker::TakeNotes() {
    std::lock_guard lock(mutex_);
    return std::exchange(notes_, {});
}

void Looker::Note(const State& s, const std::string& what) {
    if (notes_.size() < kMaxNotes) notes_.push_back("switch look: " + std::string(s.name) + ": " + what);
}

// One value of the switch's AI set by its board's own setter (as ExecuteBlackboardSetBool / SetS32 call it). Moves on
// to the next step when it has that value already, or is not found for kFindMs.
std::optional<CoopPuppet::Call> Looker::SetBoard(CoopPuppet::Guest& guest, std::uint64_t actor, State& s,
                                                 std::string_view key, bool is_s32, std::uint32_t value,
                                                 std::uint64_t now_ms) {
    const CoopPivot::ReadFn read = [&guest](std::uint64_t a, void* out, std::size_t n) { return guest.Read(a, out, n); };
    const auto found = CoopPivot::FindAiKey(read, actor, key, is_s32);
    std::uint64_t vtable = 0, setter = 0;
    if (!found || !guest.Read(found->board, &vtable, 8) || vtable == 0 ||
        !guest.Read(vtable + (is_s32 ? CoopPivot::ai::kVtS32Set : CoopPivot::ai::kVtBoolSet), &setter, 8) ||
        setter == 0) {
        if (now_ms > s.since_ms + kFindMs) {
            Note(s, "its AI has no " + std::string(key) + " (" +
                        CoopPivot::GraphFiles(CoopPivot::AiGraphsOf(read, actor)) + "): left as it is");
            s.step = SIZE_MAX;
        }
        return std::nullopt;
    }
    ++s.step;
    if (CoopPivot::BoardValue(read, found->board, found->index, is_s32) == static_cast<std::int32_t>(value)) {
        return std::nullopt;
    }
    s.told = true;
    CoopPuppet::Call c;
    c.function = setter;
    c.x[0] = found->board;
    c.x[1] = static_cast<std::uint32_t>(found->index);
    c.x[2] = value;
    return c;
}

// The input BootUp, a plain store: only when no room graph drives it and its address is this plug's own.
void Looker::SetBootUp(CoopPuppet::Guest& guest, std::uint64_t actor, State& s, std::uint8_t value,
                       std::uint64_t now_ms) {
    const std::uint32_t key = coop::protocol::flag_hash("BootUp");
    const auto plug = CoopLogicSet::InputPlug(guest, actor, key);
    const auto all = CoopLogicSet::AllPlugs(guest, actor);
    std::vector<std::uint64_t> others;
    for (const auto& [kind, other] : plates_) {
        if (kind != s.kind || other == actor || !CoopFairy::ActorPresent(guest, other)) continue;
        if (const auto o = CoopLogicSet::InputPlug(guest, other, key)) others.push_back(o->value_word);
    }
    const char* why = !plug || !all ? "not a live plug" : CoopLogicSet::InputNotOwn(*plug, *all, others, main_);
    if (why != nullptr) {
        if (now_ms > s.since_ms + kFindMs) {
            const bool show = s.held;
            Note(s, std::string("its input BootUp is not set (") + why + "): " + (show ? "shown only" : "left as it is"));
            s.step = show ? 0 : SIZE_MAX;
            s.look_only = s.no_input = show;
            s.since_ms = now_ms;
        }
        return;
    }
    if (plug->value.value_or(0) != value && CoopLogicSet::StoreInput(guest, *plug, value)) s.told = true;
    ++s.step;
}

std::optional<CoopPuppet::Call> Looker::Play(CoopPuppet::Guest& guest, std::uint64_t actor, std::size_t command,
                                             std::int32_t slot) {
    if (block_ == 0) return std::nullopt;
    std::array<char, kTextSize> text{};
    std::memcpy(text.data(), kCommands[command].data(), kCommands[command].size());
    const std::uint64_t name = block_ + kPlaySize + kTextSize * command;
    std::array<std::uint8_t, kPlaySize> request{};
    const float rate = 1.0f, unset = -1.0f;
    std::memcpy(request.data(), &actor, 8);
    std::memcpy(request.data() + 0x08, &name, 8);
    std::memcpy(request.data() + 0x10, &slot, 4);
    std::memcpy(request.data() + CoopPuppet::addr::kPlayRate, &rate, 4);
    std::memcpy(request.data() + 0x18, &unset, 4);
    std::memcpy(request.data() + 0x1c, &unset, 4);
    if (!guest.Write(name, text.data(), text.size()) || !guest.Write(block_, request.data(), request.size())) {
        return std::nullopt;
    }
    CoopPuppet::Call c;
    c.function = main_ + CoopPuppet::addr::kPlayAs;
    c.x[0] = block_;
    return c;
}

// One part of a plate shown pressed or up by its own animation. Moves on when it is asked, shows it already, or the
// plate has no such part.
std::optional<CoopPuppet::Call> Looker::PlayPart(CoopPuppet::Guest& guest, std::uint64_t actor, State& s, bool lock,
                                                 bool on, std::uint64_t now_ms) {
    const std::size_t command = lock ? (on ? kLockLocked : kLockWait) : (on ? kButtonPushed : kButtonWait);
    const auto shown = Commands(guest, actor);
    const auto slot = PartSlot(shown, lock);
    if (!slot) {
        if (lock) {
            ++s.step;
        } else if (now_ms > s.since_ms + kFindMs) {
            Note(s, "no button animation found (" + Joined(shown) + "): left as it is");
            s.step = SIZE_MAX;
        }
        return std::nullopt;
    }
    if (shown[*slot] == kCommands[command]) {
        ++s.step;
        return std::nullopt;
    }
    const auto call = Play(guest, actor, command, static_cast<std::int32_t>(*slot));
    if (call) {
        s.told = s.told || on;
        ++s.step;
    }
    return call;
}

// The next of the button's two bodies told to follow its bone, or given back to the physics. Nothing when both are done.
std::optional<CoopPuppet::Call> Looker::SetMotion(CoopPuppet::Guest& guest, std::uint64_t actor,
                                                  std::uint64_t constraint, State& s, bool follow) {
    const auto call = [this](std::uint64_t body, std::uint32_t motion) {
        CoopPuppet::Call c;
        c.function = main_ + slider::kSetMotion;
        c.x[0] = body;
        c.x[1] = motion;
        return c;
    };
    if (follow) {
        const auto bodies = ButtonBodies(guest, actor, constraint);
        for (std::size_t i = 0; i < 2; ++i) {
            if (bodies[i] == 0 || MotionOf(guest, bodies[i]) != slider::kDynamic) continue;
            s.bodies[i] = bodies[i];
            return call(bodies[i], slider::kFollowsBone);
        }
        return std::nullopt;
    }
    for (std::uint64_t& ours : s.bodies) {
        if (ours == 0) continue;
        const std::uint64_t body = std::exchange(ours, 0);
        bool still = false;  // one of the plate's bodies
        for (const std::uint64_t c : {constraint, ConstraintOf(guest, actor, "Button")}) {
            for (const std::uint64_t at : slider::kBodies) {
                std::uint64_t b = 0;
                still = still || (c != 0 && guest.Read(c + at, &b, 8) && b == body);
            }
        }
        if (still && MotionOf(guest, body) == slider::kFollowsBone) return call(body, slider::kDynamic);
    }
    return std::nullopt;
}

// The button of a plate that is only shown, held down by its slider (see the header), and put back.
std::optional<CoopPuppet::Call> Looker::Slide(CoopPuppet::Guest& guest, std::uint64_t actor, State& s,
                                              std::uint64_t now_ms) {
    const bool down = s.held && s.look_only && !s.on_it && !s.no_slider &&
                      (s.slid != Slid::no || (s.step >= 1 && s.step != SIZE_MAX));
    // With our own player on it the game has the bodies as it wants them.
    const bool give_back = !down && !s.on_it && (s.bodies[0] != 0 || s.bodies[1] != 0);
    if (!give_back && (down ? s.slid == Slid::down : s.slid == Slid::no)) return std::nullopt;
    const std::uint64_t constraint = SliderOf(guest, actor);
    std::uint64_t data = 0;
    if (constraint != 0) guest.Read(constraint + slider::kData, &data, 8);
    if (data == 0) {
        // (Changed already: tried again until it is put back or the actor is gone.)
        if (s.slid == Slid::no && now_ms > s.since_ms + kFindMs) {
            Note(s, "no slider found: its button stays as it is");
            s.no_slider = true;
        }
        return std::nullopt;
    }
    const auto set = [this, constraint](std::uint64_t setter, float end) {
        CoopPuppet::Call c;
        c.function = main_ + setter;
        c.x[0] = constraint;
        c.s0 = end;
        return c;
    };
    if (give_back) {
        if (const auto call = SetMotion(guest, actor, constraint, s, false)) return call;
        if (s.slid == Slid::no) return std::nullopt;
    }
    if (down) {
        if (s.slid == Slid::end_moved) {
            if (const auto call = SetMotion(guest, actor, constraint, s, true)) return call;
            s.slid = Slid::down;
            return set(slider::kSetUpEnd, s.pressed_end);
        }
        float up = 0.0f, pressed = 0.0f;
        if (!guest.Read(data + slider::kUpEnd, &up, 4) || !guest.Read(data + slider::kPressedEnd, &pressed, 4)) {
            return std::nullopt;
        }
        const float stroke = up - pressed;
        if (std::fabs(stroke) < kMinStroke) return std::nullopt;  // the plate's own On holds it down now
        if (!(stroke > 0.0f && stroke < kMaxStroke)) {            // (a NaN too)
            char text[96];
            std::snprintf(text, sizeof text, "its slider reads %.3f to %.3f: its button stays as it is",
                          static_cast<double>(up), static_cast<double>(pressed));
            Note(s, text);
            s.no_slider = true;
            return std::nullopt;
        }
        if (!s.y[0] && !s.y[1]) {  // (kept from before: it may still be on its way up)
            for (std::size_t i = 0; i < 2; ++i) s.y[i] = BodyY(guest, constraint, i);
        }
        if (!s.y[0] && !s.y[1]) {  // it could not be seen to come up again
            if (now_ms > s.since_ms + kFindMs) {
                Note(s, "no button body found: its button stays as it is");
                s.no_slider = true;
            }
            return std::nullopt;
        }
        s.up_end = up;
        s.pressed_end = pressed;
        s.slid = Slid::end_moved;
        return set(slider::kSetPressedEnd, pressed - kPastPressed);
    }
    if (s.slid == Slid::down) {
        s.slid = Slid::end_moved;
        s.rise_ms = now_ms;
        return set(slider::kSetUpEnd, s.up_end);
    }
    if (!s.held && !s.on_it) {  // near its pressed end the AI would turn it On: wait until it is up
        const float stroke = s.up_end - s.pressed_end;
        const float low = Lowered(guest, constraint, s.y).value_or(stroke);
        // Pushed further down than its own pressed end, against the motor: something real lies on it (a crate on a weight
        // plate) and is its press now. With the pressed end kept away it would sink on and the plate never turn On.
        const bool weighed = low > stroke + kMinStroke && now_ms >= s.rise_ms + kSettleMs;
        if (low >= stroke / 2 && !weighed) {
            if (s.rise_ms != 0 && now_ms < s.rise_ms + kRiseMs) {
                awake_[actor] = now_ms + kAwakeMs;
            } else if (s.rise_ms != 0) {
                Note(s, "its button is not up yet: its pressed end waits");
                s.rise_ms = 0;
            }
            return std::nullopt;
        }
    }
    s.slid = Slid::no;
    return set(slider::kSetPressedEnd, s.pressed_end);
}

// A told switch read back: said once, and told again when the game put it back.
std::optional<CoopPuppet::Call> Looker::Check(CoopPuppet::Guest& guest, std::uint64_t actor, State& s,
                                              std::uint64_t now_ms) {
    s.check_ms = now_ms + kCheckMs;
    const auto shown = Commands(guest, actor);
    std::string values;
    bool put_back = false;
    if (s.kind == Kind::eye) {
        const CoopPivot::ReadFn read = [&guest](std::uint64_t a, void* p, std::size_t n) { return guest.Read(a, p, n); };
        for (const char* key : {"isActive", "isInitActive"}) {
            const auto at = CoopPivot::FindAiKey(read, actor, key, false);
            const auto v = at ? CoopPivot::BoardValue(read, at->board, at->index, false) : std::nullopt;
            values += std::string(key) + " " + (v ? std::to_string(*v) : "?") + ", ";
            put_back = put_back || v == 0;
        }
    }
    if (!s.checked) {
        s.checked = true;
        std::uint32_t requests = 0;
        guest.Read(actor + CoopCopyAwake::kActorRequests, &requests, sizeof requests);
        char text[24];
        std::snprintf(text, sizeof text, "%#x", static_cast<unsigned>(requests));
        std::string button;
        if (s.slid == Slid::down) {
            const float low = Lowered(guest, SliderOf(guest, actor), s.y).value_or(0.0f);
            char at[64];
            std::snprintf(at, sizeof at, ", button %.2f of %.2f m lower%s", static_cast<double>(low),
                          static_cast<double>(s.up_end - s.pressed_end),
                          low < (s.up_end - s.pressed_end) * kDownShare ? " (NOT DOWN)" : "");
            button = at;
        }
        Note(s, "read back: " + values + "animations " + Joined(shown) + button + ", requests " + text);
    }
    if (s.retells >= kRetells) return std::nullopt;
    if (s.look_only) {  // our own player's press ended while the other's lasts: its AI showed it up again
        put_back = ShowsUp(shown);
        if (s.slid == Slid::down && s.bodies[0] != 0 && MotionOf(guest, s.bodies[0]) == slider::kDynamic) {
            ++s.retells;  // and gave the button back to the physics: Slide does it again
            s.slid = Slid::end_moved;
        }
    }
    if (put_back) {
        ++s.retells;
        s.step = 0;
        s.since_ms = now_ms;
        awake_[actor] = now_ms + kAwakeMs;
        return std::nullopt;
    }
    if (s.kind == Kind::eye && !shown.empty() && shown[0] != "OnWait" && shown[0] != "On" && shown[0] != "Close") {
        ++s.retells;
        awake_[actor] = now_ms + kAwakeMs;
        return Play(guest, actor, kOnWait);
    }
    return std::nullopt;
}

Looker::Result Looker::Look1(CoopPuppet::Guest& guest, std::uint64_t actor, State& s, std::uint64_t now_ms) {
    if (!CoopFairy::ActorPresent(guest, actor) || !CoopFairy::ActorNamed(guest, actor, s.name)) {
        s.slid = Slid::no;  // its slider went with it
        s.bodies[0] = s.bodies[1] = 0;
        return {{}, true};
    }
    if (const auto slide = Slide(guest, actor, s, now_ms)) return {slide, false};
    if (s.let_go && s.look_only) {
        if (!s.told) return {{}, true};
        if (now_ms < s.since_ms + kSettleMs) return {};
        if (s.step > 1) return {{}, true};
        // Still on: our player's own press, which its AI ends, or another player's weight (coop_lift_ride's stander sets
        // it too, a little longer than they stand). Put up once that is over, if it is not up by then.
        if (OnState(guest, actor) == std::uint8_t{1}) {
            s.since_ms = now_ms;
            awake_[actor] = now_ms + kAwakeMs;
            return {};
        }
        return {PlayPart(guest, actor, s, s.step == 1, false, now_ms), false};
    }
    if (s.let_go) {
        switch (s.kind) {
        case Kind::weight_plate:
        case Kind::timed_plate:
            if (s.step == 0) {
                if (!s.told) return {{}, true};
                SetBootUp(guest, actor, s, 0, now_ms);
                return {};
            }
            // Our own player's press keeps its own time: the AI ends it, as in solo.
            if (s.kind != Kind::timed_plate || s.ours) return {{}, true};
            if (s.step == 1) return {SetBoard(guest, actor, s, "ForceOff", false, 1, now_ms), false};
            if (s.step == 2) {  // its Off branch has cleared it by now; a 1 left would end the next press
                if (now_ms < s.since_ms + kSettleMs) return {};
                return {SetBoard(guest, actor, s, "ForceOff", false, 0, now_ms), false};
            }
            return {{}, true};
        case Kind::timed_eye:
            if (!s.told) return {{}, true};
            if (now_ms < s.since_ms + kSettleMs) return {};
            // On by itself now: our player's own shot, its AI opens it when its time is over.
            if (OnState(guest, actor) == std::uint8_t{1}) return {{}, true};
            return {Play(guest, actor, kOffWait), true};
        default:
            return {{}, true};  // it stays on, as after a local press
        }
    }
    Result out;
    if (s.told && s.noted && now_ms >= s.check_ms) {
        out.call = Check(guest, actor, s, now_ms);
        if (out.call) return out;
    }
    switch (s.kind) {
    case Kind::latch_plate:
        if (s.step == 0) out.call = SetBoard(guest, actor, s, "IsOn", false, 1, now_ms);
        break;
    case Kind::crystal:
        if (s.step == 0) out.call = SetBoard(guest, actor, s, "Active", false, 1, now_ms);
        break;
    case Kind::eye:
        if (s.step == 0) {
            out.call = SetBoard(guest, actor, s, "isActive", false, 1, now_ms);
        } else if (s.step == 1) {
            out.call = SetBoard(guest, actor, s, "isInitActive", false, 1, now_ms);
        }
        break;
    case Kind::hammer:
        if (s.step == 0) {
            const CoopPivot::ReadFn read = [&guest](std::uint64_t a, void* p, std::size_t n) {
                return guest.Read(a, p, n);
            };
            const auto state = CoopPivot::FindAiKey(read, actor, "CurrentState", true);
            if (state && CoopPivot::BoardValue(read, state->board, state->index, true).value_or(0) != 0) {
                s.step = SIZE_MAX;  // pressed here already
                break;
            }
            out.call = SetBoard(guest, actor, s, "IsFirstOn", false, 0, now_ms);
        } else if (s.step == 1) {
            out.call = SetBoard(guest, actor, s, "CurrentState", true, 1, now_ms);
        }
        break;
    case Kind::timed_plate:
    case Kind::weight_plate:
        if (s.look_only) {
            // (Down by our own player's press: nothing to show until that ends. Told by what it shows: its OnState is
            // also set by another player's weight on it, coop_lift_ride's stander, with the plate still up.)
            if (s.step == 1 ||
                (s.step == 0 && (OnState(guest, actor) != std::uint8_t{1} || ShowsUp(Commands(guest, actor))))) {
                out.call = PlayPart(guest, actor, s, s.step == 1, true, now_ms);
            }
        } else if (s.step == 0) {
            SetBootUp(guest, actor, s, 1, now_ms);
        } else if (s.step == 1 && s.kind == Kind::timed_plate) {
            out.call = SetBoard(guest, actor, s, "ForceOff", false, 0, now_ms);  // pressed again in a let-go
        }
        break;
    case Kind::timed_eye:
        if (s.step == 0 && block_ != 0) {
            out.call = Play(guest, actor, kOnWait);
            if (out.call) {
                s.told = true;
                ++s.step;
            }
        }
        break;
    case Kind::none:
        out.forget = true;
        break;
    }
    if (s.told && !s.noted) {
        s.noted = true;
        s.check_ms = now_ms + kCheckMs;
        char at[24];
        std::snprintf(at, sizeof at, "%#llx", static_cast<unsigned long long>(actor));
        Note(s, std::string("on for the group: ") + at +
                    (s.look_only ? " shows it (its look only: our asker waits)" : " is told"));
    }
    return out;
}

std::optional<CoopPuppet::Call> Looker::Step(CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                             std::uint64_t now_ms) {
    std::lock_guard lock(mutex_);
    if (after_call && std::exchange(asked_malloc_, false)) {
        block_ = result;
        if (result == 0) {
            failed_ = true;
            notes_.emplace_back("switch look: the game's malloc gave nothing; the others' timed switches look unpressed");
        }
    }
    if (!after_call) {
        frame_.clear();
        bool play = false;
        for (auto& kv : states_) {
            if (kv.second.held && now_ms > wanted_ms_ + kWantMs) Release(kv.second, now_ms);
            play = play || kv.second.kind == Kind::timed_eye || kv.second.kind == Kind::eye || kv.second.look_only;
            frame_.push_back(kv.first);
        }
        if (main_ == 0) return std::nullopt;
        if (play && block_ == 0 && !failed_) {  // the malloc is asked at the start of a frame only
            asked_malloc_ = true;
            CoopPuppet::Call c;
            c.function = main_ + CoopPuppet::addr::kMalloc;
            c.x[0] = kPlaySize + kTextSize * kCommands.size();
            return c;
        }
    }
    while (!frame_.empty()) {
        const std::uint64_t actor = frame_.front();
        frame_.pop_front();
        const auto it = states_.find(actor);
        if (it == states_.end()) continue;
        const Result r = Look1(guest, actor, it->second, now_ms);
        // (kept while its slider or its bodies are still to be put back)
        const State& s = it->second;
        const bool changed = s.slid != Slid::no || s.bodies[0] != 0 || s.bodies[1] != 0;
        if (r.forget && !changed) states_.erase(it);  // (gone while held: wanted again by the next walk that sees it)
        if (r.call) return r.call;
    }
    return std::nullopt;
}

Looker& TheLooker() {
    static Looker looker;
    return looker;
}

Events& TheEvents() {
    static Events events;
    return events;
}

}  // namespace CoopSwitchLook
