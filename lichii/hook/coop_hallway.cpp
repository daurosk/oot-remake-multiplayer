// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_hallway.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <utility>

#include "coop/protocol/codec.hpp"
#include "coop_fairy.h"
#include "coop_logic_set.h"

namespace CoopHallway {

namespace {

struct Box {
    float x0, x1, y0, y1, z0, z1;
};
// The trigger Area's box (half sizes 5, 5, 21 around its centre) grown by 0.5 to its walls; the height from just
// under the floor (124.5) to the turned floor's top.
constexpr std::array<Box, 2> kBoxes{{
    {-61.93f, -50.93f, 116.17f, 132.17f, -54.39f, -11.39f},  // west, centre x -56.43
    {51.07f, 62.07f, 116.17f, 132.17f, -54.39f, -11.39f},    // east, centre x 56.57
}};

// All that turns: the corridor's model is the hallway and the chamber at its far end (west: the Boss Key's chest), one
// body round the axis x -56.5 / 56.5, y 126. Its bounds (ActorInfo ModelAabb: 11.18 at most from the axis, 18.63 behind
// its place at z -50.25) grown by 0.5; the near end is the trigger box's. The game's trigger box leaves the chamber out:
// in solo nobody is in there when the eye is shot.
constexpr std::array<Box, 2> kTurning{{
    {-68.18f, -44.82f, 114.32f, 137.68f, -69.38f, -11.39f},  // west
    {44.82f, 68.18f, 114.32f, 137.68f, -69.38f, -11.39f},    // east
}};

bool Inside(const Box& b, const Vec& p) {
    return std::isfinite(p[0]) && std::isfinite(p[1]) && std::isfinite(p[2]) && p[0] >= b.x0 && p[0] <= b.x1 &&
           p[1] >= b.y0 && p[1] <= b.y1 && p[2] >= b.z0 && p[2] <= b.z1;
}

const char* Side(int hallway) {
    return hallway == 0 ? "west" : "east";
}

std::string Names(const std::vector<std::string>& who) {
    std::string out;
    for (std::size_t i = 0; i < who.size(); ++i) {
        if (i > 0) out += i + 1 == who.size() ? " and " : ", ";
        out += who[i];
    }
    return out;
}

} // namespace

std::optional<int> HallwayAt(std::string_view scene, const Vec& p) {
    if (scene != kScene) {
        return std::nullopt;
    }
    for (int i = 0; i < static_cast<int>(kBoxes.size()); ++i) {
        if (Inside(kBoxes[static_cast<std::size_t>(i)], p)) {
            return i;
        }
    }
    return std::nullopt;
}

int HallwayOfShooter(const Vec& shooter) {
    return shooter[0] < 0.0f ? 0 : 1;
}

bool IsTurn(std::string_view event) {
    // The eye's hit asks the room's setting (RSDB EventSetting ForestTemple_Room11_RoomSpin, _Room22_RoomSpin: run
    // hs-ft-twist-173 logged "the game asked the event 'ForestTemple_Room11_RoomSpin'"), whose flow plays the
    // twist (Dm_ForestTemple_0005/_0007, TwistCorridorEvent); those are asked by name too.
    return event == "ForestTemple_Room11_RoomSpin" || event == "ForestTemple_Room22_RoomSpin" ||
           event == "Dm_ForestTemple_0005" || event == "Dm_ForestTemple_0007";
}

Verdict Decide(std::string_view event, std::string_view scene, const Vec& self, std::span<const Other> others) {
    Verdict v;
    if (!IsTurn(event) || scene != kScene) {
        return v;
    }
    v.hallway = HallwayOfShooter(self);
    std::vector<const Other*> inside;
    for (const Other& o : others) {
        if (!o.can_move || !o.scene || *o.scene != kScene) {
            continue;
        }
        if (HallwayAt(*o.scene, o.position) == v.hallway) {
            inside.push_back(&o);
        }
    }
    std::sort(inside.begin(), inside.end(), [](const Other* a, const Other* b) { return a->number < b->number; });
    for (const Other* o : inside) {
        v.who.push_back(o->name.empty() ? "player " + std::to_string(o->number) : o->name);
    }
    v.refuse = !v.who.empty();
    return v;
}

const std::array<std::uint32_t, 2> kTurnFlags{{
    0x8f83a5b8,  // ForestTemple_SageOfForest_TwistedCorridor_A_02: west
    0x98c5e49d,  // ForestTemple_SageOfForest_TwistedCorridor_A_01: east
}};

std::optional<int> HallwayOfFlag(std::uint32_t hash) {
    switch (hash) {
    case 0x8f83a5b8:  // ForestTemple_SageOfForest_TwistedCorridor_A_02
    case 0x63782af6:  // .._A_03
    case 0xcfd7982b:  // .._A_04
        return 0;
    case 0x98c5e49d:  // .._A_01
        return 1;
    default:
        return std::nullopt;
    }
}

bool TurnWaits(int hallway, const Here& here) {
    if (here.scene != kScene) {
        return false;
    }
    return here.in_event || !here.at || Inside(kTurning.at(static_cast<std::size_t>(hallway)), *here.at);
}

std::optional<int> HallwayOfTurn(std::string_view event) {
    if (event == "ForestTemple_Room11_RoomSpin" || event == "Dm_ForestTemple_0005") {
        return 0;
    }
    if (event == "ForestTemple_Room22_RoomSpin" || event == "Dm_ForestTemple_0007") {
        return 1;
    }
    return std::nullopt;
}

std::optional<int> HallwayOfEyeAsk(std::string_view event) {
    return event.starts_with("Dm_") ? std::nullopt : HallwayOfTurn(event);
}

std::optional<Eye> ReadEye(CoopPuppet::Guest& guest, std::uint64_t main_base, int hallway, std::string* why) {
    const auto fail = [why](std::string what) -> std::optional<Eye> {
        if (why != nullptr) *why = std::move(what);
        return std::nullopt;
    };
    constexpr float kNearM = 1.5f;  // as CoopEyeSwitch::kEyeAtM
    const EyePlace& place = kEyes.at(static_cast<std::size_t>(hallway));
    const std::uint64_t actor = CoopFairy::WalkActors(guest, main_base, [&](std::uint64_t a) {
        Vec p{};
        if (!CoopFairy::ActorPresent(guest, a) || !CoopFairy::ActorNamed(guest, a, place.actor) ||
            !guest.Read(a + CoopPuppet::addr::kActorPosition, p.data(), sizeof p)) {
            return false;
        }
        return std::hypot(p[0] - place.at[0], p[1] - place.at[1], p[2] - place.at[2]) <= kNearM;
    });
    if (actor == 0) {
        return fail("no such actor at its place");
    }
    const auto plugs = CoopLogicSet::AllPlugs(guest, actor);
    if (!plugs) {
        return fail("its logic is not live");
    }
    // The live tree lists a plug under its name's hash xor its type: an output bool (7) under hash ^ 7, an input (0)
    // under the plain hash (run NEXT2-62's probe: `93c13518:0` is BootUp, `f1792ec4:7` is OnState).
    const auto value = [&plugs](std::string_view name, std::uint8_t type) -> std::optional<bool> {
        const std::uint32_t key = coop::protocol::flag_hash(name) ^ type;
        for (const auto& p : *plugs) {
            if (p.key == key && p.type == type && p.value) {
                return *p.value != 0;
            }
        }
        return std::nullopt;
    };
    const auto state = value("OnState", CoopLogicProbe::kBool);
    const auto told = value("BootUp", CoopLogicSet::kInputType);
    if (!state || !told) {
        std::string what = !state && !told ? "no OnState and no BootUp" : !state ? "no OnState" : "no BootUp";
        what += " among its plugs (key:type):";
        for (const auto& p : *plugs) {
            char text[24];
            std::snprintf(text, sizeof text, " %08x:%u", static_cast<unsigned>(p.key), static_cast<unsigned>(p.type));
            what += text;
        }
        return fail(std::move(what));
    }
    return Eye{.state = *state, .told = *told};
}

bool Answers::Refuses(int hallway, const std::optional<Eye>& eye, bool in_session, std::string_view why) {
    if (!in_session && !had_session_) {
        return false;
    }
    One& one = of_.at(static_cast<std::size_t>(hallway));
    if (!eye) {
        if (!one.unread) {
            one.unread = true;
            one.why = why;
        }
        return false;
    }
    const bool same_run = one.asked && frame_ - one.last_ask <= kBreak;
    const bool away = eye->state != eye->told;
    one.shot = away && same_run && (one.shot || one.state != eye->state);
    one.asked = true;
    one.state = eye->state;
    one.last_ask = frame_;
    if (one.shot) {
        one.refused = 0;  // (the arrow's own first ask, before the state changed)
        one.late = false;
        return false;
    }
    one.late = one.late || (away && !same_run);
    ++one.refused;
    return true;
}

std::vector<std::string> Answers::Frame(bool world_runs) {
    std::vector<std::string> out;
    had_session_ = true;
    if (!world_runs) {
        return out;
    }
    ++frame_;
    for (std::size_t i = 0; i < of_.size(); ++i) {
        One& one = of_[i];
        const std::string eye = "our " + std::string(Side(static_cast<int>(i))) + " eye ";
        if (one.unread && !one.unread_said) {
            one.unread_said = true;
            out.push_back(eye + "asked the turn but could not be read" + (one.why.empty() ? "" : " (" + one.why + ")") +
                          ": run (said once)");
        }
        if (one.refused != 0 && frame_ - one.last_ask > kBreak) {
            out.push_back(eye + (one.late ? "answered an earlier turn late (" : "only followed the turn flag (") +
                          std::to_string(one.refused) + " asks): not run");
            one.refused = 0;
            one.late = false;
        }
    }
    return out;
}

std::vector<std::string> TurnWatch::Frame(const Here& here, const std::array<std::optional<bool>, 2>& turned) {
    std::vector<std::string> out;
    if (here.scene != kScene || !here.at) {
        last_ = {};  // out of the temple or loading: the room comes up with what the flags say then
        return out;
    }
    for (std::size_t i = 0; i < last_.size(); ++i) {
        if (!turned[i]) {
            continue;
        }
        if (last_[i] && *last_[i] != *turned[i]) {
            const std::string side = Side(static_cast<int>(i));
            const char* to = *turned[i] ? "1" : "0";
            out.push_back(here.in_event ? "our turn of the " + side + " hallway (turn flag now " + to +
                                              "): the others take it over"
                                        : "the " + side + " hallway's turn taken over from another player (turn flag now " +
                                              to + ")");
        }
        last_[i] = turned[i];
    }
    return out;
}

std::string OurLine(const Verdict& v) {
    return "The " + std::string(Side(v.hallway)) + " hallway can't turn: " + Names(v.who) +
           (v.who.size() == 1 ? " is" : " are") + " in it.";
}

std::string TheirLine(const Verdict& v) {
    return Names(v.who) + ", step out of the " + std::string(Side(v.hallway)) + " hallway: I want to turn it.";
}

void Lines::Refused(const Verdict& v, std::uint64_t now_us) {
    if (!v.refuse || v.hallway < 0 || v.hallway > 1) {
        return;
    }
    std::uint64_t& at = said_at_[static_cast<std::size_t>(v.hallway)];
    if (at != 0 && now_us - at < kSayEveryUs) {
        return;
    }
    at = now_us;
    ours_.push_back(OurLine(v));
    chats_.push_back(TheirLine(v));
}

std::vector<std::string> Lines::TakeOurs() {
    return std::exchange(ours_, {});
}

std::vector<std::string> Lines::TakeChats() {
    return std::exchange(chats_, {});
}

} // namespace CoopHallway
