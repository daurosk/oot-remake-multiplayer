// SPDX-License-Identifier: GPL-3.0-or-later
//
// The element band (coop_rogue_fx.h; design-element-fx-0152 phase 2).
#include "coop_rogue_fx.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <utility>

#include "coop_puppet.h"

namespace CoopRogueFx {
namespace {

template <typename T>
bool Read(CoopPuppet::Guest& guest, std::uint64_t at, T& out) {
    return at != 0 && guest.Read(at, &out, sizeof out);
}

std::string Short(float v) {
    std::array<char, 32> b{};
    std::snprintf(b.data(), b.size(), "%.1f", static_cast<double>(v));
    return b.data();
}

std::string Ms(float seconds) { return std::to_string(static_cast<int>(std::lround(seconds * 1000.0f))) + " ms"; }

float Length(const Vec3& v) { return std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); }

Vec3 Cross(const Vec3& a, const Vec3& b) {
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}

Vec3 Unit(const Vec3& v, const Vec3& otherwise) {
    const float n = Length(v);
    if (!std::isfinite(n) || n < 1e-4f) return otherwise;
    return {v[0] / n, v[1] / n, v[2] / n};
}

std::string_view Word(std::string_view& text) {
    const std::size_t from = std::min(text.find_first_not_of(' '), text.size());
    text.remove_prefix(from);
    const std::string_view word = text.substr(0, text.find(' '));
    text.remove_prefix(word.size());
    return word;
}

std::uint64_t ManagerAt(CoopPuppet::Guest& guest, std::uint64_t main) {
    std::uint64_t system = 0, manager = 0;
    if (main == 0 || !Read(guest, main + addr::kFxSystem, system) || system == 0 ||
        !Read(guest, system + addr::kFxManager, manager)) {
        return 0;
    }
    return manager;
}

}  // namespace

std::optional<Command> ParseCommand(std::string_view text) {
    if (Word(text) != "/rogue" || Word(text) != "fx") return std::nullopt;
    const std::string_view name = Word(text);
    if (Word(text).empty()) {
        for (std::size_t i = 0; i < kLooks.size(); ++i) {
            if (kLooks[i].name == name) return Command{false, static_cast<Element>(i)};
        }
    }
    return Command{true, Element::storm};
}

std::string Usage() {
    std::string names;
    for (const Look& l : kLooks) names += (names.empty() ? "" : "|") + std::string(l.name);
    return "rogue (dev): /rogue fx " + names + ": then lock a foe with your sword drawn";
}

float Distance(const Vec3& a, const Vec3& b) { return Length({a[0] - b[0], a[1] - b[1], a[2] - b[2]}); }

bool InRange(float metres) { return metres >= kMinRange && metres <= kMaxRange; }

float FlightSeconds(float metres, float speed) { return speed > 0.0f ? std::min(metres / speed, kMaxSeconds) : 0.0f; }

std::optional<Flight> Plan(const Blade& blade, const Vec3& foe, float speed) {
    const Vec3 along = Unit(blade.along, {0.0f, 0.0f, 1.0f});
    const auto on = [&](float share) {
        const float d = blade.length * share;
        return Vec3{blade.at[0] + along[0] * d, blade.at[1] + along[1] * d, blade.at[2] + along[2] * d};
    };
    const Vec3 middle = on(0.5f);
    const float metres = Distance(middle, foe);
    if (!InRange(metres) || speed <= 0.0f) return std::nullopt;  // (a NaN is in no range)
    Flight f;
    for (std::size_t i = 0; i < kAnchors; ++i) f.from[i] = on(kShares[i]);
    f.travel = {foe[0] - middle[0], foe[1] - middle[1], foe[2] - middle[2]};
    f.seconds = FlightSeconds(metres, speed);
    return f;
}

Vec3 AnchorAt(const Flight& f, std::size_t anchor, float flown) {
    const float t = f.seconds > 0.0f ? std::clamp(flown / f.seconds, 0.0f, 1.0f) : 1.0f;
    const Vec3& a = f.from[anchor];
    return {a[0] + f.travel[0] * t, a[1] + f.travel[1] * t, a[2] + f.travel[2] * t};
}

Matrix PlaceMatrix(const Vec3& at, const Vec3& way) {
    const Vec3 z = Unit(way, {0.0f, 0.0f, 1.0f});
    const Vec3 x = Unit(Cross({0.0f, 1.0f, 0.0f}, z), {1.0f, 0.0f, 0.0f});  // (straight up or down: any side)
    const Vec3 y = Cross(z, x);
    return {x[0], x[1], x[2], 0.0f, y[0], y[1], y[2], 0.0f, z[0], z[1], z[2], 0.0f, at[0], at[1], at[2], 1.0f};
}

bool Alive(CoopPuppet::Guest& guest, const Handle& h) {
    std::uint8_t on = 0, killed = 1;
    std::uint32_t serial = 0;
    return h.set != 0 && Read(guest, h.set + addr::kSetOn, on) && on != 0 &&
           Read(guest, h.set + addr::kSetKilled, killed) && killed == 0 &&
           Read(guest, h.set + addr::kSetSerial, serial) && serial == h.serial;
}

void Bands::Ask(Element e, std::uint64_t now_ms) {
    std::lock_guard lock(mutex_);
    ask_ = Wish{e, now_ms + kAskMs};
}

void Bands::Forget() {
    std::lock_guard lock(mutex_);
    forget_ = true;
}

bool Bands::Busy() const {
    std::lock_guard lock(mutex_);
    return ask_ || start_ || !bands_.empty() || locked_ != 0 || pending_ != Pending::none;
}

bool Bands::Asked() const {
    std::lock_guard lock(mutex_);
    return ask_.has_value();
}

std::size_t Bands::Count() const {
    std::lock_guard lock(mutex_);
    return bands_.size();
}

bool Bands::Room(std::uint8_t who) const {
    std::lock_guard lock(mutex_);
    return RoomLocked(who);
}

bool Bands::RoomLocked(std::uint8_t who) const {
    const auto own = std::count_if(bands_.begin(), bands_.end(), [&](const Band& b) { return b.who == who; });
    return static_cast<std::size_t>(own) < kBandsEach && bands_.size() < kBandsAll;
}

CoopPuppet::Call Bands::Make(Pending p, std::uint64_t function) {
    pending_ = p;
    CoopPuppet::Call c;
    c.function = function;
    return c;
}

// A new frame: what is no longer ours is forgotten, the bands move on, an ask that can be met starts.
void Bands::Begin(CoopPuppet::Guest& guest, const In& in, const Say& say) {
    start_.reset();  // (a start whose call never came back: the frame ended there)
    at_ = 0;
    const std::uint64_t manager = ManagerAt(guest, in.main);
    if (std::exchange(forget_, false) || in.link == 0 || in.link != link_ || manager != manager_) {
        if (!bands_.empty()) {
            say("fx: " + std::to_string(bands_.size()) + " band(s) forgotten (a scene change, a load or another Link)");
        }
        bands_.clear();
        link_ = in.link;
        manager_ = manager;
    }
    const std::uint64_t step = in.held || last_ms_ == 0 || in.now_ms < last_ms_
                                   ? 0
                                   : std::min(in.now_ms - last_ms_, kMaxStepMs);
    last_ms_ = in.now_ms;
    for (Band& b : bands_) {
        b.flown += static_cast<float>(step) / 1000.0f;
        for (std::size_t i = 0; i < kAnchors; ++i) {
            if (b.sets[i].set != 0 && !b.over && !Alive(guest, b.sets[i])) {
                b.ended[i] = true;
                b.sets[i] = {};
            }
        }
        b.over = b.over || b.flown >= b.flight.seconds;
    }
    if (!ask_) return;
    const Element e = ask_->element;
    const std::string name(LookOf(e).name);
    const auto refuse = [&](const std::string& why) {
        say("fx: " + name + ": not made: " + why);
        ask_.reset();
    };
    if (in.main != 0 && in.link != 0 && in.result == 0) {
        return refuse("this runtime gives no place for the make's result (Longshot only)");
    }
    const auto flight = in.blade && in.foe ? Plan(*in.blade, *in.foe, LookOf(e).speed) : std::nullopt;
    if (in.held || in.link == 0 || !flight || !RoomLocked(0)) {
        if (in.now_ms >= ask_->until_ms) {
            refuse(in.link == 0 || in.held ? "a load, a menu or an event"
                   : !in.blade             ? "no drawn sword"
                   : !in.foe               ? "no locked foe"
                   : !flight ? "the foe is not " + Short(kMinRange) + " to " + Short(kMaxRange) + " m from the sword"
                             : "too many bands");
        }
        return;  // (waits: the player locks a foe after typing)
    }
    std::uint8_t barred = 1;
    if (manager == 0 || !Read(guest, manager + addr::kNoMake, barred)) return refuse("no effect manager");
    if ((barred & 1) != 0) return refuse("the effect manager makes nothing now");
    Start s;
    s.band.element = e;
    s.band.flight = *flight;
    s.manager = manager;
    s.metres = Length(flight->travel);
    start_ = s;
    ask_.reset();
}

// The last call's answer.
void Bands::Took(CoopPuppet::Guest& guest, std::uint64_t result, const In& in, const Say& say) {
    const Pending was = std::exchange(pending_, Pending::none);
    if (was == Pending::unlock) {
        locked_ = 0;
        return;
    }
    if (!start_) return;
    Start& s = *start_;
    const std::string name(LookOf(s.band.element).name);
    switch (was) {
    case Pending::malloc:
        block_ = result;
        if (block_ == 0) {
            say("fx: " + name + ": not made: no memory");
            start_.reset();
        }
        break;
    case Pending::find:
        if ((result & 1) == 0 || !Read(guest, block_ + kFile, s.file) || !Read(guest, block_ + kSet, s.set) ||
            s.file < 0 || s.set < 0) {
            say("fx: " + name + ": not made: no loaded effect file has " + std::string(LookOf(s.band.element).set));
            start_.reset();
        }
        break;
    case Pending::lock:
        locked_ = s.manager + addr::kMakeMutex;
        break;
    case Pending::make: {
        Handle h;
        if (Read(guest, in.result, h.set) && Read(guest, in.result + 8, h.serial) && Alive(guest, h)) {
            s.band.sets[s.anchor] = h;
            s.placed = false;
        } else {
            ++s.anchor;
        }
        break;
    }
    case Pending::place:
        s.placed = true;
        ++s.anchor;
        break;
    default:
        break;
    }
}

std::optional<CoopPuppet::Call> Bands::StartStep(CoopPuppet::Guest& guest, const In& in, const Say& say) {
    Start& s = *start_;
    const std::string_view set = LookOf(s.band.element).set;
    if (block_ == 0) {
        CoopPuppet::Call c = Make(Pending::malloc, in.main + CoopPuppet::addr::kMalloc);
        c.x[0] = kBlockSize;
        return c;
    }
    const auto lost = [&]() -> std::optional<CoopPuppet::Call> {
        say("fx: " + std::string(LookOf(s.band.element).name) + ": not made: our memory could not be written");
        start_.reset();
        return std::nullopt;
    };
    if (s.file < 0) {
        std::array<char, kNameMax> text{};
        std::copy_n(set.begin(), std::min(set.size(), text.size() - 1), text.begin());
        const std::array<std::int32_t, 2> none{-1, -1};
        if (!guest.Write(block_ + kName, text.data(), text.size()) || !guest.Write(block_ + kFile, none.data(), sizeof none)) {
            return lost();
        }
        CoopPuppet::Call c = Make(Pending::find, in.main + addr::kFindSet);
        c.x[1] = s.manager;
        c.x[2] = block_ + kName;
        c.x[3] = block_ + kFile;
        c.x[4] = block_ + kSet;
        return c;
    }
    if (locked_ == 0 && s.anchor == 0) {
        CoopPuppet::Call c = Make(Pending::lock, in.main + addr::kLockMutex);
        c.x[0] = s.manager + addr::kMakeMutex;
        return c;
    }
    if (locked_ != 0 && !s.placed) {
        const Matrix m = PlaceMatrix(s.band.flight.from[s.anchor], s.band.flight.travel);
        if (guest.Write(block_ + kMatrix, m.data(), sizeof m)) {
            CoopPuppet::Call c = Make(Pending::place, in.main + addr::kPlace);
            c.x[0] = s.band.sets[s.anchor].set;
            c.x[1] = block_ + kMatrix;
            return c;
        }
        s.placed = true;
        ++s.anchor;
    }
    if (locked_ != 0 && s.anchor < kAnchors) {
        CoopPuppet::Call c = Make(Pending::make, in.main + addr::kMake);
        c.x[0] = s.manager;
        c.x[1] = static_cast<std::uint32_t>(s.file);
        c.x[2] = static_cast<std::uint32_t>(s.set);
        c.x[3] = kGroup;
        return c;
    }
    if (locked_ != 0) {
        CoopPuppet::Call c = Make(Pending::unlock, in.main + addr::kUnlockMutex);
        c.x[0] = locked_;
        return c;
    }
    const auto made = std::count_if(s.band.sets.begin(), s.band.sets.end(), [](const Handle& h) { return h.set != 0; });
    say("fx: " + std::string(LookOf(s.band.element).name) + ": " + std::to_string(made) + " of " +
        std::to_string(kAnchors) + " made (" + std::string(set) + ", file " + std::to_string(s.file) + " set " +
        std::to_string(s.set) + "), " + Short(s.metres) + " m in " + Ms(s.band.flight.seconds));
    if (made != 0) bands_.push_back(s.band);
    start_.reset();
    return std::nullopt;
}

std::optional<CoopPuppet::Call> Bands::BandStep(CoopPuppet::Guest& guest, const In& in, const Say& say) {
    for (; at_ < bands_.size() * kAnchors; ++at_) {
        Band& b = bands_[at_ / kAnchors];
        const std::size_t i = at_ % kAnchors;
        if (!Alive(guest, b.sets[i])) continue;
        if (b.over) {
            CoopPuppet::Call c = Make(Pending::fade, in.main + addr::kFade);
            c.x[0] = b.sets[i].set;
            ++at_;
            return c;
        }
        const Matrix m = PlaceMatrix(AnchorAt(b.flight, i, b.flown), b.flight.travel);
        if (in.held || !guest.Write(block_ + kMatrix, m.data(), sizeof m)) continue;
        CoopPuppet::Call c = Make(Pending::move, in.main + addr::kPlace);
        c.x[0] = b.sets[i].set;
        c.x[1] = block_ + kMatrix;
        ++at_;
        return c;
    }
    std::erase_if(bands_, [&](const Band& b) {
        if (!b.over) return false;
        const auto ended = std::count(b.ended.begin(), b.ended.end(), true);
        const auto faded = std::count_if(b.sets.begin(), b.sets.end(), [](const Handle& h) { return h.set != 0; });
        say("fx: " + std::string(LookOf(b.element).name) + ": over after " + Ms(b.flown) + ": " +
            std::to_string(ended) + " ended by themselves in flight, " + std::to_string(faded) + " faded");
        return true;
    });
    at_ = bands_.size() * kAnchors;
    return std::nullopt;
}

std::optional<CoopPuppet::Call> Bands::Next(CoopPuppet::Guest& guest, bool after_call, std::uint64_t result, const In& in,
                                            const Say& say) {
    std::lock_guard lock(mutex_);
    if (after_call) {
        Took(guest, result, in, say);
    } else {
        pending_ = Pending::none;
        Begin(guest, in, say);
        if (locked_ != 0 && in.main != 0) {
            // A call of the last start could not be made, so its frame ended with the mutex ours: given back first.
            start_.reset();
            CoopPuppet::Call c = Make(Pending::unlock, in.main + addr::kUnlockMutex);
            c.x[0] = locked_;
            return c;
        }
    }
    if (in.main == 0) return std::nullopt;
    if (start_) {
        if (auto c = StartStep(guest, in, say)) return c;
    }
    return BandStep(guest, in, say);
}

}  // namespace CoopRogueFx
