// SPDX-License-Identifier: GPL-3.0-or-later
// bsc-watch (design-boss-sync-complete phase 1): see coop_boss_watch.h.
#include "coop_boss_watch.h"

#include <algorithm>
#include <set>
#include <type_traits>
#include <utility>

namespace CoopBossWatch {

const char* KindName(Kind kind) {
    switch (kind) {
    case Kind::anim: return "anim";
    case Kind::verb: return "verb";
    case Kind::life: return "life";
    case Kind::parts: return "parts";
    }
    return "?";
}

namespace {

template <typename T>
bool Differ(const std::optional<T>& ours, const std::optional<T>& owner) {
    return ours && owner && *ours != *owner;
}

template <typename T>
std::string Show(const std::optional<T>& v) {
    if (!v) return "-";
    if constexpr (std::is_same_v<T, std::string>) {
        return v->empty() ? std::string("''") : *v;
    } else {
        return std::to_string(*v);
    }
}

std::string Ms(std::uint64_t us) { return std::to_string(us / 1000); }

} // namespace

std::string Watch::EndLine(const Tally& t, const char* why) {
    return "boss watch: " + t.actor + " end " + why + ": drifts anim=" + std::to_string(t.counts[0]) +
           " verb=" + std::to_string(t.counts[1]) + " life=" + std::to_string(t.counts[2]) +
           " parts=" + std::to_string(t.counts[3]) + " worst=" + (t.worst ? KindName(*t.worst) : "none") + " " +
           Ms(t.worst_us) + " ms" + ScenesText(t);
}

// bsc-scenes-ledger: our game's scenes of the tally's fight (nothing when its fight is not known).
std::string Watch::ScenesText(const Tally& t) {
    if (!t.fight) return "";
    const auto yes = [](bool v) { return v ? "yes" : "no"; };
    return std::string(" intro=") + yes(t.scenes.intro) + " outro=" + yes(t.scenes.outro) + " beaten=" +
           yes(t.scenes.beaten);
}

std::vector<std::string> Watch::Step(std::uint64_t now_us, bool our_event, std::span<const Read> reads,
                                     std::span<const Scenes> scenes) {
    std::vector<std::string> lines;
    std::set<std::uint64_t> seen;
    const auto known = [&scenes](const std::optional<std::uint8_t>& fight) {
        return fight && *fight < scenes.size();
    };
    for (const Read& r : reads) {
        seen.insert(r.key);
        auto it = tallies_.find(r.key);
        if (it != tallies_.end() && it->second.died_at != 0) {
            continue;  // its death seen: its end line waits for our scenes (below)
        }
        if (it == tallies_.end()) {
            if (!r.copy || r.dead || tallies_.size() >= kMaxWatched) {
                continue;  // ours (solo, or we run the fight): nothing to compare with
            }
            Tally t;
            t.actor = r.actor;
            t.owner = r.owner;
            t.grace_until = now_us + kGraceUs;
            it = tallies_.emplace(r.key, std::move(t)).first;
        }
        Tally& t = it->second;
        if (!t.fight) {
            t.fight = r.fight;
        }
        if (r.dead) {
            if (known(t.fight)) {
                t.died_at = std::max<std::uint64_t>(now_us, 1);  // its line once our game played the death
                continue;
            }
            lines.push_back(EndLine(t, "died"));
            tallies_.erase(it);
            continue;
        }
        if (r.copy && (!t.copy || r.owner != t.owner)) {
            t.grace_until = now_us + kGraceUs;  // a hand-over (to another player, or back from us)
        }
        t.copy = r.copy;
        t.owner = r.owner;
        if (r.event || our_event) {
            t.event_until = now_us + kEventAfterUs;
        }
        if (!t.copy || now_us < t.grace_until || now_us < t.event_until) {
            t.runs = {};  // ours for now (a hand-over to us: the tally waits), in grace, or in an event
            continue;
        }
        const std::array<bool, kKinds> differ{Differ(r.anim_ours, r.anim_owner), Differ(r.verb_ours, r.verb_owner),
                                              Differ(r.life_ours, r.life_owner), Differ(r.parts_ours, r.parts_owner)};
        const std::array<std::pair<std::string, std::string>, kKinds> shown{
            std::pair{Show(r.anim_ours), Show(r.anim_owner)}, std::pair{Show(r.verb_ours), Show(r.verb_owner)},
            std::pair{Show(r.life_ours), Show(r.life_owner)}, std::pair{Show(r.parts_ours), Show(r.parts_owner)}};
        for (std::size_t k = 0; k < kKinds; ++k) {
            Run& run = t.runs[k];
            if (!differ[k]) {
                run = {};
                continue;
            }
            if (run.since == 0) {
                run.since = now_us;
                continue;
            }
            const std::uint64_t long_us = now_us - run.since;
            if (long_us < kDriftUs) {
                continue;
            }
            if (long_us > t.worst_us) {
                t.worst_us = long_us;
                t.worst = static_cast<Kind>(k);
            }
            if (run.counted) {
                continue;
            }
            run.counted = true;
            ++t.counts[k];
            if (t.said_at[k] == 0 || now_us - t.said_at[k] >= kSayEveryUs) {
                t.said_at[k] = now_us;
                lines.push_back("boss watch: " + t.actor + " drift " + KindName(static_cast<Kind>(k)) +
                                " ours=" + shown[k].first + " owner=" + shown[k].second + " " + Ms(long_us) + " ms");
            }
        }
    }
    for (auto& [key, t] : tallies_) {
        if (known(t.fight)) {
            const Scenes& s = scenes[*t.fight];
            t.scenes.intro = t.scenes.intro || s.intro;
            t.scenes.outro = t.scenes.outro || s.outro;
            t.scenes.beaten = t.scenes.beaten || s.beaten;
        }
    }
    for (auto it = tallies_.begin(); it != tallies_.end();) {
        const Tally& t = it->second;
        if (t.died_at != 0) {
            if ((t.scenes.outro && t.scenes.beaten) || now_us - t.died_at >= kSceneWaitUs) {
                lines.push_back(EndLine(t, "died"));
                it = tallies_.erase(it);
            } else {
                ++it;  // waits, in our walk or not
            }
            continue;
        }
        if (seen.contains(it->first)) {
            ++it;
            continue;
        }
        lines.push_back(EndLine(it->second, "left"));  // gone from our walk alive: a scene change, a reload
        it = tallies_.erase(it);
    }
    return lines;
}


// design-boss-event-flag-0142 phase 0: the "boss ask:" lines.
std::string_view SettingOf(std::string_view request) {
    if (const auto slash = request.rfind('/'); slash != std::string_view::npos) {
        request.remove_prefix(slash + 1);
    }
    if (const auto dot = request.find('.'); dot != std::string_view::npos) {
        request = request.substr(0, dot);
    }
    return request;
}

std::optional<AskScene> SceneOf(std::string_view actor, std::string_view request) {
    const std::string_view setting = SettingOf(request);
    for (const AskScene& s : kAskScenes) {
        if (actor.substr(0, s.actor.size()) == s.actor && s.setting == setting) {
            return s;
        }
    }
    return std::nullopt;
}

void Asks::Rise(std::uint64_t now_us, std::uint64_t key, std::string_view actor, bool copy, std::uint8_t owner) {
    for (Ask& a : asks_) {
        if (a.key == key && !a.done && a.taken_at == 0) {
            ++a.rises;  // (fell and rose again before a request was taken: the same ask)
            a.fell_at = 0;
            return;
        }
    }
    if (asks_.size() >= kMaxAsks) {
        return;
    }
    Ask a;
    a.key = key;
    a.actor = std::string(actor);
    a.copy = copy;
    a.owner = owner;
    a.risen_at = now_us;
    asks_.push_back(std::move(a));
}

void Asks::Fall(std::uint64_t now_us, std::uint64_t key) {
    for (Ask& a : asks_) {
        if (a.key == key && !a.done && a.fell_at == 0) {
            a.fell_at = now_us;
        }
    }
}

void Asks::Request(std::uint64_t now_us, std::string_view name, bool taken) {
    for (Ask& a : asks_) {
        if (a.done || now_us < a.risen_at) {
            continue;
        }
        const auto scene = SceneOf(a.actor, name);
        if (!scene || (!a.name.empty() && a.name != name)) {
            if (a.others++ == 0) {
                a.first_other = std::string(name);
            }
            continue;
        }
        if (a.name.empty()) {
            a.name = std::string(name);
            a.scene = scene->key;
        }
        ++a.asked;
        if (taken) {
            if (a.taken_at == 0) a.taken_at = now_us;
        } else {
            ++a.refused;
        }
    }
}

std::string Asks::Line(const Ask& a) {
    const auto ms = [&a](std::uint64_t at) { return std::to_string((at - a.risen_at) / 1000); };
    std::string s = "boss ask: " + a.actor + " IsRequestEvent 0->1 " + (a.copy ? "copy" : "owner") + " p" +
                    std::to_string(a.owner) + ": ";
    if (a.name.empty()) {
        s += "the wrap saw no request of its scenes in " + std::to_string(kAskWindowUs / 1'000'000) + " s";
    } else {
        s += "wrap saw '" + a.name + "' (" + std::string(a.scene) + ") asked " + std::to_string(a.asked) + "x, refused " +
             std::to_string(a.refused) + "x, " + (a.taken_at != 0 ? "taken after " + ms(a.taken_at) + " ms" : "not taken");
    }
    s += "; flag ";
    if (a.fell_at == 0) {
        s += "still up";
    } else if (a.taken_at != 0 && a.fell_at >= a.taken_at) {
        s += "up until taken";
    } else {
        s += "fell after " + ms(a.fell_at) + " ms" + (a.taken_at != 0 ? " (before taken)" : "");
    }
    s += "; rises " + std::to_string(a.rises) + ", other requests " + std::to_string(a.others);
    if (a.others != 0) {
        s += " (first '" + a.first_other + "')";
    }
    return s;
}

std::vector<std::string> Asks::Step(std::uint64_t now_us) {
    std::vector<std::string> out;
    for (Ask& a : asks_) {
        if (!a.done && (a.taken_at != 0 || now_us >= a.risen_at + kAskWindowUs)) {
            a.done = true;
            out.push_back(Line(a));
        }
    }
    asks_.erase(std::remove_if(asks_.begin(), asks_.end(), [](const Ask& a) { return a.done; }), asks_.end());
    return out;
}

} // namespace CoopBossWatch
