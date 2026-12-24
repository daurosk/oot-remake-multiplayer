// SPDX-License-Identifier: GPL-3.0-or-later
// bsc-watch (design-boss-sync-complete phase 1): see coop_boss_watch.h.
#include "coop_boss_watch.h"

#include <algorithm>
#include <cstdio>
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
           Ms(t.worst_us) + " ms" + t.worst_values + ScenesText(t);
}

// bsc-scenes-ledger: our game's scenes of the tally's fight (nothing when its fight is not known).
std::string Watch::ScenesText(const Tally& t) {
    if (!t.fight) return "";
    const auto yes = [](bool v) { return v ? "yes" : "no"; };
    const char* intro = t.scenes.intro ? "yes" : t.scenes.late ? "late" : "no";
    return std::string(" intro=") + intro + " outro=" + yes(t.scenes.outro) + " beaten=" + yes(t.scenes.beaten);
}

bool IsFightBoss(std::string_view actor) {
    return actor.starts_with("Enemy_DungeonBoss_");
}

std::vector<std::string> Watch::Step(std::uint64_t now_us, bool our_event, std::span<const Read> reads,
                                     std::span<const Scenes> scenes) {
    now_us = last_us_ = std::max(now_us, last_us_);
    std::vector<std::string> lines;
    std::set<std::uint64_t> seen;
    // rca-lizalfos-end-died-verb-drift-0144: another copy of the same actor name in this walk (a pair: the Lizalfos)
    // and its owner's verb, for a verb drift's values: ours = the partner's owner verb means the copy followed the
    // other half of the pair.
    const auto partner_owner_verb = [&reads](const Read& r) -> std::optional<std::int32_t> {
        for (const Read& o : reads) {
            if (o.key != r.key && o.copy && !o.dead && o.actor == r.actor && o.verb_owner) return o.verb_owner;
        }
        return std::nullopt;
    };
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
        t.gone_at = 0;  // in our walk (again)
        if (!t.fight && r.fight && IsFightBoss(t.actor)) {
            t.fight = r.fight;
            t.death_before = known(t.fight) && scenes[*t.fight].death_begun;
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
                run.put_backs_at = r.verb_put_backs.value_or(0);
                continue;
            }
            const std::uint64_t long_us = now_us - run.since;
            if (long_us < kDriftUs) {
                continue;
            }
            if (long_us > t.worst_us) {
                t.worst_us = long_us;
                t.worst = static_cast<Kind>(k);
                t.worst_values = " (ours=" + shown[k].first + " owner=" + shown[k].second;
                if (static_cast<Kind>(k) == Kind::verb) {
                    if (const auto p = partner_owner_verb(r)) t.worst_values += " partner owner=" + std::to_string(*p);
                    if (r.verb_put_backs) {
                        t.worst_values += " put back " + std::to_string(*r.verb_put_backs - std::min(*r.verb_put_backs, run.put_backs_at));
                    }
                }
                t.worst_values += ")";
            }
            if (run.counted) {
                continue;
            }
            run.counted = true;
            ++t.counts[k];
            if (drift_lines_ && (t.said_at[k] == 0 || now_us - t.said_at[k] >= kSayEveryUs)) {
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
            t.scenes.late = t.scenes.late || s.late;
            // Gone from our walk alive, and its fight's death began here since the tally began: that was its death.
            if (t.died_at == 0 && t.gone_at != 0 && s.death_begun && !t.death_before) {
                t.died_at = t.gone_at;
            }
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
        Tally& g = it->second;
        if (known(g.fight) && !g.death_before) {
            if (g.gone_at == 0) g.gone_at = std::max<std::uint64_t>(now_us, 1);
            if (now_us - g.gone_at < kGoneWaitUs) {
                ++it;  // its death may be starting: waits (above: a death's line once it began)
                continue;
            }
        }
        lines.push_back(EndLine(g, "left"));  // gone from our walk alive: a scene change, a reload
        it = tallies_.erase(it);
    }
    return lines;
}

// ---- design-boss-target-steer-0142 phase 0: the boss aim watch ----

const char* AimWhoName(AimWho who) {
    switch (who) {
    case AimWho::none: return "none";
    case AimWho::ours: return "ours";
    case AimWho::copy: return "copy";
    case AimWho::puppet: return "puppet";
    case AimWho::other: return "other";
    }
    return "?";
}

AimWho Classify(std::uint64_t target, std::uint64_t our_link, std::span<const AimBody> bodies, std::uint8_t* player) {
    if (player != nullptr) *player = 0;
    if (target == 0) return AimWho::none;
    if (our_link != 0 && target == our_link) return AimWho::ours;
    for (const AimBody& b : bodies) {
        if (b.actor != 0 && b.actor == target) {
            if (player != nullptr) *player = b.player;
            return b.real ? AimWho::copy : AimWho::puppet;
        }
    }
    return AimWho::other;
}

namespace {

std::string Hex(std::uint64_t v) {
    char buf[24];
    std::snprintf(buf, sizeof buf, "%#llx", static_cast<unsigned long long>(v));
    return buf;
}

std::string WhoText(AimWho who, std::uint8_t player) {
    std::string s = AimWhoName(who);
    if (who == AimWho::copy || who == AimWho::puppet) s += " P" + std::to_string(player);
    return s;
}

std::string Hits(const std::map<std::uint8_t, std::uint32_t>& hits) {
    if (hits.empty()) return "0";
    std::string s;
    for (const auto& [p, n] : hits) {
        if (!s.empty()) s += ",";
        s += "P" + std::to_string(p) + ":" + std::to_string(n);
    }
    return s;
}

}  // namespace

std::string AimWatch::EndLine(const Tally& t, std::uint64_t now_us) {
    const std::uint64_t secs = (now_us - t.since) / 1'000'000;
    std::string s = "boss aim: " + t.actor + " end: " + std::to_string(secs) + " s, " + std::to_string(t.frames) +
                    " frames read; slot 0 named";
    for (std::size_t i = 0; i < kAimWhos; ++i) {
        s += std::string(" ") + AimWhoName(static_cast<AimWho>(i)) + "=" + std::to_string(t.by_who[i]);
    }
    s += "; actor changes=" + std::to_string(t.changes) + " sets=" + std::to_string(t.sets) +
         " reasserts=" + std::to_string(t.reasserts) + "; hits on real-Player copies " + Hits(t.real_hits) + ", on puppets " + Hits(t.puppet_hits) + " (N1-N3)";
    return s;
}

std::vector<std::string> AimWatch::Step(std::uint64_t now_us, std::span<const AimRead> reads,
                                        std::span<const AimContact> contacts) {
    std::vector<std::string> lines;
    for (auto it = tallies_.begin(); it != tallies_.end();) {
        const bool here = std::any_of(reads.begin(), reads.end(), [&](const AimRead& r) { return r.key == it->first; });
        if (here) {
            ++it;
            continue;
        }
        lines.push_back(EndLine(it->second, now_us));
        it = tallies_.erase(it);
    }
    for (const AimRead& r : reads) {
        auto [it, made] = tallies_.try_emplace(r.key);
        Tally& t = it->second;
        if (made) {
            t.actor = r.actor;
            t.since = now_us;
            t.next_say = now_us + kAimSayEveryUs;
        }
        ++t.frames;
        t.reasserts = r.reasserts;
        ++t.by_who[static_cast<std::size_t>(r.who)];
        if (t.seen && r.target != t.target) {
            ++t.changes;
            ++t.changes_s;
        }
        // N3: the game set the slot again (FrameTimeSinceTargetSet went back), its actor the same or not.
        if (t.seen && r.since_set + 0.5f < t.since_set) {
            ++t.sets;
            ++t.sets_s;
        }
        t.seen = true;
        t.target = r.target;
        t.since_set = r.since_set;
        if (now_us >= t.next_say) {
            char tail[160];
            std::snprintf(tail, sizeof tail, " kind=%u aff=%u flags=%#x link=%s/%#x since_set=%.1f", r.kind,
                          r.affiliation, r.flags, Hex(r.record).c_str(), r.generation, static_cast<double>(r.since_set));
            lines.push_back("boss aim: " + t.actor + " slot0=" + WhoText(r.who, r.player) + " (" + Hex(r.target) + ")" +
                            tail + "; last 1 s: changes=" + std::to_string(t.changes_s) +
                            " sets=" + std::to_string(t.sets_s) + " hits=" + std::to_string(t.contacts_s));
            t.changes_s = t.sets_s = t.contacts_s = 0;
            t.next_say = now_us + kAimSayEveryUs;
        }
    }
    for (const AimContact& c : contacts) {
        const auto it = tallies_.find(c.boss);
        if (it == tallies_.end()) continue;  // (a part not in the list, or the boss already gone)
        Tally& t = it->second;
        ++(c.real ? t.real_hits : t.puppet_hits)[c.player];
        ++t.contacts_s;
        const std::uint32_t n = ++t.contacts;
        if (n <= kAimContactLines || (n & (n - 1)) == 0) {
            lines.push_back("boss aim: " + t.actor + " hit P" + std::to_string(c.player) + "'s " +
                            (c.real ? "real-Player copy" : "pack puppet") + " (sum " + std::to_string(c.sum) + "; " +
                            std::to_string(n) + " hits so far) (N2)");
        }
    }
    return lines;
}

std::vector<std::string> UpdateWatch::Step(std::span<const AimRead> ours, std::span<const AimRead> copies) {
    std::vector<std::string> lines;
    std::erase_if(bosses_, [&](const auto& e) {
        const auto same = [&e](const AimRead& r) { return r.key == e.first; };
        return std::none_of(ours.begin(), ours.end(), same) && std::none_of(copies.begin(), copies.end(), same);
    });
    const auto step = [&](const AimRead& r, bool is_ours) {
        Seen& s = bosses_[r.key];
        const bool moved = s.read && r.since_set != s.since_set;  // (set again or running on)
        s.still = r.target == 0 || moved ? 0 : std::min(s.still + 1, kUpdateStillFrames);
        s.read = true;
        s.since_set = r.since_set;
        const auto word = [](const auto& v) { return v ? Hex(*v) : std::string("not read"); };
        const std::string said =
            std::string(is_ours ? "ours" : "a copy") + ", requests " + word(r.request_mask) +
            (r.requests.empty() ? std::string{} : " (" + r.requests + ")") + ", update kind " + word(r.update_kind) +
            ", Target component " +
            (!r.target_on ? "not read" : (*r.target_on & 1u) != 0 ? "on" : "off") + ", slot 0 " + AimWhoName(r.who) +
            (r.target == 0 ? "" : s.still >= kUpdateStillFrames ? ", its time stands" : ", its time runs");
        if (said == s.said || s.lines >= kUpdateLines) return;
        s.said = said;
        ++s.lines;
        char tail[80];
        std::snprintf(tail, sizeof tail, " (since_set=%.1f flags=%#x seen=%#x)", static_cast<double>(r.since_set),
                      r.flags, static_cast<unsigned>(r.seen_word));
        lines.push_back("boss update: " + r.actor + " " + Hex(r.key) + ": " + said + tail +
                        (s.lines == kUpdateLines ? "; no more of these lines for it" : ""));
    };
    for (const AimRead& r : ours) step(r, true);
    for (const AimRead& r : copies) step(r, false);
    return lines;
}

void AimContacts::Publish(std::span<const AimBody> bodies, std::span<const std::uint64_t> bosses) {
    std::size_t i = 0;
    for (const AimBody& b : bodies) {
        if (b.life == 0 || i >= kBodies) continue;
        Body& s = bodies_[i++];
        if (s.life.load(std::memory_order_relaxed) != b.life) s.print.store(0, std::memory_order_relaxed);
        s.player.store(b.player, std::memory_order_relaxed);
        s.real.store(b.real, std::memory_order_relaxed);
        s.life.store(b.life, std::memory_order_release);
    }
    for (; i < kBodies; ++i) bodies_[i].life.store(0, std::memory_order_release);
    std::size_t j = 0;
    for (const std::uint64_t k : bosses) {
        if (k != 0 && j < kBosses) bosses_[j++].store(k, std::memory_order_release);
    }
    for (; j < kBosses; ++j) bosses_[j].store(0, std::memory_order_release);
}

bool AimContacts::Holds(std::uint64_t life) const {
    if (life == 0 || bosses_[0].load(std::memory_order_acquire) == 0) return false;
    for (const Body& b : bodies_) {
        if (b.life.load(std::memory_order_acquire) == life) return true;
    }
    return false;
}

void AimContacts::Note(std::uint64_t life, std::uint64_t print, std::uint64_t attacker, std::int32_t sum,
                       const std::optional<std::array<std::uint32_t, kAimKindWords>>& kind) {
    if (life == 0 || attacker == 0) return;
    const bool boss = std::any_of(bosses_.begin(), bosses_.end(), [attacker](const std::atomic<std::uint64_t>& k) {
        return k.load(std::memory_order_acquire) == attacker;
    });
    if (!boss) return;
    for (Body& b : bodies_) {
        if (b.life.load(std::memory_order_acquire) != life) continue;
        if (b.print.exchange(print, std::memory_order_relaxed) == print) return;  // the same hit again
        std::lock_guard lock(mutex_);
        if (queue_.size() < kQueue) {
            queue_.push_back({attacker, b.player.load(std::memory_order_relaxed), b.real.load(std::memory_order_relaxed),
                              sum, kind});
        }
        return;
    }
}

std::vector<AimContact> AimContacts::Take() {
    std::lock_guard lock(mutex_);
    return std::exchange(queue_, {});
}

AimContacts& TheAimContacts() {
    static AimContacts contacts;
    return contacts;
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
        // the table's actor, or one of its numbered actors ("_02"): "Enemy_DungeonBoss_Ganon" is not Ganondorf's
        const bool ours = actor.substr(0, s.actor.size()) == s.actor &&
                          (actor.size() == s.actor.size() || actor[s.actor.size()] == '_');
        if (ours && s.setting == setting) {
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
