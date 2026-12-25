// SPDX-License-Identifier: GPL-3.0-or-later
// design-enemy-copy-awake-0145 phase 1: the hold rule; phase 2: the far-skip table (coop_copy_awake.h).
#include "coop_copy_awake.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace CoopCopyAwake {

std::string_view WhyName(Why why) {
    switch (why) {
    case Why::none: return "candidate";
    case Why::fight_over: return "fight over";
    case Why::out_of_view: return "out of view";
    case Why::far: return "far";
    case Why::owner_rests: return "owner rests";
    case Why::other_reason: return "asleep for another reason";
    case Why::not_alive: return "not alive";
    case Why::asleep: return "asleep";
    case Why::refused: return "event";
    case Why::no_place: return "no owner place";
    case Why::banned: return "fell before";
    case Why::owner_now_us: return "owner now us";
    case Why::owner_unknown: return "owner unknown";
    case Why::gone: return "gone";
    case Why::deleted: return "delete asked";
    case Why::fell: return "fell";
    case Why::scene: return "scene change";
    case Why::cap: return "cap";
    }
    return "?";
}

std::string Text(const Line& line) {
    char buf[320];
    const char* would = line.real ? "" : "would ";
    const auto word = [](const std::optional<std::uint32_t>& w) {
        char b[16];
        if (!w) return std::string("not read");
        std::snprintf(b, sizeof b, "0x%x", static_cast<unsigned>(*w));
        return std::string(b);
    };
    switch (line.kind) {
    case Line::Kind::hold:
        if (line.near) {
            std::snprintf(buf, sizeof buf, "coop: awake: %shold '%s' of player %u (near, %.0f m, requests %s)", would,
                          line.name.c_str(), static_cast<unsigned>(line.owner), static_cast<double>(line.metres),
                          word(line.requests_before).c_str());
            break;
        }
        std::snprintf(buf, sizeof buf, "coop: awake: %shold '%s' of player %u (%s %.1f s ago, %.0f m, in view)", would,
                      line.name.c_str(), static_cast<unsigned>(line.owner), line.life_evidence ? "life" : "move",
                      static_cast<double>(line.evidence_age_us) / 1e6, static_cast<double>(line.metres));
        break;
    case Line::Kind::let_go:
        std::snprintf(buf, sizeof buf, "coop: awake: %slet go '%s' of player %u (%.*s) after %.1f s", would,
                      line.name.c_str(), static_cast<unsigned>(line.owner),
                      static_cast<int>(WhyName(line.why).size()), WhyName(line.why).data(),
                      static_cast<double>(line.held_us) / 1e6);
        break;
    case Line::Kind::count:
        if (line.real) {
            std::snprintf(buf, sizeof buf,
                          "coop: awake: held now %zu (cap %zu), holds %zu, cap skips %zu, refused skip asks %llu calc, "
                          "%llu level, %llu tier",
                          line.held_now, kHoldCap, line.holds, line.cap_skips,
                          static_cast<unsigned long long>(line.refused_calc),
                          static_cast<unsigned long long>(line.refused_level),
                          static_cast<unsigned long long>(line.refused_tier));
        } else {
            std::snprintf(buf, sizeof buf, "coop: awake: held now %zu (cap %zu), holds %zu, cap skips %zu",
                          line.held_now, kHoldCap, line.holds, line.cap_skips);
        }
        break;
    case Line::Kind::refused:
        std::snprintf(buf, sizeof buf,
                      "coop: awake: held %s of player %u: its game's far-skip is refused (requests %s -> %s)",
                      line.name.c_str(), static_cast<unsigned>(line.owner), word(line.requests_before).c_str(),
                      word(line.requests_after).c_str());
        break;
    }
    return buf;
}

bool InView(const std::array<float, 16>& m, const Vec3& p, float margin) {
    const auto row = [&](int i) { return m[4 * i] * p[0] + m[4 * i + 1] * p[1] + m[4 * i + 2] * p[2] + m[4 * i + 3]; };
    const float w = row(3);
    if (!(w > 0.0f)) {
        return false;  // behind the eye (or not a number)
    }
    const float x = row(0) / w;
    const float y = row(1) / w;
    const float edge = 1.0f + margin;
    return std::fabs(x) <= edge && std::fabs(y) <= edge;
}

Why Rule::Reason(const Copy& c, const State& st, std::uint64_t now_us) const {
    // Phase 2 (2026-12-19 a): only a present copy (state 4) with no sleep reason at all; a sleeper (state 6, any reason,
    // the range one too) is the game's: never held.
    if (c.state == kStateAsleep) return Why::asleep;
    if (c.state != kStateAwake) return Why::not_alive;
    if ((c.mask & kDeleteAsked) != 0) return Why::deleted;
    if ((c.mask & kSleepReasons) != 0) return Why::other_reason;
    if (now_us < st.banned_until) return Why::banned;
    if (c.refused) return Why::refused;
    const bool fought = st.evidence_at != 0 && now_us - st.evidence_at <= kFightKeepUs;
    // fix-copy-near-stays-awake-0153: beside us or our target: held on, and held anew when our game far-skips it.
    if (Near(c) && (st.held || FarSkipped(c))) return Why::none;
    if (c.owner_rests) return Why::owner_rests;
    if (!fought) return Why::fight_over;
    if (!c.owner_place) return Why::no_place;
    if (!(c.metres <= kHoldFarM)) return Why::far;
    if (!c.in_view) return Why::out_of_view;
    return Why::none;
}

void Rule::Release(std::uint64_t address, State& st, Why why, std::uint64_t now_us, std::vector<Line>& out) {
    if (!st.held) return;
    Line l;
    l.kind = Line::Kind::let_go;
    l.address = address;
    l.name = st.name;
    l.owner = st.owner;
    l.why = why;
    l.held_us = now_us > st.held_since ? now_us - st.held_since : 0;
    l.real = real_;
    out.push_back(std::move(l));
    st.held = false;
    st.refused_walks = 0;
    st.held_since = 0;
    st.candidate_since = 0;
    st.out_since = 0;
    st.fall_walks = 0;
}

bool Rule::GiveSeat(const State& in, std::uint64_t now_us, std::vector<Line>& out) {
    // Who goes first: a far plain one, a far form body, a near plain one; of the same kind the farthest. The one we
    // target takes a near one's seat at any distance (else a target past six near ones stays unshown).
    const auto rank = [](const State& s) { return s.near ? 0 : s.form ? 1 : 2; };
    std::uint64_t address = 0;
    State* go = nullptr;
    for (auto& [a, s] : state_) {
        if (!s.held) continue;
        if (s.near && (s.form || s.targeted)) continue;
        if (s.near && !in.targeted && s.near_metres < in.near_metres + kSeatGapM) continue;
        if (go == nullptr || rank(s) > rank(*go) || (rank(s) == rank(*go) && s.near_metres > go->near_metres)) {
            address = a;
            go = &s;
        }
    }
    if (go == nullptr) return false;
    Release(address, *go, Why::cap, now_us, out);
    return true;
}

std::vector<Line> Rule::Step(const std::vector<Copy>& walk, std::uint8_t self, std::string_view scene,
                             std::uint64_t now_us) {
    std::vector<Line> out;
    if (scene != scene_) {
        for (auto& [address, st] : state_) Release(address, st, Why::scene, now_us, out);
        state_.clear();
        scene_.assign(scene);
    }
    if (walk.empty() && state_.empty() && holds_ == 0 && cap_skips_ == 0) {
        return out;  // nothing seen, nothing held: no work, no allocation
    }
    ++serial_;
    for (const Copy& c : walk) {
        const auto found = state_.find(c.address);
        if (c.owner == 0 || c.owner == self) {
            if (found != state_.end()) {  // made ours, or its owner left: the game decides from now on
                Release(c.address, found->second, c.owner == 0 ? Why::owner_unknown : Why::owner_now_us, now_us, out);
                state_.erase(found);
            }
            continue;
        }
        if (c.boss || (!c.plain && !c.form)) {
            if (found != state_.end()) {
                Release(c.address, found->second, Why::gone, now_us, out);
                state_.erase(found);
            }
            continue;  // never a boss or boss part
        }
        State& st = found != state_.end() ? found->second : state_[c.address];
        if (found == state_.end()) st.name = c.name;
        st.owner = c.owner;  // (a hand-over to another remote owner keeps it)
        st.form = c.form;
        st.seen_serial = serial_;
        // Fight evidence: a change in the owner's stream since the last walk (a first sighting is none).
        if (st.known) {
            if (c.life && st.life && *c.life != *st.life) {
                st.evidence_at = now_us;
                st.life_at = now_us;
            }
            if (!c.move.empty() && !st.move.empty() && c.move != st.move) {
                st.evidence_at = now_us;
            }
        }
        if (c.life) st.life = c.life;
        if (!c.move.empty()) st.move = c.move;
        st.known = true;
        st.metres = c.metres;
        st.near_metres = c.near_metres;
        st.near = Near(c);
        st.targeted = c.targeted;
        st.needs = st.near && FarSkipped(c);
        st.requests = c.requests;
        if (st.held && st.refused_walks > 0 && --st.refused_walks == 0) {  // phase 2: the held line, once per hold
            Line l;
            l.kind = Line::Kind::refused;
            l.real = true;
            l.address = c.address;
            l.name = st.name;
            l.owner = st.owner;
            l.requests_before = st.requests_before;
            l.requests_after = c.requests;
            out.push_back(std::move(l));
        }
        if (st.held && (c.mask & kDeleteAsked) != 0) {
            Release(c.address, st, Why::deleted, now_us, out);  // we never refuse an unload
            continue;
        }
        if (st.held && c.owner_place) {  // fall guard (design 4.5)
            st.fall_walks = (*c.owner_place)[1] - c.place[1] >= kFallM ? st.fall_walks + 1 : 0;
            if (st.fall_walks >= kFallWalks) {
                Release(c.address, st, Why::fell, now_us, out);
                st.banned_until = now_us + kFallBanUs;
                continue;
            }
        }
        const Why why = Reason(c, st, now_us);
        if (why == Why::none) {
            if (st.candidate_since == 0) st.candidate_since = now_us;
            st.out_since = 0;
            continue;
        }
        st.candidate_since = 0;
        st.cap_skipped = false;
        st.last_why = why;
        if (st.held) {
            if (st.out_since == 0) st.out_since = now_us;
            if (now_us - st.out_since >= kHoldOutUs) Release(c.address, st, why, now_us, out);
        }
    }
    // Not in this walk: gone (deleted, unloaded, another room).
    for (auto it = state_.begin(); it != state_.end();) {
        if (it->second.seen_serial != serial_) {
            Release(it->first, it->second, Why::gone, now_us, out);
            it = state_.erase(it);
        } else {
            ++it;
        }
    }
    // Seats: ready candidates (kHoldInUs), form bodies first, then near ones our game far-skips, then life evidence,
    // then the nearest; a held copy keeps its seat until it is let go, or a near far-skipped one takes it (GiveSeat).
    std::size_t held = HeldCount();
    std::vector<std::pair<std::uint64_t, State*>> ready;
    for (auto& [address, st] : state_) {
        if (!st.held && st.candidate_since != 0 && now_us - st.candidate_since >= kHoldInUs) {
            ready.emplace_back(address, &st);
        }
    }
    if (!ready.empty()) {
        const auto life_fresh = [now_us](const State& s) {
            return s.life_at != 0 && now_us - s.life_at <= kFightKeepUs;
        };
        std::sort(ready.begin(), ready.end(), [&](const auto& a, const auto& b) {
            const State& x = *a.second;
            const State& y = *b.second;
            if (x.form != y.form) return x.form;
            if (x.needs != y.needs) return x.needs;
            if (x.needs && x.targeted != y.targeted) return x.targeted;
            if (x.needs && x.near_metres != y.near_metres) return x.near_metres < y.near_metres;
            if (life_fresh(x) != life_fresh(y)) return life_fresh(x);
            if (x.metres != y.metres) return x.metres < y.metres;
            return a.first < b.first;
        });
        for (auto& [address, st] : ready) {
            if (held >= kHoldCap && st->needs && GiveSeat(*st, now_us, out)) --held;
            if (held >= kHoldCap) {
                if (!st->cap_skipped) {
                    st->cap_skipped = true;
                    ++cap_skips_;
                }
                continue;
            }
            st->held = true;
            st->held_since = now_us;
            st->out_since = 0;
            st->fall_walks = 0;
            st->cap_skipped = false;
            st->requests_before = st->requests;
            st->refused_walks = real_ ? kRefusedWalks : 0;
            ++held;
            ++holds_;
            Line l;
            l.kind = Line::Kind::hold;
            l.real = real_;
            l.address = address;
            l.name = st->name;
            l.owner = st->owner;
            l.life_evidence = st->life_at != 0 && st->life_at == st->evidence_at;
            l.evidence_age_us = now_us - st->evidence_at;
            l.near = st->evidence_at == 0 || l.evidence_age_us > kFightKeepUs;
            l.metres = l.near ? st->near_metres : st->metres;
            l.requests_before = st->requests_before;
            out.push_back(std::move(l));
        }
    }
    // The count, at most every kCountUs and only when something was held.
    if (count_at_ == 0) {
        count_at_ = now_us;
    } else if (now_us - count_at_ >= kCountUs) {
        if (held > 0 || holds_ > 0 || cap_skips_ > 0) {
            Line l;
            l.kind = Line::Kind::count;
            l.real = real_;
            l.held_now = held;
            l.holds = holds_;
            l.cap_skips = cap_skips_;
            out.push_back(std::move(l));
        }
        holds_ = 0;
        cap_skips_ = 0;
        count_at_ = now_us;
    }
    return out;
}

void Rule::Clear() {
    state_.clear();
    scene_.clear();
    holds_ = 0;
    cap_skips_ = 0;
    count_at_ = 0;
}

bool Rule::Held(std::uint64_t address) const {
    const auto it = state_.find(address);
    return it != state_.end() && it->second.held;
}

std::vector<std::uint64_t> Rule::HeldAddresses() const {
    std::vector<std::uint64_t> out;
    for (const auto& [address, st] : state_) {
        if (st.held) out.push_back(address);
    }
    return out;
}

std::size_t Rule::HeldCount() const {
    std::size_t n = 0;
    for (const auto& [address, st] : state_) n += st.held ? 1 : 0;
    return n;
}

Rule& TheRule() {
    static Rule rule;
    return rule;
}

std::optional<std::string> TargetWatch::Step(const std::vector<Copy>& walk, const Rule& rule, std::uint64_t now_us) {
    const auto c = std::find_if(walk.begin(), walk.end(), [](const Copy& x) { return x.targeted; });
    const bool asleep = c != walk.end() && c->state == kStateAsleep;
    if (c == walk.end() || (!asleep && !(c->state == kStateAwake && FarSkipped(*c)))) {
        address_ = 0;
        return std::nullopt;
    }
    if (c->address != address_ || asleep != asleep_) {
        address_ = c->address;
        asleep_ = asleep;
        said_ = false;
        since_ = now_us;
    }
    if (said_ || now_us - since_ < kTargetSayUs || (said_at_ != 0 && now_us - said_at_ < kTargetEveryUs)) {
        return std::nullopt;
    }
    said_ = true;
    said_at_ = now_us;
    char off[64] = "its owner's place not known";
    if (c->owner_place) {
        const Vec3& o = *c->owner_place;
        const float dx = c->place[0] - o[0], dy = c->place[1] - o[1], dz = c->place[2] - o[2];
        std::snprintf(off, sizeof off, "ours %.1f m from its owner's place",
                      static_cast<double>(std::sqrt(dx * dx + dy * dy + dz * dz)));
    }
    char requests[16] = "not read";
    if (c->requests) std::snprintf(requests, sizeof requests, "0x%x", static_cast<unsigned>(*c->requests));
    char buf[384];
    std::snprintf(buf, sizeof buf,
                  "coop: awake: we target '%s' of player %u but our game has it %s (%.1f m, requests %s, state %u, "
                  "sleep mask 0x%x, held %s, %s)",
                  c->name.c_str(), static_cast<unsigned>(c->owner), asleep ? "asleep" : "as a far model",
                  static_cast<double>(c->near_metres), requests, static_cast<unsigned>(c->state),
                  static_cast<unsigned>(c->mask & kSleepReasons), rule.Held(c->address) ? "yes" : "no", off);
    return std::string(buf);
}

void Table::Publish(const std::vector<std::uint64_t>& held) {
    // A copy still held keeps its slot (an ask on another thread never misses it while the set changes); a new one
    // takes a free slot; one let go leaves its slot at once.
    std::vector<std::uint64_t> want;
    if (On()) {
        for (const std::uint64_t a : held) {
            if (a != 0 && want.size() < slots_.size() && std::find(want.begin(), want.end(), a) == want.end()) {
                want.push_back(a);
            }
        }
    }
    std::array<std::uint64_t, kHoldCap> now{};
    for (std::size_t i = 0; i < slots_.size(); ++i) {
        const std::uint64_t a = slots_[i].load(std::memory_order_relaxed);
        if (a != 0 && std::find(want.begin(), want.end(), a) != want.end()) now[i] = a;
    }
    for (const std::uint64_t a : want) {
        if (std::find(now.begin(), now.end(), a) != now.end()) continue;
        for (std::uint64_t& s : now) {
            if (s == 0) {
                s = a;
                break;
            }
        }
    }
    for (std::size_t i = 0; i < slots_.size(); ++i) {
        if (slots_[i].load(std::memory_order_relaxed) != now[i]) slots_[i].store(now[i], std::memory_order_relaxed);
    }
    if (want.empty()) {
        for (auto& l : lods_) l.store(0, std::memory_order_relaxed);  // (nothing held: no component judged near)
    }
    Counted();
}

void Table::Counted() {
    std::uint32_t n = 0;
    for (const auto& s : slots_) n += s.load(std::memory_order_relaxed) != 0 ? 1 : 0;
    for (const auto& s : looks_) n += s.load(std::memory_order_relaxed) != 0 ? 1 : 0;
    std::atomic_ref<std::uint32_t>(count_).store(n, std::memory_order_release);
}

void Table::PublishLooks(const std::vector<std::uint64_t>& looks) {
    // (A slot rewritten in between: one ask answered "far" for one frame, and the switch is kept for seconds.)
    for (std::size_t i = 0; i < looks_.size(); ++i) {
        const std::uint64_t a = On() && i < looks.size() ? looks[i] : 0;
        if (looks_[i].load(std::memory_order_relaxed) != a) looks_[i].store(a, std::memory_order_relaxed);
    }
    Counted();
}

void Table::Clear() {
    if (Count() == 0) return;  // (the common case: one load)
    PublishLooks({});
    Publish({});
}

void Table::SetOn(bool on) {
    on_.store(on, std::memory_order_relaxed);
    if (!on) Clear();
}

bool Table::Ask(std::uint64_t actor, std::uint32_t site) {
    if (actor == 0) return false;
    for (const auto& slot : slots_) {
        if (slot.load(std::memory_order_relaxed) == actor) {
            (site == kSiteLevel ? refused_level_ : refused_calc_).fetch_add(1, std::memory_order_relaxed);
            return true;
        }
    }
    for (const auto& look : looks_) {
        if (look.load(std::memory_order_relaxed) == actor) return true;  // (not counted: the count line is the copies')
    }
    return false;
}

void Table::PublishLods(const std::vector<std::uint64_t>& lods) {
    std::size_t n = 0;
    if (On() && Count() != 0) {
        for (const std::uint64_t l : lods) {
            if (l != 0 && n < lods_.size()) lods_[n++].store(l, std::memory_order_relaxed);
        }
    }
    for (; n < lods_.size(); ++n) lods_[n].store(0, std::memory_order_relaxed);
}

std::uint32_t Table::Near(std::uint64_t component, std::uint32_t bits) {
    if ((bits & kTierBits) == 0 || component == 0 || Count() == 0) return bits;  // (solo: one load)
    for (const auto& l : lods_) {
        if (l.load(std::memory_order_relaxed) == component) {
            refused_tier_.fetch_add(1, std::memory_order_relaxed);
            return bits & ~kTierBits;
        }
    }
    return bits;
}

std::uint32_t Table::Count() const {
    return std::atomic_ref<std::uint32_t>(count_).load(std::memory_order_acquire);
}

Table::Refused Table::TakeRefused() {
    return {refused_calc_.exchange(0, std::memory_order_relaxed), refused_level_.exchange(0, std::memory_order_relaxed),
            refused_tier_.exchange(0, std::memory_order_relaxed)};
}

Table& TheTable() {
    static Table table;
    return table;
}

}  // namespace CoopCopyAwake
