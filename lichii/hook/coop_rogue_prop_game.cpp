// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_rogue_prop_game.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>

#include "coop/protocol/spawn_guard.hpp"

namespace CoopRoguePropGame {

namespace rp = CoopRogueProp;

namespace {

constexpr std::array<std::string_view, 4> kProbed{rp::kTorch, rp::kChestSmall, rp::kChestBig, rp::kPot};
constexpr unsigned kProbeTries = 2;
constexpr std::uint64_t kStandsMs = 3000;      // a made one has settled
constexpr std::uint64_t kTorchFirstMs = 3000;  // /trial props' torch
constexpr std::uint64_t kTorchOnMs = 8000;
constexpr std::uint64_t kTorchOffMs = 4000;
constexpr std::uint64_t kTorchAnswerMs = 2000;
constexpr unsigned kTorchRounds = 2;
constexpr std::uint64_t kOpeningMs = 10'000;
constexpr std::uint64_t kDropMs = 2000;
constexpr float kDropNearM = 3.0f;
constexpr float kLinkNearM = 3.0f;
constexpr float kTestFarM = 15.0f;   // /trial props' pots: this near our Link ...
constexpr float kTestApartM = 1.5f;  // ... and this far from him and each other
constexpr float kFellM = 2.0f;       // settling is less than this

std::string At(const Point& p) {
    char text[64];
    std::snprintf(text, sizeof text, "%.1f %.1f %.1f", p[0], p[1], p[2]);
    return text;
}
std::string Metres(float m) {
    char text[32];
    std::snprintf(text, sizeof text, "%.1f m", m);
    return text;
}
std::string Hex(std::uint64_t v) {
    char text[32];
    std::snprintf(text, sizeof text, "0x%llx", static_cast<unsigned long long>(v));
    return text;
}
float Far(const Point& a, const Point& b) {
    const float dy = a[1] - b[1];
    const float flat = rp::Flat(a, b);
    return std::sqrt(flat * flat + dy * dy);
}
std::string Trimmed(std::string_view text) {
    std::string out;  // lower case, one space between words
    for (const char c : text) {
        if (c == ' ' || c == '\t') {
            if (!out.empty() && out.back() != ' ') out += ' ';
        } else {
            out += c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
        }
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

}  // namespace

// ---- the walk ----

Out Props::Step(const Walk& walk) {
    std::lock_guard lock(mutex_);
    Out out;
    now_ms_ = walk.now_ms;
    session_ = walk.session;
    owner_ = walk.run.owner;
    look_ = {walk.scene, walk.link, walk.floor};
    if (list_.Scene(walk.scene)) {
        no_floor_.clear();
        tested_.clear();  // (its unload took them; a probe cut off begins again)
        doomed_.clear();
        leaving_.clear();
        probe_ = {};
    }
    if (walk.loaded) {
        ++loads_;
        AfterLoad(walk, out);
    }
    const bool ended = std::exchange(run_on_, walk.run.on) && !walk.run.on;
    if (ended) {
        list_.DeleteAll();  // the run ended: nothing of it stays
        works_.clear();
        probe_ = {};
        elites_.clear();
    }
    for (const Prop& p : list_.Bind(walk.live)) {
        doomed_.erase(p.address);  // (a new actor where a deleted one was)
        touches_.erase(p.address);
    }
    list_.Keep(walk.actors, walk.held, walk.now_ms);
    // (alone nobody is told, and nothing waits)
    const auto in_hand = [&walk](std::uint64_t a) {
        return (walk.lifted && walk.lifted(a)) || (walk.last_hit && walk.last_hit(a) == Hit::ours);
    };
    for (const Prop& p : list_.Rested(walk.session ? walk.place : nullptr, in_hand, walk.held, walk.now_ms)) {
        if (walk.session) {
            out.share.push_back({p.address, p.actor, p.kind});
        }
    }
    // A pot that went over the edge (thrown, pushed) never comes back: it would fall for as long as the run lasts.
    if (walk.place && walk.link) {
        std::vector<std::uint64_t> lost;
        for (const Prop& p : list_.All()) {
            if (p.kind != Kind::pot || p.address == 0 || !p.seen || p.deleting) continue;
            const auto at = walk.place(p.address);
            if (at && (*at)[1] < std::min(p.at[1], walk.link->at[1]) - kLostM) {
                lost.push_back(p.key);
                if (rp::Flat(*at, p.at) < kStraightDownM) no_floor_.push_back(p.at);  // (nobody threw it)
                out.lines.push_back("rogue: prop " + p.actor + " fell out of the arena, now at " + At(*at) +
                                    ": taken away");
            }
        }
        for (const std::uint64_t key : lost) list_.Delete(key);
    }
    std::erase_if(look_.floor, [&](const Marker& m) {
        return std::any_of(no_floor_.begin(), no_floor_.end(), [&](const Point& p) {
            return rp::Flat(m.at, p) < kStraightDownM && std::abs(m.at[1] - p[1]) < kStraightDownM;
        });
    });

    // Every shared prop here: the sync's in a session, our own list's in solo.
    standing_ = walk.shared;
    if (!walk.session) {
        for (const Prop& p : list_.All()) {
            if (p.mode == Mode::shared && p.address != 0 && !p.deleting) {
                standing_.push_back({p.address, p.kind, p.actor, p.key, 0, 0,
                                     walk.place ? walk.place(p.address).value_or(p.at) : p.at});
            }
        }
    }
    Touches(walk, out);
    const bool allowed = AllowedLocked();
    if (!allowed) {
        for (const Prop& p : std::vector<Prop>(list_.All())) {
            if (p.mode == Mode::shared && !p.deleting) {
                list_.Delete(p.key);
                out.lines.push_back("rogue: prop " + p.actor + " taken away: a player's game does not know the props");
            }
        }
    }
    // One a leaving maker handed to us is on no list of ours: it goes with ours.
    if (ended || !allowed) {
        for (const Shared& s : walk.shared) {
            if (s.owner == walk.self && list_.At(s.address) == nullptr && !doomed_.contains(s.address)) {
                doom_standing_.push_back(s.address);
            }
        }
    }
    // A host change: the run is ours now, and what stands in the arena should be too.
    if (!std::exchange(was_owner_, walk.run.owner) && walk.run.owner && walk.run.on && walk.session) {
        const auto ours = std::count_if(standing_.begin(), standing_.end(),
                                        [&](const Shared& s) { return s.owner == walk.self; });
        out.lines.push_back("rogue: prop hand-over: the run is ours, " + std::to_string(standing_.size()) +
                            " props stand, " + std::to_string(ours) + " of them ours");
    }

    const std::vector<Event> events = list_.TakeEvents();
    ProbeStep(walk, events, out);
    if (std::exchange(ask_clear_, false)) {
        for (const Tested& t : tested_) list_.Delete(t.key);
        list_.Delete(pickup_key_);
        out.lines.push_back("rogue: prop test cleared");
    }
    if (std::exchange(ask_proof_, false)) {
        ProofStart(walk, out);
    }
    ProofStep(walk, events, out);
    WatchChests(walk, out);
    WatchBreaks(walk, out);

    for (Gone g : walk.gone) {
        if (walk.loaded) continue;  // (it went with the load: nobody broke it)
        if (doomed_.erase(g.address) != 0) {
            g.by = 0;  // our own delete near our Link is nobody's break (the sync cannot tell)
            g.broken = false;
            g.struck = 0;
        } else if (const auto t = touches_.find(g.address); g.struck == 0 && t != touches_.end() && t->second.struck) {
            g.struck = walk.self;
        }
        if (g.struck != 0) {  // (a hit outranks who stood near)
            g.by = g.struck;
            g.broken = true;
        }
        gone_.push_back(g);
        out.lines.push_back("rogue: prop " + g.actor + " of P" + std::to_string(g.maker) + " gone at " + At(g.at) +
                            (g.broken ? ": broken by " + (g.by == 0 ? std::string("nobody known")
                                                                    : "P" + std::to_string(g.by))
                                      : ": not broken") +
                            (g.struck != 0 ? " (own hit)" : ""));
    }
    for (const Event& e : events) {
        if (!e.prop.extra) {
            events_.push_back(e);  // (the probe's and the hand test's are no feature's)
        }
    }

    out.doomed = list_.TakeDeletes(walk.now_ms);
    for (const std::uint64_t a : std::exchange(doom_standing_, {})) {
        if (walk.actors.contains(a)) out.doomed.push_back(a);
    }
    std::erase_if(leaving_, [&](auto& l) {
        auto& [a, left] = l;
        if (!walk.actors.contains(a) || !walk.name || walk.name(a) != left.actor || list_.At(a) != nullptr) return true;
        if (left.asked_ms == 0 || walk.now_ms - left.asked_ms >= rp::List::kDeleteAgainMs) {
            left.asked_ms = std::max<std::uint64_t>(walk.now_ms, 1);
            out.doomed.push_back(a);
        }
        return false;
    });
    if (walk.session) doomed_.insert(out.doomed.begin(), out.doomed.end());
    for (const Prop& p : list_.All()) {
        out.asks.push_back({p.key, p.actor, p.at, p.address != 0});
        if (p.lit && p.address != 0) out.lit.push_back(p.address);
    }
    return out;
}

// fix-trial-props-host-reload-0152: the scene's name stayed, so List::Scene saw nothing, and the list went on with
// addresses of actors long gone: whatever the game had put there since was read as a pot that fell out of the arena.
void Props::AfterLoad(const Walk& walk, Out& out) {
    std::size_t stand = 0;
    const std::size_t went = list_.Loaded([&](const Prop& p) {
        if (!walk.actors.contains(p.address) || !walk.name || walk.name(p.address) != p.actor) return false;
        // Our Link was away with no load (Character Select's swap in the field makes only him again): the sync forgot its
        // ids and the server took the others' copies, as at a load. A shared one is made anew for everyone, as after one.
        if (!walk.session || p.mode != Mode::shared) return true;
        if (p.seen) {  // (one no walk showed yet: the director deletes it with its ask)
            leaving_[p.address] = {p.actor, 0};
            ++stand;
        }
        return false;
    });
    if (went == 0) return;
    out.lines.push_back("rogue: prop: our game loaded " + walk.scene + " again: " + std::to_string(went) +
                        " of ours went with it" +
                        (stand == 0 ? std::string() : ", " + std::to_string(stand) + " still stood: deleted"));
    if (probe_.key != 0 && list_.Find(probe_.key) == nullptr) {  // (the one it was at begins again)
        probe_.key = 0;
        probe_.tries = 0;
        probe_.deleting = false;
    }
    std::erase_if(tested_, [&](const Tested& t) { return list_.Find(t.key) == nullptr; });
    if (list_.Find(pickup_key_) == nullptr) pickup_key_ = 0;
    std::erase_if(doomed_, [&](std::uint64_t a) { return !walk.actors.contains(a); });
    doom_standing_.clear();
    chests_.clear();
    breaks_.clear();
    came_.clear();
}

// Every game's own pots here: did our Link hit it, or throw it? By the game's records, never by who stands near.
void Props::Touches(const Walk& walk, Out& out) {
    for (const Shared& s : standing_) {
        if (s.kind != Kind::pot || s.address == 0) continue;
        Touch& t = touches_[s.address];
        if (t.seen_ms != 0 && walk.now_ms - t.seen_ms > kTouchKeepMs) t = {};
        t.seen_ms = walk.now_ms;
        if (walk.actors.contains(s.address)) {  // (one that dropped out of the walk keeps its last word)
            if (walk.lifted && walk.lifted(s.address)) t.lifted_ms = walk.now_ms;
            const Hit hit = walk.last_hit ? walk.last_hit(s.address) : Hit::none;
            const bool thrown = t.lifted_ms != 0 && walk.now_ms - t.lifted_ms <= kThrownMs;
            t.struck = hit == Hit::ours || (thrown && hit != Hit::other);
            if (const auto life = walk.life ? walk.life(s.address) : std::nullopt) {
                t.fell = *life <= 0 && hit == Hit::itself && !t.struck;
            }
        }
        if (t.struck) out.struck.insert(s.address);
        if (t.fell) out.fell.insert(s.address);
    }
    std::erase_if(touches_, [&](const auto& e) { return walk.now_ms - e.second.seen_ms > kTouchKeepMs; });
}

unsigned Props::Loads() const {
    std::lock_guard lock(mutex_);
    return loads_;
}

bool Props::Struck(std::uint64_t address) const {
    std::lock_guard lock(mutex_);
    const auto it = touches_.find(address);
    return it != touches_.end() && it->second.struck;
}

bool Props::Busy() const {
    std::lock_guard lock(mutex_);
    return !list_.Empty() || !leaving_.empty() || ask_proof_ || ask_clear_ || run_on_;
}

bool Props::KeepsFromSync(std::uint64_t address, std::string_view actor) const {
    std::lock_guard lock(mutex_);
    if (const Prop* p = list_.At(address)) {
        return p->mode == Mode::local || !p->told;  // (a pot still falling: List::Rested)
    }
    return list_.Waits(actor) &&
           std::none_of(standing_.begin(), standing_.end(), [&](const Shared& s) { return s.address == address; });
}

void Props::Reset() {
    std::lock_guard lock(mutex_);
    list_.Reset();
    standing_.clear();
    look_ = {};
    no_floor_.clear();
    doom_standing_.clear();
    doomed_.clear();
    leaving_.clear();
    events_.clear();
    gone_.clear();
    touches_.clear();
    elites_.clear();
    works_.clear();
    probe_ = {};
    tested_.clear();
    chests_.clear();
    breaks_.clear();
    came_.clear();
    run_on_ = false;
}

// ---- the features ----

bool Props::AllowedLocked() const {
    return !session_ || (versions_ && rp::PropsAllowed(*versions_));
}

bool Props::Allowed() const {
    std::lock_guard lock(mutex_);
    return AllowedLocked();
}

rp::Places Props::PlacesLocked() const {
    rp::Places places;
    const auto claim = [&places](const Point& at, Kind kind) {
        if (kind != Kind::pickup) {
            places.Claim({at, rp::kApartM, kind});
        }
    };
    for (const Shared& s : standing_) claim(s.at, s.kind);
    for (const Prop& p : list_.All()) {
        if (!p.deleting) claim(p.at, p.kind);  // (one of standing_'s again: not free, not doubled)
    }
    return places;
}

rp::Places Props::Places() const {
    std::lock_guard lock(mutex_);
    return PlacesLocked();
}

std::uint64_t Props::MakeLocked(Kind kind, Mode mode, std::string_view actor, const Point& at, bool extra) {
    if (mode == Mode::shared && (!AllowedLocked() || !owner_ || (session_ && !run_on_))) {
        return 0;
    }
    if (!extra) {
        const auto works = works_.find(actor);
        if ((works != works_.end() && !works->second) ||
            (kind != Kind::pickup && !PlacesLocked().Free(at)) ||
            (kind == Kind::pot && !rp::OnFloor(at, look_.floor))) {
            return 0;
        }
    }
    return list_.Make(kind, mode, actor, at, now_ms_, extra);
}

std::uint64_t Props::Make(Kind kind, Mode mode, std::string_view actor, const Point& at) {
    std::lock_guard lock(mutex_);
    return MakeLocked(kind, mode, actor, at, false);
}

bool Props::Delete(std::uint64_t key) {
    std::lock_guard lock(mutex_);
    return list_.Delete(key);
}

bool Props::DeleteStanding(std::uint64_t address) {
    std::lock_guard lock(mutex_);
    if (const Prop* p = list_.At(address)) {
        return list_.Delete(p->key);
    }
    if (std::none_of(standing_.begin(), standing_.end(), [&](const Shared& s) { return s.address == address; })) {
        return false;
    }
    doom_standing_.push_back(address);
    return true;
}

bool Props::Light(std::uint64_t key, bool on) {
    std::lock_guard lock(mutex_);
    return list_.Light(key, on);
}

std::optional<Prop> Props::Find(std::uint64_t key) const {
    std::lock_guard lock(mutex_);
    const Prop* p = list_.Find(key);
    return p == nullptr ? std::nullopt : std::optional<Prop>(*p);
}

std::vector<Shared> Props::Standing() const {
    std::lock_guard lock(mutex_);
    return standing_;
}

std::vector<Prop> Props::LocalPickups() const {
    std::lock_guard lock(mutex_);
    std::vector<Prop> out;
    for (const Prop& p : list_.All()) {
        if (p.kind == Kind::pickup && p.mode == Mode::local) out.push_back(p);
    }
    return out;
}

std::optional<bool> Props::Works(std::string_view actor) const {
    std::lock_guard lock(mutex_);
    const auto it = works_.find(actor);
    return it == works_.end() ? std::nullopt : std::optional<bool>(it->second);
}

void Props::Use(Kind kind) {
    std::lock_guard lock(mutex_);
    used_.insert(kind);
}

void Props::SetVersions(std::vector<std::uint8_t> versions) {
    std::lock_guard lock(mutex_);
    versions_ = std::move(versions);
}

namespace {
// The ones of `only` (none: all) out of `from`, in order.
template <typename T, typename KindOf>
std::vector<T> TakeOf(std::vector<T>& from, Kind only, KindOf kind_of) {
    if (only == Kind::none) return std::exchange(from, {});
    std::vector<T> out;
    std::erase_if(from, [&](const T& t) {
        if (kind_of(t) != only) return false;
        out.push_back(t);
        return true;
    });
    return out;
}
}  // namespace

std::vector<Event> Props::TakeEvents(Kind only) {
    std::lock_guard lock(mutex_);
    return TakeOf(events_, only, [](const Event& e) { return e.prop.kind; });
}

std::vector<Gone> Props::TakeGone(Kind only) {
    std::lock_guard lock(mutex_);
    return TakeOf(gone_, only, [](const Gone& g) { return g.kind; });
}

Look Props::LastLook() const {
    std::lock_guard lock(mutex_);
    return look_;
}

void Props::OnEliteDeath(const Point& at, std::uint64_t key, bool champion) {
    std::lock_guard lock(mutex_);
    elites_.push_back({at, key, champion});
}

std::vector<EliteDeath> Props::TakeEliteDeaths() {
    std::lock_guard lock(mutex_);
    return std::exchange(elites_, {});
}

// ---- the arena probe ----

void Props::ProbeStep(const Walk& walk, const std::vector<Event>& events, Out& out) {
    if (!walk.run.on || !walk.run.in_arena || !walk.link) {
        return;
    }
    if (probe_.run_id != walk.run.run_id) {
        probe_ = {};
        probe_.run_id = walk.run.run_id;
        works_.clear();
    }
    if (probe_.next >= kProbed.size()) {
        return;
    }
    const std::string_view actor = kProbed[probe_.next];
    const auto say = [&](bool ok) {
        works_.insert_or_assign(std::string(actor), ok);
        out.lines.push_back("rogue: prop probe " + std::string(actor) + " " + walk.scene + (ok ? " ok" : " refused"));
        const Kind kind = rp::KindOfActor(actor);
        if (!ok && used_.contains(kind)) {
            out.notices.push_back(kind == Kind::torch   ? "This arena has no shrines."
                                  : kind == Kind::chest ? "This arena has no treasure chests."
                                                        : "This arena has no pots.");
        }
    };
    const auto next = [&] {
        ++probe_.next;
        probe_.tries = 0;
        probe_.key = 0;
        probe_.deleting = false;
    };
    if (probe_.key == 0) {
        const auto at = rp::OutOfView(walk.floor, walk.link->at, walk.link->fx, walk.link->fz);
        // (no floor point known yet: behind him)
        Point p = at.value_or(Point{walk.link->at[0] - 6.0f * walk.link->fx, walk.link->at[1],
                                    walk.link->at[2] - 6.0f * walk.link->fz});
        if (rp::KindOfActor(actor) == Kind::pot) p[1] += kDropM;
        ++probe_.tries;
        probe_.key = MakeLocked(rp::KindOfActor(actor), Mode::local, actor, p, true);
        return;
    }
    for (const Event& e : events) {
        if (e.prop.key != probe_.key || e.what == Event::What::bound) {
            continue;
        }
        if (probe_.deleting) {
            next();
        } else if (probe_.tries < kProbeTries) {
            probe_.key = 0;  // (once more: the director may have been full of the wave's enemies)
        } else {
            say(false);
            next();
        }
        return;
    }
    if (const Prop* p = list_.Find(probe_.key); p != nullptr && p->seen && !probe_.deleting) {
        say(true);
        probe_.deleting = true;
        list_.Delete(probe_.key);
    }
}

// ---- /trial props ----

std::optional<std::string> Props::OnChat(std::string_view text) {
    const std::string line = Trimmed(text);
    if (line != "/trial props" && line != "/trial props clear") {
        return std::nullopt;
    }
    std::lock_guard lock(mutex_);
    if (line == "/trial props") {
        ask_proof_ = true;
        return "rogue: props asked (a torch, two chests, 4 pots); /trial props clear takes them away";
    }
    ask_clear_ = true;
    return "rogue: props cleared";
}

void Props::ProofStart(const Walk& walk, Out& out) {
    if (!walk.link) {
        out.lines.push_back("rogue: prop test refused: our Link not read");
        return;
    }
    for (const Tested& t : tested_) list_.Delete(t.key);
    list_.Delete(pickup_key_);
    tested_.clear();
    pickup_tried_ = false;
    pickup_key_ = 0;
    tested_ms_ = walk.now_ms;
    float fx = walk.link->fx, fz = walk.link->fz;
    if (fx == 0.0f && fz == 0.0f) fz = 1.0f;
    const auto spot = [&](float front, float side) {
        const Point& l = walk.link->at;
        return Point{l[0] + front * fx + side * fz, l[1], l[2] + front * fz - side * fx};
    };
    // A pot falls where nothing holds it, so each stands on a floor point the arena knows: the nearest free one to its
    // spot, near our Link but not on him. A torch and a chest stay where they are made.
    std::vector<Point> taken{walk.link->at};
    const auto floor_by = [&](const Point& want) -> std::optional<Point> {
        const Marker* best = nullptr;
        for (const Marker& m : walk.floor) {
            if (rp::Flat(m.at, walk.link->at) <= kTestFarM && std::abs(m.at[1] - walk.link->at[1]) <= rp::kSnapM &&
                std::none_of(taken.begin(), taken.end(),
                             [&](const Point& t) { return rp::Flat(t, m.at) < kTestApartM; }) &&
                (best == nullptr || rp::Flat(m.at, want) < rp::Flat(best->at, want))) {
                best = &m;
            }
        }
        if (best == nullptr) return std::nullopt;
        taken.push_back(best->at);
        return Point{best->at[0], best->at[1] + kDropM, best->at[2]};
    };
    struct Item {
        const char* label;
        Kind kind;
        Mode mode;
        std::string_view actor;
        Point at;
    };
    const std::array<Item, 7> items{{
        {"torch", Kind::torch, Mode::local, rp::kTorch, spot(3.0f, -4.0f)},
        {"small chest", Kind::chest, Mode::shared, rp::kChestSmall, spot(3.0f, 0.0f)},
        {"big chest", Kind::chest, Mode::shared, rp::kChestBig, spot(3.0f, 4.0f)},
        {"pot 1", Kind::pot, Mode::shared, rp::kPot, spot(-3.0f, -3.0f)},
        {"pot 2", Kind::pot, Mode::shared, rp::kPot, spot(-3.0f, -1.0f)},
        {"pot 3", Kind::pot, Mode::shared, rp::kPot, spot(-3.0f, 1.0f)},
        {"pot 4", Kind::pot, Mode::shared, rp::kPot, spot(-3.0f, 3.0f)},
    }};
    const char* why = !AllowedLocked() ? (versions_ ? "a player's game is too old" : "the players' versions are not known")
                      : !owner_        ? "only the run's host makes them"
                                       : "in a session only during a Trial run";
    for (const Item& i : items) {
        if (i.kind != Kind::pot) taken.push_back(i.at);
    }
    for (const Item& i : items) {
        const auto at = i.kind == Kind::pot ? floor_by(i.at) : std::optional<Point>(i.at);
        if (!at) {
            out.lines.push_back("rogue: prop " + std::string(i.label) +
                                " refused: no known floor free near our Link (walk about the arena, then ask again)");
            continue;
        }
        Tested t;
        t.key = MakeLocked(i.kind, i.mode, i.actor, *at, true);
        if (t.key == 0) {
            out.lines.push_back("rogue: prop " + std::string(i.label) + " refused: " + why);
            continue;
        }
        t.label = i.label;
        t.kind = i.kind;
        tested_.push_back(std::move(t));
    }
    out.lines.push_back("rogue: prop test in " + walk.scene + (walk.session ? " (a session)" : " (solo)") +
                        ": by eye: the torch reads from far off, the second screen's chests and pots");
}

void Props::ProofStep(const Walk& walk, const std::vector<Event>& events, Out& out) {
    if (tested_.empty()) {
        return;
    }
    if (walk.now_ms - tested_ms_ >= kProofMs) {
        for (const Tested& t : tested_) list_.Delete(t.key);
        list_.Delete(pickup_key_);
    }
    for (const Event& e : events) {
        const auto t = std::find_if(tested_.begin(), tested_.end(), [&](const Tested& x) { return x.key == e.prop.key; });
        if (t == tested_.end()) {
            continue;
        }
        const std::string head = "rogue: prop " + t->label + " ";
        switch (e.what) {
        case Event::What::bound:
            t->bound_ms = walk.now_ms;
            t->torch_ms = walk.now_ms;
            out.lines.push_back(head + e.prop.actor + " made at " + At(e.prop.at) + " actor=" + Hex(e.prop.address));
            continue;
        case Event::What::refused:
            out.lines.push_back(head + e.prop.actor + " refused: the game made none in " +
                                std::to_string(rp::List::kBindWaitMs / 1000) + " s");
            break;
        case Event::What::deleted:
            out.lines.push_back(head + "gone (our delete)");
            break;
        case Event::What::gone: {
            const Point stood = t->last_at.value_or(e.prop.at);
            const std::string off =
                walk.link ? Metres(Far(walk.link->at, stood)) + " from our Link" : "our Link not read";
            out.lines.push_back(head + (t->kind == Kind::pot ? "broken, it stood " : "left by itself, it stood ") + off);
            if (t->kind == Kind::pot) {
                breaks_.push_back({stood, walk.now_ms, t->last_ms, t->label, false});
            }
            break;
        }
        }
        tested_.erase(t);
    }
    for (Tested& t : tested_) {
        const Prop* p = list_.Find(t.key);
        if (p == nullptr || p->address == 0 || t.bound_ms == 0 || p->deleting) {
            continue;
        }
        const std::string head = "rogue: prop " + t.label + " ";
        if (walk.actors.contains(p->address)) {
            t.last_ms = walk.now_ms;
            if (const auto at = walk.place ? walk.place(p->address) : std::nullopt) t.last_at = at;
        }
        if (!t.said_stands && walk.now_ms - t.bound_ms >= kStandsMs) {
            t.said_stands = true;
            const auto at = walk.place ? walk.place(p->address) : std::nullopt;
            out.lines.push_back(!at ? head + "place not read"
                                : p->at[1] - (*at)[1] > kFellM
                                    ? head + "fell: it is at " + At(*at) + ", " + Metres(p->at[1] - (*at)[1]) +
                                          " under where it was made"
                                    : head + "stands at " + At(*at) + ", " + Metres(Far(*at, p->at)) +
                                          " from where it was made");
        }
        if (t.kind != Kind::torch) {
            continue;
        }
        // Twice: lit for kTorchOnMs, then out for kTorchOffMs; then it goes. What it answered is said once each.
        const std::uint64_t since = walk.now_ms - t.torch_ms;
        const auto burns = walk.burns ? walk.burns(p->address) : std::nullopt;
        const auto to = [&](Torch step) {
            t.torch = step;
            t.torch_ms = walk.now_ms;
        };
        switch (t.torch) {
        case Torch::off:
            if (since < (t.torch_round == 0 ? kTorchFirstMs : kTorchOffMs)) {
                break;
            }
            if (t.torch_round == kTorchRounds) {
                list_.Delete(t.key);
                break;
            }
            ++t.torch_round;
            list_.Light(t.key, true);
            to(Torch::lighting);
            break;
        case Torch::lighting:
            if (burns.value_or(false) || since >= kTorchAnswerMs) {
                out.lines.push_back(head + (burns.value_or(false) ? "lit"
                                            : burns               ? "took no fire"
                                                                  : "has no fire to read"));
                to(Torch::on);
            }
            break;
        case Torch::on:
            if (since >= kTorchOnMs) {
                list_.Light(t.key, false);
                to(Torch::ending);
            }
            break;
        case Torch::ending:
            if (!burns.value_or(true) || since >= kTorchAnswerMs) {
                out.lines.push_back(head + (burns.value_or(true) ? "did not go out" : "out"));
                to(Torch::off);
            }
            break;
        }
    }
}

// Any shared chest in this game, whoever made it: what it and our Link play as it is opened.
void Props::WatchChests(const Walk& walk, Out& out) {
    std::erase_if(chests_, [&](const auto& c) {
        return std::none_of(standing_.begin(), standing_.end(), [&](const Shared& s) { return s.address == c.first; });
    });
    if (!walk.animation) {
        return;
    }
    for (const Shared& s : standing_) {
        if (s.kind != Kind::chest) {
            continue;
        }
        ChestSeen& c = chests_[s.address];
        const std::string head = "rogue: prop chest " + s.actor + " " + Hex(s.address) + " ";
        if (!c.said) {
            c.said = true;
            out.lines.push_back(head + (walk.session && s.maker != walk.self ? "is P" + std::to_string(s.maker) + "'s, here at "
                                                                             : "is ours, here at ") + At(s.at));
        }
        const std::string pose = walk.animation(s.address).value_or("");
        if (pose != c.pose) {
            if (!c.pose.empty()) {
                out.lines.push_back(head + "plays '" + pose + "' after '" + c.pose + "'");
                if (!c.opened && pose.find("Open") != std::string::npos) {
                    c.opened = true;
                    Opening o;
                    o.since_ms = walk.now_ms;
                    o.link_life = walk.life ? walk.life(walk.link_actor) : std::nullopt;
                    o.enemies = walk.enemies;
                    c.opening = std::move(o);
                }
            }
            c.pose = pose;
        }
        if (!c.opening) {
            continue;
        }
        Opening& o = *c.opening;
        const bool near = walk.link && Far(walk.link->at, s.at) <= kLinkNearM;
        if (near) {
            const std::string link = walk.animation(walk.link_actor).value_or("");
            if (link != o.link_last && !link.empty()) {
                o.link_poses += (o.link_poses.empty() ? "" : ", ") + link;
                o.link_last = link;
            }
        }
        const bool over = o.event_seen && !walk.event;
        o.event_seen = o.event_seen || (walk.event && near);
        if (!over && walk.now_ms - o.since_ms < kOpeningMs) {
            continue;
        }
        float most = 0.0f;
        std::size_t here = 0;
        for (const auto& [address, from] : o.enemies) {
            for (const auto& [now_at, to] : walk.enemies) {
                if (now_at == address) {
                    ++here;
                    most = std::max(most, Far(from, to));
                }
            }
        }
        const auto life = walk.life ? walk.life(walk.link_actor) : std::nullopt;
        out.lines.push_back(
            head + "opened: " + (over           ? "our Link's event took "
                                 : o.event_seen ? "our Link's event still on after "
                                                : "no event of our Link's in ") +
            std::to_string(walk.now_ms - o.since_ms) + " ms; our Link played [" + o.link_poses + "], life " +
            (o.link_life ? std::to_string(*o.link_life) : "?") + " to " + (life ? std::to_string(*life) : "?") + "; " +
            std::to_string(here) + " enemies, the farthest moved " + Metres(most));
        c.opening.reset();
    }
}

// NP3: does a made pot roll the game's own drop? NP4: does a pickup of ours stay ours?
void Props::WatchBreaks(const Walk& walk, Out& out) {
    if (tested_.empty() && breaks_.empty()) {
        came_.clear();
        return;
    }
    // When each actor came: a drop that lay there before a pot broke, or that another pot left, is not this pot's.
    std::erase_if(came_, [&](const auto& c) { return !walk.actors.contains(c.first); });
    if (walk.name && walk.place) {
        for (const std::uint64_t a : walk.actors) {
            const auto [it, fresh] = came_.try_emplace(a);
            if (fresh) {
                it->second.since_ms = walk.now_ms;
                it->second.drop = coop::protocol::spawn_guard::IsDropActor(walk.name(a));
                if (it->second.drop) it->second.at = walk.place(a);
            }
        }
    }
    for (auto& [a, c] : came_) {
        if (!c.drop || !c.at) {
            continue;
        }
        if (list_.At(a) != nullptr) {
            c.drop = false;  // our own pickup
            continue;
        }
        Break* of = nullptr;
        for (Break& b : breaks_) {
            if (c.since_ms > b.stood_ms && Far(*c.at, b.at) <= kDropNearM &&
                (of == nullptr || Far(*c.at, b.at) < Far(*c.at, of->at))) {
                of = &b;
            }
        }
        const std::string name = of != nullptr ? walk.name(a) : std::string{};
        if (of == nullptr || list_.Waits(name)) {
            continue;  // (one of ours may be on the walk before it is bound)
        }
        c.drop = false;
        of->found = true;
        out.lines.push_back("rogue: prop " + of->label + ": the game's own drop came: " + name);
    }
    std::erase_if(breaks_, [&](Break& b) {
        if (walk.now_ms - b.since_ms < kDropMs) {
            return false;
        }
        if (!b.found) {
            out.lines.push_back("rogue: prop " + b.label + ": no drop of the game's own in " +
                                std::to_string(kDropMs / 1000) + " s");
        }
        if (!pickup_tried_) {
            pickup_tried_ = true;
            pickup_key_ = MakeLocked(Kind::pickup, Mode::local, "Obj_Heart",
                                     {b.at[0], b.at[1] + kDropM, b.at[2]}, true);
            out.lines.push_back("rogue: prop pickup Obj_Heart of our own made where " + b.label +
                                " stood: a 'drops: sent Obj_Heart' line now means the others were told");
        }
        return true;
    });
}

Props& TheProps() {
    static Props props;
    return props;
}

}  // namespace CoopRoguePropGame
