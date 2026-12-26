// SPDX-License-Identifier: GPL-3.0-or-later
//
// The element band (coop_rogue_fx.h; design-element-fx-0152 phases 2 and 3).
#include "coop_rogue_fx.h"

#include <algorithm>
#include <charconv>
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

constexpr float kSide = 0.81f, kUp = 0.32f;      // the band's half: across the way, and up (its usual tilt)
constexpr float kLeanStep = 1.5707963f / 127.0f;  // radians a step of Flight::lean
constexpr float kMinAcross = 0.35f;               // CHOICE: a blade less across the flight than this says nothing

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
    if (name == "burst") {
        const std::string_view look = Word(text), number = Word(text);
        const auto row = std::find_if(kBursts.begin(), kBursts.end(), [&](const auto& b) { return b.name == look; });
        std::size_t count = 1;
        const auto end = number.data() + number.size();
        const bool whole = number.empty() || std::from_chars(number.data(), end, count).ptr == end;
        if (row != kBursts.end() && whole && count >= 1 && count <= kBurstsAll && Word(text).empty()) {
            return Command{false, Element::storm, static_cast<BurstId>(row - kBursts.begin()), count};
        }
        return Command{true};
    }
    if (Word(text).empty()) {
        for (std::size_t i = 0; i < kLooks.size(); ++i) {
            if (kLooks[i].name == name) return Command{false, static_cast<Element>(i), std::nullopt, 1};
        }
    }
    return Command{true};
}

std::string Usage() {
    std::string names;
    for (const Look& l : kLooks) names += (names.empty() ? "" : "|") + std::string(l.name);
    std::string bursts;
    for (const auto& b : kBursts) bursts += (bursts.empty() ? "" : "|") + std::string(b.name);
    return "rogue (dev): /rogue fx " + names + ": then lock a foe with your sword drawn; /rogue fx burst " + bursts +
           " [1 to " + std::to_string(kBurstsAll) + "]";
}

float Distance(const Vec3& a, const Vec3& b) { return Length({a[0] - b[0], a[1] - b[1], a[2] - b[2]}); }

bool InRange(float metres) { return metres >= kMinRange && metres <= kMaxRange; }

float FlightSeconds(float metres, float speed) {
    return speed > 0.0f ? std::clamp(metres / speed, kMinSeconds, kMaxSeconds) : 0.0f;
}

std::optional<Flight> Between(const Vec3& from, const Vec3& to, float speed) {
    const float metres = Distance(from, to);
    if (!InRange(metres) || speed <= 0.0f) return std::nullopt;  // (a NaN is in no range)
    return Flight{from, to, FlightSeconds(metres, speed)};
}

std::optional<Flight> Plan(const Blade& blade, const Vec3& foe, float speed) {
    const Vec3 along = Unit(blade.along, {0.0f, 0.0f, 1.0f});
    const float d = blade.length * 0.5f;
    return Between({blade.at[0] + along[0] * d, blade.at[1] + along[1] * d, blade.at[2] + along[2] * d}, foe, speed);
}

std::optional<Flight> Ahead(const Blade& blade, const Vec3& facing, float speed) {
    const float flat = std::hypot(facing[0], facing[2]);
    if (!std::isfinite(flat) || flat < 1e-4f) return std::nullopt;
    const Vec3 along = Unit(blade.along, {0.0f, 0.0f, 1.0f});
    const float d = blade.length * 0.5f;
    const Vec3 from{blade.at[0] + along[0] * d, blade.at[1] + along[1] * d, blade.at[2] + along[2] * d};
    return Between(from, {from[0] + kAheadMetres * facing[0] / flat, from[1], from[2] + kAheadMetres * facing[2] / flat},
                   speed);
}

std::uint8_t LeanOf(const Blade& blade, const Flight& f) {
    const Vec3 along = Unit(blade.along, {});
    const float dx = f.to[0] - f.from[0], dz = f.to[2] - f.from[2], flat = std::hypot(dx, dz);
    if (!std::isfinite(flat) || flat < 1e-4f) return 0;
    const float side = (along[0] * dz - along[2] * dx) / flat, up = along[1];  // (the band's own side, AnchorAt)
    if (std::hypot(side, up) < kMinAcross) return 0;
    // A line, not an arrow: the side end is the one that counts.
    const float angle = side < 0.0f ? std::atan2(-up, -side) : std::atan2(up, side);
    return static_cast<std::uint8_t>(std::clamp(128.0f + std::round(angle / kLeanStep), 1.0f, 255.0f));
}

Vec3 AnchorAt(const Flight& f, std::size_t anchor, float flown) {
    const float t = f.seconds > 0.0f ? std::clamp(flown / f.seconds, 0.0f, 1.0f) : 1.0f;
    const float flat = std::max(0.01f, std::hypot(f.to[0] - f.from[0], f.to[2] - f.from[2]));
    const float dx = (f.to[0] - f.from[0]) / flat, dz = (f.to[2] - f.from[2]) / flat;
    const float u = (2.0f * static_cast<float>(anchor) / static_cast<float>(kAnchors - 1) - 1.0f) *
                    (0.46f + 0.54f * std::min(1.0f, 5.0f * t));
    const float angle = (static_cast<float>(f.lean) - 128.0f) * kLeanStep;
    const float side = f.lean == 0 ? kSide : std::hypot(kSide, kUp) * std::cos(angle);
    const float up = f.lean == 0 ? kUp : std::hypot(kSide, kUp) * std::sin(angle);
    Vec3 at{};
    for (std::size_t k = 0; k < 3; ++k) at[k] = f.from[k] + t * (f.to[k] - f.from[k]);
    at[0] += side * u * dz - 0.43f * u * u * dx;
    at[1] += up * u + 0.12f * std::sin(3.14159f * t);
    at[2] -= side * u * dx + 0.43f * u * u * dz;
    return at;
}

float SizeAt(Element e, float seconds) {
    float pulse = 1.0f;
    switch (e) {
    case Element::storm: pulse = std::sin(seconds * 41.0f) + std::sin(seconds * 73.0f) > 0.65f ? 1.6f : 0.55f; break;
    case Element::frost: pulse = 1.0f + 0.16f * std::sin(5.0f * seconds); break;
    case Element::flame: pulse = 1.0f + 0.23f * std::sin(23.0f * seconds); break;
    }
    return LookOf(e).size * (0.9f + 0.1f * pulse);
}

Matrix PlaceMatrix(const Vec3& at, const Vec3& way) {
    const Vec3 z = Unit(way, {0.0f, 0.0f, 1.0f});
    const Vec3 x = Unit(Cross({0.0f, 1.0f, 0.0f}, z), {1.0f, 0.0f, 0.0f});  // (straight up or down: any side)
    const Vec3 y = Cross(z, x);
    return {x[0], x[1], x[2], 0.0f, y[0], y[1], y[2], 0.0f, z[0], z[1], z[2], 0.0f, at[0], at[1], at[2], 1.0f};
}

Matrix UprightMatrix(const Vec3& at, float size, float tall) {
    return {size, 0.0f, 0.0f, 0.0f, 0.0f, size * tall, 0.0f, 0.0f, 0.0f, 0.0f, size, 0.0f, at[0], at[1], at[2], 1.0f};
}

bool Caster::NewSwing(std::uint32_t swings) {
    const auto was = std::exchange(seen_, swings);
    return was && *was != swings;
}

std::optional<std::uint8_t> Caster::Cast(std::uint64_t now_ms) {
    if (last_ms_ && now_ms - *last_ms_ < kGapMs) return std::nullopt;
    last_ms_ = now_ms;
    return ++serial_;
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

void Bands::Throw(std::uint8_t who, Element e, const Flight& flight) {
    std::lock_guard lock(mutex_);
    if (thrown_.size() < kBandsAll) thrown_.push_back({who, e, flight});
}

void Bands::Burst(BurstId id, const Vec3& at, float scale) {
    const bool place = std::all_of(at.begin(), at.end(), [](float v) { return std::isfinite(v); });
    if (static_cast<std::size_t>(id) >= kBursts.size() || !place || !std::isfinite(scale) || scale <= 0.0f) return;
    std::lock_guard lock(mutex_);
    if (asked_.size() < kBurstsAll) asked_.push_back({id, at, scale, {}, 0.0f, false});
}

std::size_t Bands::BurstCount() const {
    std::lock_guard lock(mutex_);
    return shots_.size();
}

bool Bands::Bad() const {
    std::lock_guard lock(mutex_);
    return bad_ >= kBadMax;
}

void Bands::Forget() {
    std::lock_guard lock(mutex_);
    forget_ = true;
    bad_ = 0;
    bursts_bad_ = 0;
    asked_.clear();
}

bool Bands::Busy() const {
    std::lock_guard lock(mutex_);
    return ask_ || start_ || !thrown_.empty() || !bands_.empty() || !asked_.empty() || !shots_.empty() || locked_ != 0 || pending_ != Pending::none;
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

Matrix Bands::MatrixOf(const Band& b, std::size_t anchor) {
    const Vec3 at = AnchorAt(b.flight, anchor, b.flown);
    if (!b.spare) return UprightMatrix(at, SizeAt(b.element, b.flown), LookOf(b.element).tall);
    const Vec3 &p = b.flight.from, &q = b.flight.to;
    return PlaceMatrix(at, {q[0] - p[0], q[1] - p[1], q[2] - p[2]});
}

void Bands::NotMade(const Say& say, Element e, const std::string& why) {
    say("fx: " + std::string(LookOf(e).name) + ": not made: " + why);
    if (++bad_ == kBadMax) say("fx: " + std::to_string(kBadMax) + " in a row not made: no more waves in this scene");
}

// A band's making begins (false: not now, and why is said).
bool Bands::Open(CoopPuppet::Guest& guest, const In& in, const Say& say, Element e, std::uint8_t who,
                 const Flight& flight) {
    std::uint8_t barred = 1;
    if (in.result == 0) {
        NotMade(say, e, "this runtime gives no place for the make's result (Longshot only)");
        return false;
    }
    if (manager_ == 0 || !Read(guest, manager_ + addr::kNoMake, barred)) {
        NotMade(say, e, "no effect manager");
        return false;
    }
    if ((barred & 1) != 0) {
        NotMade(say, e, "the effect manager makes nothing now");
        return false;
    }
    Start s;
    s.band.who = who;
    s.band.element = e;
    s.band.flight = flight;
    s.manager = manager_;
    s.metres = Distance(flight.from, flight.to);
    start_ = s;
    return true;
}

// A new frame: the bands move on, those that must not go on end, a throw or an ask that can be met starts.
void Bands::Begin(CoopPuppet::Guest& guest, const In& in, const Say& say) {
    start_.reset();  // (a start whose call never came back: the frame ended there)
    making_.reset();
    at_ = 0;
    const std::uint64_t step = last_ms_ == 0 || in.now_ms < last_ms_ ? 0 : std::min(in.now_ms - last_ms_, kMaxStepMs);
    last_ms_ = in.now_ms;
    const bool edge = std::exchange(forget_, false) || in.main == 0 || in.link == 0 || in.link != link_;
    link_ = in.link;
    if (in.main != 0) {
        if (const std::uint64_t manager = ManagerAt(guest, in.main); manager != manager_) {
            if (!bands_.empty()) {
                say("fx: " + std::to_string(bands_.size()) + " band(s) forgotten (another effect manager)");
            }
            bands_.clear();
            shots_.clear();
            manager_ = manager;
        }
    }
    for (Band& b : bands_) {
        b.flown += static_cast<float>(step) / 1000.0f;
        for (std::size_t i = 0; i < kAnchors; ++i) {
            if (b.sets[i].set != 0 && !b.over && !Alive(guest, b.sets[i])) {
                b.ended[i] = true;
                b.sets[i] = {};
            }
        }
        b.over = b.over || edge || in.held || b.flown >= b.flight.seconds + kHoldSeconds;
    }
    std::erase_if(shots_, [&](Shot& s) {
        s.age += static_cast<float>(step) / 1000.0f;
        s.over = s.over || edge || in.held || s.age >= BurstOf(s.id).life;
        return in.main != 0 && !Alive(guest, s.set);  // (ended by itself: no call)
    });
    if (in.main == 0 || in.link == 0 || in.held) {
        thrown_.clear();
        asked_.clear();
    }
    if (!asked_.empty() && locked_ == 0) OpenBursts(guest, in, say);
    while (!thrown_.empty()) {
        const Thrown t = thrown_.front();
        thrown_.erase(thrown_.begin());
        if (RoomLocked(t.who) && bad_ < kBadMax && Open(guest, in, say, t.element, t.who, t.flight)) return;
    }
    if (!ask_) return;
    const Element e = ask_->element;
    const auto flight = in.blade && in.foe ? Plan(*in.blade, *in.foe, LookOf(e).speed) : std::nullopt;
    if (in.held || in.main == 0 || in.link == 0 || !flight || !RoomLocked(0)) {
        if (in.now_ms >= ask_->until_ms) {
            say("fx: " + std::string(LookOf(e).name) + ": not made: " +
                (in.main == 0 || in.link == 0 || in.held ? "a load, a menu or an event"
                 : !in.blade                             ? "no drawn sword"
                 : !in.foe                               ? "no locked foe"
                 : !flight ? "the foe is not " + Short(kMinRange) + " to " + Short(kMaxRange) + " m from the sword"
                           : std::string("too many bands")));
            ask_.reset();
        }
        return;  // (waits: the player locks a foe after typing)
    }
    Open(guest, in, say, e, 0, *flight);
    ask_.reset();
}

// The last call's answer.
void Bands::Took(CoopPuppet::Guest& guest, std::uint64_t result, const In& in, const Say& say) {
    const Pending was = std::exchange(pending_, Pending::none);
    if (was == Pending::unlock) {
        locked_ = 0;
        return;
    }
    if (making_) {
        TookBurst(guest, was, result, in, say);
        return;
    }
    if (!start_) return;
    Start& s = *start_;
    switch (was) {
    case Pending::malloc:
        block_ = result;
        if (block_ == 0) {
            NotMade(say, s.band.element, "no memory");
            start_.reset();
        }
        break;
    case Pending::find:
        if (!FoundSet(guest, result, s.file, s.set)) {
            if (!s.band.spare) {
                s.band.spare = true;  // (asked for next)
                break;
            }
            NotMade(say, s.band.element, "no loaded effect file has " + std::string(LookOf(s.band.element).set) + " or " +
                                             std::string(LookOf(s.band.element).spare));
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

// The search for a loaded set of this name (nothing: our memory could not be written).
std::optional<CoopPuppet::Call> Bands::Find(CoopPuppet::Guest& guest, const In& in, std::uint64_t manager,
                                            std::string_view set) {
    std::array<char, kNameMax> text{};
    std::copy_n(set.begin(), std::min(set.size(), text.size() - 1), text.begin());
    const std::array<std::int32_t, 2> none{-1, -1};
    if (!guest.Write(block_ + kName, text.data(), text.size()) || !guest.Write(block_ + kFile, none.data(), sizeof none)) {
        return std::nullopt;
    }
    CoopPuppet::Call c = Make(Pending::find, in.main + addr::kFindSet);
    c.x[1] = manager;
    c.x[2] = block_ + kName;
    c.x[3] = block_ + kFile;
    c.x[4] = block_ + kSet;
    return c;
}

// Its answer; false: no loaded file has the set (both numbers are -1 then).
bool Bands::FoundSet(CoopPuppet::Guest& guest, std::uint64_t result, std::int32_t& file, std::int32_t& set) const {
    if ((result & 1) != 0 && Read(guest, block_ + kFile, file) && Read(guest, block_ + kSet, set) && file >= 0 && set >= 0) {
        return true;
    }
    file = set = -1;
    return false;
}

void Bands::NoBursts(const Say& say, const std::string& why) {
    say("fx: burst: not made: " + why);
    if (++bursts_bad_ == kBadMax) say("fx: " + std::to_string(kBadMax) + " times no burst made: no more in this scene");
}

// The bursts asked since the last frame become this frame's, as far as there is room.
void Bands::OpenBursts(CoopPuppet::Guest& guest, const In& in, const Say& say) {
    std::vector<Shot> shots = std::exchange(asked_, {});
    if (bursts_bad_ >= kBadMax) return;
    // (one that ends this frame still counts: its set is alive until its kill, after these are made)
    const std::size_t room = kBurstsAll - std::min(kBurstsAll, shots_.size());
    if (shots.size() > room) shots.resize(room);
    if (shots.empty()) return;
    std::uint8_t barred = 1;
    if (in.result == 0) {
        NoBursts(say, "this runtime gives no place for the make's result (Longshot only)");
    } else if (manager_ == 0 || !Read(guest, manager_ + addr::kNoMake, barred)) {
        NoBursts(say, "no effect manager");
    } else if ((barred & 1) != 0) {
        NoBursts(say, "the effect manager makes nothing now");
    } else {
        making_.emplace();
        making_->shots = std::move(shots);
        making_->manager = manager_;
    }
}

void Bands::TookBurst(CoopPuppet::Guest& guest, Pending was, std::uint64_t result, const In& in, const Say& say) {
    Making& m = *making_;
    switch (was) {
    case Pending::malloc:
        block_ = result;
        if (block_ == 0) {
            NoBursts(say, "no memory");
            making_.reset();
        }
        break;
    case Pending::find: {
        const BurstId id = m.shots[m.next].id;
        Found& f = m.found[static_cast<std::size_t>(id)];
        if (!FoundSet(guest, result, f.file, f.set)) {
            f.missing = std::exchange(f.spare, true);  // (the spare is asked for next)
            if (f.missing) {
                say("fx: burst " + std::string(BurstOf(id).name) + ": no loaded effect file has " +
                    std::string(BurstOf(id).set) + " or " + std::string(BurstOf(id).spare));
            }
        }
        break;
    }
    case Pending::lock:
        locked_ = m.manager + addr::kMakeMutex;
        break;
    case Pending::make: {
        Shot s = m.shots[m.next++];
        if (Read(guest, in.result, s.set.set) && Read(guest, in.result + 8, s.set.serial) && Alive(guest, s.set)) {
            const auto& row = BurstOf(s.id);
            const std::array<float, 4> colour{row.colour[0], row.colour[1], row.colour[2], row.opacity};
            guest.Write(s.set.set + addr::kColour, colour.data(), sizeof colour);  // (not written: its own colours)
            shots_.push_back(s);
            ++m.made;
            m.placed = false;
        }
        break;
    }
    case Pending::place:
        m.placed = true;
        break;
    default:
        break;
    }
}

// Every look searched first, then all of them made and placed under one hold of the mutex.
std::optional<CoopPuppet::Call> Bands::MakeBursts(CoopPuppet::Guest& guest, const In& in, const Say& say) {
    Making& m = *making_;
    if (block_ == 0) {
        CoopPuppet::Call c = Make(Pending::malloc, in.main + CoopPuppet::addr::kMalloc);
        c.x[0] = kBlockSize;
        return c;
    }
    const auto found = [&]() -> Found& { return m.found[static_cast<std::size_t>(m.shots[m.next].id)]; };
    if (locked_ == 0 && m.made == 0) {
        for (m.next = 0; m.next < m.shots.size(); ++m.next) {
            const Found& f = found();
            if (f.missing || f.file >= 0) continue;
            const auto& row = BurstOf(m.shots[m.next].id);
            if (auto c = Find(guest, in, m.manager, f.spare ? row.spare : row.set)) return c;
            NoBursts(say, "our memory could not be written");
            making_.reset();
            return std::nullopt;
        }
        m.next = 0;
        std::erase_if(m.shots, [&](const Shot& s) { return m.found[static_cast<std::size_t>(s.id)].missing; });
        if (m.shots.empty()) {
            NoBursts(say, "none of their sets is loaded");
            making_.reset();
            return std::nullopt;
        }
        CoopPuppet::Call c = Make(Pending::lock, in.main + addr::kLockMutex);
        c.x[0] = m.manager + addr::kMakeMutex;
        return c;
    }
    if (!m.placed) {
        const Shot& s = shots_.back();
        const auto& row = BurstOf(s.id);
        const Matrix at = UprightMatrix({s.at[0], s.at[1] + row.height * s.scale, s.at[2]}, row.size * s.scale, 1.0f);
        if (guest.Write(block_ + kMatrix, at.data(), sizeof at)) {
            CoopPuppet::Call c = Make(Pending::place, in.main + addr::kPlace);
            c.x[0] = s.set.set;
            c.x[1] = block_ + kMatrix;
            return c;
        }
        shots_.back().over = true;  // (no place: killed below, not left at the world's middle)
        m.placed = true;
    }
    if (m.next < m.shots.size()) {
        const Found& f = found();
        CoopPuppet::Call c = Make(Pending::make, in.main + addr::kMake);
        c.x[0] = m.manager;
        c.x[1] = static_cast<std::uint32_t>(f.file);
        c.x[2] = static_cast<std::uint32_t>(f.set);
        c.x[3] = kGroup;
        return c;
    }
    const std::size_t made = m.made, asked = m.shots.size();
    const std::string_view name = BurstOf(m.shots.front().id).name;
    making_.reset();
    if (made == 0) {
        NoBursts(say, "the manager gave no set");
    } else {
        bursts_bad_ = 0;
        say("fx: burst " + std::string(name) + (asked > 1 ? " and more" : "") + ": " + std::to_string(made) + " of " +
            std::to_string(asked) + " made, " + std::to_string(shots_.size()) + " alive");
    }
    CoopPuppet::Call c = Make(Pending::unlock, in.main + addr::kUnlockMutex);
    c.x[0] = locked_;
    return c;
}

std::optional<CoopPuppet::Call> Bands::EndBursts(CoopPuppet::Guest& guest, const In& in) {
    while (true) {
        const auto s = std::find_if(shots_.begin(), shots_.end(), [](const Shot& x) { return x.over; });
        if (s == shots_.end()) return std::nullopt;
        const Handle h = s->set;
        shots_.erase(s);
        if (!Alive(guest, h)) continue;
        CoopPuppet::Call c = Make(Pending::kill, in.main + addr::kKill);
        c.x[0] = h.set;
        return c;
    }
}

std::optional<CoopPuppet::Call> Bands::StartStep(CoopPuppet::Guest& guest, const In& in, const Say& say) {
    Start& s = *start_;
    const std::string_view set = SetOf(s.band);
    if (block_ == 0) {
        CoopPuppet::Call c = Make(Pending::malloc, in.main + CoopPuppet::addr::kMalloc);
        c.x[0] = kBlockSize;
        return c;
    }
    const auto lost = [&]() -> std::optional<CoopPuppet::Call> {
        NotMade(say, s.band.element, "our memory could not be written");
        start_.reset();
        return std::nullopt;
    };
    if (s.file < 0) {
        if (auto c = Find(guest, in, s.manager, set)) return c;
        return lost();
    }
    if (locked_ == 0 && s.anchor == 0) {
        CoopPuppet::Call c = Make(Pending::lock, in.main + addr::kLockMutex);
        c.x[0] = s.manager + addr::kMakeMutex;
        return c;
    }
    if (locked_ != 0 && !s.placed) {
        const Matrix m = MatrixOf(s.band, s.anchor);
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
    if (made != 0) {
        bad_ = 0;
        bands_.push_back(s.band);
        start_.reset();
    } else {
        const Element e = s.band.element;
        start_.reset();
        NotMade(say, e, "the manager gave no set");
    }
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
        const Matrix m = MatrixOf(b, i);
        if (!guest.Write(block_ + kMatrix, m.data(), sizeof m)) continue;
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
    if (making_) {
        if (auto c = MakeBursts(guest, in, say)) return c;
    }
    if (auto c = EndBursts(guest, in)) return c;
    if (start_) {
        if (auto c = StartStep(guest, in, say)) return c;
    }
    return BandStep(guest, in, say);
}

}  // namespace CoopRogueFx
