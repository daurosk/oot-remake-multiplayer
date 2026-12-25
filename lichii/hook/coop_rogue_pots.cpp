// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_rogue_pots.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <utility>

#include "coop_rogue_waves.h"

namespace CoopRoguePots {

namespace rp = CoopRogueProp;
namespace rg = CoopRoguePropGame;
using rp::Kind;

namespace {

std::uint64_t Mix(std::uint64_t a, std::uint64_t b) {   // (splitmix64's finish over both)
    std::uint64_t z = a ^ (b + 0x9e3779b97f4a7c15ull + (a << 6) + (a >> 2));
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return z ^ (z >> 31);
}
std::uint64_t Decimetres(float v) {
    return static_cast<std::uint64_t>(static_cast<std::int64_t>(std::lround(v * 10.0f)));
}
constexpr std::uint64_t kPlaceSalt = 0x706f7473u;
constexpr std::uint64_t kPowerSalt = 0x706f7772u;

std::string PotName(std::size_t i) { return "rogue: pot " + std::to_string(i + 1); }

}  // namespace

unsigned SetOf(unsigned wave) {
    for (unsigned w = wave; w >= 1; --w) {
        const bool due = w % kRefillEvery == 1;
        const bool waited = w >= 2 && (w - 1) % kRefillEvery == 1 && CoopRogueWaves::BossWave(w - 1);
        if ((due || waited) && !CoopRogueWaves::BossWave(w)) return w;
    }
    return 0;
}

std::vector<Point> PotPlaces(std::uint64_t seed, unsigned set, const Ground& ground, rp::Places taken, std::size_t n) {
    // The markers are the game's own floor; the learned points only where there are too few of them.
    const std::size_t most = std::min(ground.table, ground.floor.size());
    const auto floor = ground.floor.first(most >= 2 * n ? most : ground.floor.size());
    std::vector<std::pair<std::uint64_t, Point>> order;
    order.reserve(floor.size());
    for (const Marker& m : floor) {
        const std::uint64_t where = Mix(Mix(Decimetres(m.at[0]), Decimetres(m.at[1])), Decimetres(m.at[2]));
        order.emplace_back(Mix(Mix(seed ^ kPlaceSalt, set), where), m.at);
    }
    std::sort(order.begin(), order.end());
    std::vector<Point> out;
    for (const auto& [roll, at] : order) {
        if (out.size() >= n) break;
        if (ground.circle && rp::Flat(at, {ground.centre_x, at[1], ground.centre_z}) > kFieldInM) continue;
        const bool near = std::any_of(ground.players.begin(), ground.players.end(),
                                      [&at = at](const Point& p) { return rp::Flat(p, at) < kOffPlayerM; });
        if (near || !taken.Claim({at, rp::kApartM, Kind::pot})) continue;
        out.push_back(at);
    }
    return out;
}

// ---- the powers ----

const char* PowerName(Power p) {
    switch (p) {
    case Power::fairy: return "fairy";
    case Power::flash: return "flash";
    case Power::ember: return "ember";
    case Power::none: break;
    }
    return "none";
}

std::optional<std::size_t> PowerPot(std::uint64_t seed, unsigned set, std::size_t n) {
    if (set <= SetOf(1)) return std::nullopt;
    for (std::size_t i = 0; i < n; ++i) {
        if (Mix(Mix(seed ^ kPowerSalt, set), i + 1) % kPowerOneIn == 0) return i;
    }
    return std::nullopt;
}

Power PowerOf(std::uint64_t seed, unsigned set, bool hurt) {
    if (hurt) return Power::fairy;
    return (Mix(seed ^ kPowerSalt, set) & 1u) != 0 ? Power::flash : Power::ember;
}

// ---- the value ----

std::vector<std::uint8_t> PackBody(const Wire& w) {
    std::vector<std::uint8_t> b;
    b.reserve(kBody);
    const auto u16 = [&b](std::uint16_t v) {
        b.push_back(static_cast<std::uint8_t>(v & 0xffu));
        b.push_back(static_cast<std::uint8_t>(v >> 8));
    };
    u16(w.set);
    b.push_back(w.made);
    u16(w.broken);
    b.push_back(w.powers);
    b.push_back(w.seq);
    for (const Broken& e : w.events) {
        b.insert(b.end(), {e.seq, e.pot, e.by, e.content});
    }
    b.push_back(0);
    return b;
}

std::optional<Wire> UnpackBody(std::span<const std::uint8_t> b) {
    if (b.size() < kBody) return std::nullopt;
    const auto u16 = [&b](std::size_t at) { return static_cast<std::uint16_t>(b[at] | (b[at + 1] << 8)); };
    Wire w;
    w.set = u16(0);
    w.made = b[2];
    w.broken = u16(3);
    w.powers = b[5];
    w.seq = b[6];
    for (std::size_t i = 0; i < kEvents; ++i) {
        const std::size_t at = 7 + 4 * i;
        w.events[i] = {b[at], b[at + 1], b[at + 2], b[at + 3]};
    }
    return w;
}

bool Newer(std::uint8_t seq, std::uint8_t last) {
    if (seq == 0) return false;
    const unsigned ahead = last == 0 ? seq : (255u + seq - last) % 255u;
    return ahead > 0 && ahead < 128;
}

// ---- one game's side ----

void Pots::End() { *this = Pots{}; }

void Pots::OnValue(std::span<const std::uint8_t> body) {
    const auto w = UnpackBody(body);
    if (!w) {   // cleared: an older game is in, or the owner's run is over
        wire_ = {};
        heard_any_ = false;
        return;
    }
    if (heard_any_) {
        std::vector<Broken> news;
        for (const Broken& e : w->events) {
            if (Newer(e.seq, wire_.seq)) news.push_back(e);
        }
        std::sort(news.begin(), news.end(),
                  [](const Broken& a, const Broken& b) { return a.seq != b.seq && Newer(b.seq, a.seq); });
        heard_.insert(heard_.end(), news.begin(), news.end());
    }
    heard_any_ = true;   // (what the first value tells happened before we came)
    wire_ = *w;
}

std::vector<std::string> Pots::Step(rg::Props& props, const Frame& f) {
    std::vector<std::string> lines;
    props.Use(Kind::pot);
    const unsigned loads = props.Loads();
    if (loads_ && *loads_ != loads) loaded_ms_ = f.now_ms;
    loads_ = loads;
    const auto shared = props.Standing();
    std::vector<rg::Shared> standing;
    std::copy_if(shared.begin(), shared.end(), std::back_inserter(standing),
                 [](const rg::Shared& s) { return s.kind == Kind::pot; });
    if (f.owner) {
        heard_.clear();
        heard_any_ = false;
        Own(props, standing, f, lines);
    } else {
        slots_.clear();
        untold_.clear();
        (void)props.TakeEvents(Kind::pot);
        (void)props.TakeGone(Kind::pot);
        for (const Broken& e : std::exchange(heard_, {})) {
            const bool ours = e.by == f.self && f.self != 0;
            const auto what = static_cast<Power>(e.content);
            const bool power = what == Power::fairy || what == Power::flash || what == Power::ember;
            if (ours) ++by_me_;
            if (!power) continue;
            if (ours) ++powers_me_;
            gifts_.push_back({what, e.by, ours});
            lines.push_back(std::string("rogue: power drop ") + PowerName(what) + " by P" + std::to_string(e.by));
        }
    }
    return lines;
}

void Pots::Own(rg::Props& props, const std::vector<rg::Shared>& standing, const Frame& f,
               std::vector<std::string>& lines) {
    if (slots_.empty()) slots_.resize(f.circle ? kPotsField : kPotsRoom);
    if (std::exchange(adopt_, false)) Adopt(props, standing);

    for (const rg::Event& e : props.TakeEvents(Kind::pot)) {
        const auto it = std::find_if(slots_.begin(), slots_.end(),
                                     [&e](const Slot& s) { return s.key != 0 && s.key == e.prop.key; });
        if (it == slots_.end()) continue;
        switch (e.what) {
        case rg::Event::What::bound:
            it->is = Is::stands;
            it->address = e.prop.address;
            it->bound_ms = f.now_ms;
            break;
        case rg::Event::What::refused:   // (the director was full of the wave's enemies, or the place is no good)
            ++shuffle_;
            [[fallthrough]];
        case rg::Event::What::deleted:   // (an older game came in: made again once it left)
            *it = Slot{.is = Is::wanted, .remakes = it->remakes};
            break;
        case rg::Event::What::gone:
            if (!f.session) {
                Settle(static_cast<std::size_t>(it - slots_.begin()), f.self, true, props.Struck(e.prop.address), f, lines);
            } else {
                it->is = Is::left;
                it->left_ms = f.now_ms;
            }
            break;
        }
    }
    for (const rg::Gone& g : props.TakeGone(Kind::pot)) {
        const auto it = std::find_if(slots_.begin(), slots_.end(),
                                     [&g](const Slot& s) { return s.address != 0 && s.address == g.address; });
        if (it != slots_.end()) {
            const auto prop = props.Find(it->key);
            if (prop && prop->deleting) continue;   // (our own delete: the helper's event says so)
            Settle(static_cast<std::size_t>(it - slots_.begin()), g.by, g.broken && g.by != 0, g.struck != 0, f, lines);
        }
    }
    for (std::size_t i = 0; i < slots_.size(); ++i) {
        Slot& s = slots_[i];
        if (s.is == Is::left) {
            if (f.now_ms - s.left_ms < kWordMs) continue;
            if (loaded_ms_ != 0 && s.left_ms <= loaded_ms_ + kWordMs) {
                s = Slot{.is = Is::wanted, .remakes = s.remakes};   // (it went with the load: nobody broke it)
            } else {
                Settle(i, 0, false, false, f, lines);
            }
        } else if (s.key != 0 && !props.Find(s.key)) {
            s = Slot{.is = Is::wanted, .remakes = s.remakes};   // (the arena was loaded again: nobody broke it)
        } else if (s.is == Is::stands && s.key == 0 &&
                   std::none_of(standing.begin(), standing.end(),
                                [&s](const rg::Shared& x) { return x.address == s.address; })) {
            s.is = Is::left;   // (one handed to us has no event of the helper's list)
            s.left_ms = f.now_ms;
        }
    }
    if (f.run.state == CoopRogue::RunState::waves && !CoopRogueWaves::BossWave(f.run.wave)) {
        Refill(f, lines);
        Place(props, f);
    }
    Tell(f.now_ms);
}

// A host change: the pots in our arena take the places of the unbroken ones, whichever was which.
void Pots::Adopt(rg::Props& props, const std::vector<rg::Shared>& standing) {
    auto next = standing.begin();
    for (std::size_t i = 0; i < slots_.size(); ++i) {
        const bool broken = ((wire_.broken >> i) & 1u) != 0;
        if (broken) continue;
        if (next != standing.end()) {
            slots_[i] = Slot{.is = Is::stands, .address = next->address};
            ++next;
        } else if (wire_.set != 0) {
            slots_[i] = Slot{.is = Is::wanted};
        }
    }
    for (; next != standing.end(); ++next) props.DeleteStanding(next->address);
}

void Pots::Refill(const Frame& f, std::vector<std::string>& lines) {
    const unsigned set = SetOf(f.run.wave);
    if (set == 0 || set == wire_.set) return;
    wire_.set = static_cast<std::uint16_t>(set);
    wire_.made = static_cast<std::uint8_t>(slots_.size());
    wire_.powers = PowerPot(f.run.seed, set, slots_.size()) ? 1 : 0;
    std::size_t asked = 0;
    for (std::size_t i = 0; i < slots_.size(); ++i) {
        Slot& s = slots_[i];
        if (s.is == Is::left) {
            s.again = true;
            continue;
        }
        if (s.is == Is::gone || s.is == Is::wanted) {
            s = Slot{.is = Is::wanted};
            ++asked;
        }
        s.remakes = 0;
        wire_.broken = static_cast<std::uint16_t>(wire_.broken & ~(1u << i));
    }
    place_ms_ = 0;
    lines.push_back("rogue: pots " + std::to_string(slots_.size()) + " wave " + std::to_string(f.run.wave) + ": " +
                    std::to_string(asked) + " to make");
}

void Pots::Place(rg::Props& props, const Frame& f) {
    const auto wanted = static_cast<std::size_t>(
        std::count_if(slots_.begin(), slots_.end(), [](const Slot& s) { return s.is == Is::wanted; }));
    if (wanted == 0 || !f.in_arena || !f.props || !props.Works(rp::kPot).value_or(false) ||
        (place_ms_ != 0 && f.now_ms - place_ms_ < kPlaceEveryMs)) {
        return;
    }
    const rg::Look look = props.LastLook();
    if (!look.link) return;
    place_ms_ = f.now_ms;
    std::vector<Point> players = f.mates;
    players.push_back(look.link->at);
    const Ground ground{.floor = look.floor, .table = f.table, .players = players, .centre_x = f.centre_x,
                        .centre_z = f.centre_z, .circle = f.circle};
    const auto places = PotPlaces(f.run.seed + shuffle_, wire_.set, ground, props.Places(), wanted);
    auto at = places.begin();
    for (Slot& s : slots_) {
        if (at == places.end()) break;
        if (s.is != Is::wanted) continue;
        const std::uint64_t key = props.Make(Kind::pot, rp::Mode::shared, rp::kPot,
                                             {(*at)[0], (*at)[1] + rg::Props::kDropM, (*at)[2]});
        ++at;
        if (key == 0) continue;
        s.key = key;
        s.is = Is::asked;
    }
}

void Pots::Settle(std::size_t i, std::uint8_t by, bool known, bool hit, const Frame& f,
                  std::vector<std::string>& lines) {
    Slot& s = slots_[i];
    // Gone before it had settled: it broke by itself as it landed, whoever the sync names (the one who stood near).
    const std::uint64_t stood = (s.is == Is::left ? s.left_ms : f.now_ms) - s.bound_ms;
    // (a player's own hit on one just made is a break like any other)
    if (!hit && s.bound_ms != 0 && stood < kSettleMs && s.remakes < kRemakes) {
        lines.push_back(PotName(i) + " broke by itself " + std::to_string(stood) + " ms after it was made: made again");
        s = Slot{.is = Is::wanted, .remakes = s.remakes + 1};
        ++shuffle_;
        return;
    }
    known = known && (hit || s.bound_ms == 0 || stood >= kSettleMs);
    // (one that a refill found gone was of the set before)
    const bool holds = !s.again && wire_.powers != 0 && PowerPot(f.run.seed, wire_.set, slots_.size()) == i;
    if (s.again) {
        s = Slot{.is = Is::wanted};
    } else {
        s = Slot{};
        wire_.broken = static_cast<std::uint16_t>(wire_.broken | (1u << i));
    }
    lines.push_back(PotName(i) + (!known ? " gone, nobody known broke it"
                                         : " broken by " + (by == 0 ? std::string("our Link") : "P" + std::to_string(by))));
    if (holds && !(known && hit)) lines.push_back(PotName(i) + " held a power: no player's hit broke it, so it is lost");
    if (holds) wire_.powers = 0;
    if (!known) return;
    const bool ours = by == f.self;
    const Power what = holds && hit ? PowerOf(f.run.seed, wire_.set, f.hurt) : Power::none;
    if (ours) ++by_me_;
    if (what != Power::none) {
        if (ours) ++powers_me_;
        gifts_.push_back({what, by, ours});
        lines.push_back(std::string("rogue: power drop ") + PowerName(what) + " by " +
                        (by == 0 ? std::string("our Link") : "P" + std::to_string(by)));
    }
    // (our own break is news to the others only with a power in it)
    if (!ours || (what != Power::none && f.session)) {
        untold_.push_back({0, static_cast<std::uint8_t>(i), by, static_cast<std::uint8_t>(what)});
    }
}

// The events into the value, oldest out first, none before every game had time to read it.
void Pots::Tell(std::uint64_t now) {
    while (!untold_.empty()) {
        const auto oldest = static_cast<std::size_t>(
            std::min_element(told_ms_.begin(), told_ms_.end()) - told_ms_.begin());
        if (wire_.events[oldest].seq != 0 && now - told_ms_[oldest] < kEventMs) return;
        Broken e = untold_.front();
        untold_.pop_front();
        wire_.seq = wire_.seq == 255 ? std::uint8_t{1} : static_cast<std::uint8_t>(wire_.seq + 1);
        e.seq = wire_.seq;
        wire_.events[oldest] = e;
        told_ms_[oldest] = now;
    }
}

}  // namespace CoopRoguePots
