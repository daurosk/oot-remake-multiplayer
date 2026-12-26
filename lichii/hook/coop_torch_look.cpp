// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_torch_look.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <utility>

#include "coop_fairy.h"
#include "coop_logic_set.h"
#include "coop_puppet_sound.h"

namespace CoopTorchLook {

namespace {

namespace sa = CoopPuppetSound::addr;

constexpr std::size_t kMaxNotes = 64;  // waiting for the walk at most
constexpr std::array<const char*, 5> kTexts{"Ignite", "Burn", "Extinguish", "Chemical_FireStart", "Chemical_Fire"};

std::uint64_t Read64(CoopPuppet::Guest& guest, std::uint64_t at) {
    std::uint64_t v = 0;
    return at != 0 && guest.Read(at, &v, sizeof v) ? v : 0;
}

// The timed torch plays its own keys; the others have the chemistry's.
bool OwnKeys(const CoopRoomObjects::SwitchPlug& line) {
    return line.name.starts_with("Obj_CandleStick_TimeExtinguish");
}

}  // namespace

void Look::Want(const std::vector<CoopTorchFlame::Torch>& shown, const std::vector<CoopTorchFlame::Torch>& held,
                std::uint64_t main, std::uint64_t now_ms) {
    std::lock_guard lock(mutex_);
    main_ = main;
    wanted_ms_ = now_ms;
    for (auto& [actor, s] : torches_) {
        const CoopTorchFlame::Torch t{actor, s.line};
        s.shown = std::find(shown.begin(), shown.end(), t) != shown.end();
        s.held = std::find(held.begin(), held.end(), t) != held.end();
    }
    for (const auto& t : shown) {
        if (t.address == 0 || t.line == nullptr || torches_.contains(t.address)) continue;
        std::array<bool, kMaxTorches> used{};
        for (const auto& kv : torches_) used[kv.second.slot] = true;
        const auto free = std::find(used.begin(), used.end(), false);
        if (free == used.end()) return;  // (the next walk asks again)
        State s;
        s.line = t.line;
        s.shown = true;
        s.slot = static_cast<std::size_t>(free - used.begin());
        torches_.emplace(t.address, s);
    }
}

std::vector<std::string> Look::TakeNotes() {
    std::lock_guard lock(mutex_);
    std::vector<std::string> out;
    out.swap(notes_);
    return out;
}

bool Look::Idle() {
    std::lock_guard lock(mutex_);
    return torches_.empty();
}

void Look::Note(const State& s, const char* what) {
    if (notes_.size() >= kMaxNotes) return;
    char text[200];
    std::snprintf(text, sizeof text, "sync: flame: %.*s at %.1f %.1f %.1f: %s", static_cast<int>(s.line->name.size()),
                  s.line->name.data(), s.line->place[0], s.line->place[1], s.line->place[2], what);
    notes_.emplace_back(text);
}

bool Look::WriteBlock(CoopPuppet::Guest& guest, std::uint64_t at) {
    static_assert(kTexts.size() == kKeys);
    std::array<std::uint8_t, kBlockSize> clean{};
    for (std::size_t i = 0; i < kTexts.size(); ++i) {
        const std::uint64_t text = at + kTextSize * i;
        std::memcpy(clean.data() + kTextSize * i, kTexts[i], std::strlen(kTexts[i]));
        std::memcpy(clean.data() + kCells + 8 * i, &text, sizeof text);
    }
    return guest.Write(at, clean.data(), clean.size());
}

CoopPuppet::Call Look::Stop(std::uint64_t handle) const {
    CoopPuppet::Call c;
    c.function = main_ + addr::kStop;
    c.x[0] = handle;
    c.x[1] = ~std::uint64_t{0};  // (w1 = -1, as the chemistry's own stop)
    return c;
}

// In the torch's bowl (the header).
std::optional<CoopPuppet::Call> Look::Place(CoopPuppet::Guest& guest, std::uint64_t actor, const State& s,
                                            std::uint64_t handle) const {
    std::array<float, 3> at{};
    std::array<float, 9> turn{1, 0, 0, 0, 1, 0, 0, 0, 1};  // rows
    if (!guest.Read(actor + CoopPuppet::addr::kActorPosition, at.data(), sizeof at)) return std::nullopt;
    if (OwnKeys(*s.line)) {
        if (!guest.Read(actor + CoopPuppet::addr::kActorRotation, turn.data(), sizeof turn)) return std::nullopt;
    }
    for (std::size_t i = 0; i < 3; ++i) at[i] += turn[3 * i + 1] * kBowlCentre;
    at[1] -= kBowlRadius;
    std::array<float, 15> args{};
    for (std::size_t i = 0; i < 3; ++i) {
        for (std::size_t j = 0; j < 3; ++j) args[4 * i + j] = turn[3 * i + j];
        args[4 * i + 3] = at[i];
        args[12 + i] = 1.0f;
    }
    const std::uint64_t to = block_ + kPlaces + kPlaceSize * s.slot;
    if (!guest.Write(to, args.data(), sizeof args)) return std::nullopt;
    CoopPuppet::Call c;
    c.function = main_ + addr::kSetMatrix;
    c.x[0] = handle;
    c.x[1] = to;
    c.x[2] = to + 12 * sizeof(float);
    return c;
}

// For the log: the start gave a handle, but is the flame still there, and at the torch?
void Look::Check(CoopPuppet::Guest& guest, const State& s) {
    const std::uint64_t event = CoopBurnLook::LiveEvent(guest, FlameHandle(s), main_);
    std::array<float, 12> m{};
    if (event == 0 || !guest.Read(event + addr::kEventMatrix, m.data(), sizeof m)) {
        Note(s, "the flame shown for another player ended by itself");
        return;
    }
    char text[80];
    std::snprintf(text, sizeof text, "the flame plays at %.2f %.2f %.2f", m[3], m[7], m[11]);
    Note(s, text);
}

std::optional<CoopPuppet::Call> Look::Play(CoopPuppet::Guest& guest, std::uint64_t actor, Key key,
                                           std::uint64_t handle) {
    // The torch's own effect user, with an asset accessor: without them no call is made (as coop_burn_look.cpp).
    const std::uint64_t parts = Read64(guest, actor + sa::kActorParts);
    const std::uint64_t xlink = parts != 0 ? Read64(guest, parts + sa::kPartsXLink) : 0;
    const std::uint64_t user = xlink != 0 ? Read64(guest, xlink + sa::kXLinkEffectUser) : 0;
    const std::uint64_t resource = user != 0 ? Read64(guest, user + sa::kUserResource) : 0;
    if (resource == 0 || Read64(guest, resource + sa::kResourceAccessor) == 0) return std::nullopt;
    std::array<std::uint8_t, kHandleSize> empty{};  // the ELink half and the SLink half: s8 pool -1, s16 index -1
    empty[0] = empty[2] = empty[3] = empty[8] = empty[0xa] = empty[0xb] = 0xff;
    if (!guest.Write(handle, empty.data(), empty.size())) return std::nullopt;
    CoopPuppet::Call c;
    c.function = main_ + addr::kStart;
    c.x[0] = xlink;
    c.x[1] = block_ + kCells + 8 * static_cast<std::uint64_t>(key);
    c.x[2] = handle;
    c.x[3] = 2;  // the ELink and the SLink key
    return c;
}

std::optional<CoopPuppet::Call> Look::Decide(CoopPuppet::Guest& guest, std::uint64_t actor, State& s,
                                             std::uint64_t now_ms) {
    const bool present = CoopFairy::ActorPresent(guest, actor);
    if (const std::uint64_t handle = std::exchange(s.place, 0); handle != 0 && present) {
        if (auto c = Place(guest, actor, s, handle)) return c;
    }
    const auto burns = present ? CoopTorchFlame::Burns(guest, actor) : std::nullopt;
    const bool dark = burns == std::optional<bool>(false) && !CoopTorchFlame::RoomDrives(guest, actor);
    const bool lit = s.phase == Phase::started || s.phase == Phase::on;
    const bool want = dark && (s.shown || (s.held && lit));
    const bool own_keys = OwnKeys(*s.line);
    switch (s.phase) {
    case Phase::off:
        if (!want) {
            if (!present || !s.shown) s.phase = Phase::done;
            return std::nullopt;
        }
        if (s.gave_up) return std::nullopt;
        if (auto c = Play(guest, actor, own_keys ? kIgnite : kFireStart, ExtraHandle(s))) {
            s.phase = Phase::started;
            s.place = ExtraHandle(s);
            return c;
        }
        s.gave_up = true;
        Note(s, "no effect user to show another player's fire on");
        return std::nullopt;
    case Phase::started:
        if (want) {
            if (auto c = Play(guest, actor, own_keys ? kBurn : kFire, FlameHandle(s))) {
                s.phase = Phase::on;
                started_ = actor;
                s.place = FlameHandle(s);
                s.check_ms = now_ms + kCheckMs;
                return c;
            }
        }
        s.ended = false;
        s.phase = Phase::flame_off;  // (no flame yet: the ignite key's stop alone)
        return Decide(guest, actor, s, now_ms);
    case Phase::on:
        if (want) {
            if (s.check_ms != 0 && now_ms >= s.check_ms) {
                s.check_ms = 0;
                if (!s.gave_up) Check(guest, s);
            }
            return std::nullopt;
        }
        s.ended = dark && !s.held && now_ms <= wanted_ms_ + CoopTorchFlame::kWantMs;
        s.phase = Phase::flame_off;
        return Stop(FlameHandle(s));
    case Phase::flame_off:
        if (s.ended && own_keys) {
            s.phase = Phase::smoke;
            s.smoke_ms = 0;  // asked by the next look
        } else {
            s.phase = s.shown && present ? Phase::off : Phase::done;
        }
        return Stop(ExtraHandle(s));
    case Phase::smoke:
        if (s.smoke_ms == 0) {
            s.smoke_ms = now_ms + kSmokeMs;
            if (auto c = Play(guest, actor, kExtinguish, ExtraHandle(s))) {
                s.place = ExtraHandle(s);
                return c;
            }
            s.phase = Phase::done;
            return std::nullopt;
        }
        if (present && !want && now_ms < s.smoke_ms) return std::nullopt;
        s.phase = want ? Phase::off : Phase::done;  // (lit again: the flame after the smoke's stop)
        return Stop(ExtraHandle(s));
    case Phase::done:
        break;
    }
    return std::nullopt;
}

std::optional<CoopPuppet::Call> Look::Step(CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                           std::uint64_t now_ms) {
    std::lock_guard lock(mutex_);
    if (after_call && asked_malloc_) {
        asked_malloc_ = false;
        if (result == 0 || !WriteBlock(guest, result)) {
            failed_ = true;
            notes_.emplace_back("sync: flame: the game's malloc gave nothing; others' torches we do not hold stay dark");
            return std::nullopt;
        }
        block_ = result;
    }
    if (after_call && started_ != 0) {
        const auto it = torches_.find(started_);
        std::int16_t elink = -1;
        if (it != torches_.end()) {
            State& s = it->second;
            if (guest.Read(FlameHandle(s) + 2, &elink, sizeof elink) && elink != -1) {
                Note(s, "shown for another player (not held: a picture, no fire)");
            } else {
                s.gave_up = true;  // (its handles stay empty: the stops do nothing)
                Note(s, "its flame key gave no effect; left dark");
            }
        }
    }
    started_ = 0;
    if (!after_call) {
        frame_.clear();
        for (auto& [actor, s] : torches_) {
            if (now_ms > wanted_ms_ + CoopTorchFlame::kWantMs) s.shown = s.held = false;
            frame_.push_back(actor);
        }
    }
    if (failed_ || main_ == 0 || frame_.empty()) return std::nullopt;
    if (block_ == 0) {
        if (after_call) return std::nullopt;  // the malloc is asked at the start of a frame only
        asked_malloc_ = true;
        CoopPuppet::Call c = CoopLogicSet::Malloc(main_);
        c.x[0] = kBlockSize;  // (ours is larger than the logic's block)
        return c;
    }
    while (!frame_.empty()) {
        const std::uint64_t actor = frame_.front();
        const auto it = torches_.find(actor);
        if (it != torches_.end()) {
            if (auto c = Decide(guest, actor, it->second, now_ms)) return c;  // looked at again after the call
            if (it->second.phase == Phase::done) torches_.erase(it);
        }
        frame_.pop_front();
    }
    return std::nullopt;
}

Look& TheLook() {
    static Look look;
    return look;
}

}  // namespace CoopTorchLook
