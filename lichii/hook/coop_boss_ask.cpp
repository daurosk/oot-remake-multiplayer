// SPDX-License-Identifier: GPL-3.0-or-later
// design-boss-event-flag-0142: the boss ask rules (coop_boss_ask.h).
#include "coop_boss_ask.h"

#include <algorithm>
#include <cstdlib>
#include <iterator>
#include <utility>

#include "coop_boss_watch.h"  // kAskScenes, SettingOf, SceneOf
#include "coop_rogue_boss.h"   // design-rogue-bosses: trial_refused

namespace CoopBossAsk {

std::string_view VerdictName(Verdict v) {
    switch (v) {
        case Verdict::pass: return "pass";
        case Verdict::owner_asked: return "let through (owner asked)";
        case Verdict::hold: return "held (no owner ask yet)";
        case Verdict::held_too_long: return "let through (held too long)";
        case Verdict::glue_asked: return "let through (our scene glue asked it: another game started it)";
        case Verdict::trial_refused: return "refused (a Trial run's boss: no scene)";
    }
    return "pass";
}

bool On() {
    static const bool on = [] {
        const char* v = std::getenv("LICHII_COOP_BOSS_ASK");
        return v == nullptr || std::string_view(v) != "0";
    }();
    return on;
}

void Book::Publish(std::span<const Boss> bosses, std::uint64_t now_us) {
    std::lock_guard lock(mutex_);
    bosses_.assign(bosses.begin(), bosses.end());
    const auto gone = [&](const auto& e) {
        return std::none_of(bosses_.begin(), bosses_.end(), [&](const Boss& b) { return b.key == e.first; });
    };
    std::erase_if(copies_, gone);  // (a load, a wipe: its wait ends below, its next one's starts anew)
    std::erase_if(owned_, gone);
    for (const Boss& b : bosses_) {
        if (b.copy) {
            copies_.try_emplace(b.key);
            owned_.erase(b.key);
        } else {
            // Made ours: its own asks are the owner's now. fix-gohma-one-starter-0152: her Appear that passed here with
            // no owner's ask (our glue's, or the backstop) just before is that ask, or no other game ever hears of it.
            if (const auto c = copies_.find(b.key); c != copies_.end()) {
                const std::uint64_t let = c->second.let_at;
                if (let != 0 && now_us >= let && now_us - let < kOwnerAskUs) {
                    Owned& o = owned_[b.key];
                    o.seq = ++next_seq_;
                    o.rose_at = std::max<std::uint64_t>(now_us, 1);
                    Say("boss ask: our copy's Appear passed " + std::to_string((now_us - let) / 1000) +
                        " ms ago and she is ours now: it is her owner's ask " + std::to_string(o.seq));
                }
                copies_.erase(c);
            }
            held_appears_.erase(b.key);
        }
    }
    std::erase_if(held_appears_, [&](std::uint64_t key) { return !copies_.contains(key); });
    // A wait whose boss is no copy any more is over: its line says which way.
    for (auto it = held_since_.begin(); it != held_since_.end();) {
        bool copy = false;
        bool ours = false;
        for (const Boss& b : bosses_) {
            if (!CoopBossWatch::SceneOf(b.actor, it->first)) continue;
            if (!b.copy) ours = true;
            // (by its key: another copy of the same name, made after a load or a wipe, is not the one that waited)
            const auto& waited = it->second.copies;
            if (b.copy && std::find(waited.begin(), waited.end(), b.key) != waited.end()) copy = true;
        }
        if (ours) {
            it = Ended(it, "the boss is ours now, our game decides");
        } else if (!copy) {
            it = Ended(it, "the boss is gone from our game");
        } else {
            ++it;
        }
    }
}

std::vector<std::uint64_t> Book::TakeHeldAppears() {
    std::lock_guard lock(mutex_);
    std::vector<std::uint64_t> out(held_appears_.begin(), held_appears_.end());
    held_appears_.clear();
    return out;
}

void Book::OwnerRose(std::uint64_t key, std::uint64_t now_us) {
    std::lock_guard lock(mutex_);
    Owned& o = owned_[key];
    o.seq = ++next_seq_;
    o.rose_at = std::max<std::uint64_t>(now_us, 1);
}

std::optional<std::uint32_t> Book::OutFor(std::uint64_t key, std::uint64_t now_us, bool* fresh) {
    std::lock_guard lock(mutex_);
    if (fresh != nullptr) *fresh = false;
    const auto it = owned_.find(key);
    if (it == owned_.end() || it->second.rose_at == 0 || now_us < it->second.rose_at ||
        now_us - it->second.rose_at >= kMarkUs) {
        return std::nullopt;
    }
    if (it->second.sent != it->second.seq) {
        it->second.sent = it->second.seq;
        if (fresh != nullptr) *fresh = true;
        Say("boss ask: our boss's ask " + std::to_string(it->second.seq) + " goes out to its copies");
    }
    return it->second.seq;
}

void Book::MarkIn(std::uint64_t key, std::uint32_t seq, std::uint64_t now_us, std::uint8_t owner) {
    std::lock_guard lock(mutex_);
    Copy& c = copies_[key];
    if (c.owner != owner) {  // a hand-over: the new owner's seqs are its own count
        c.owner = owner;
        c.seq = 0;
        c.passed_seq = 0;  // C1: the old owner's pass is not the new owner's (its seq 1 is a new ask)
        c.passed_at = 0;
    }
    if (seq == 0 || seq == c.seq) return;
    c.seq = seq;
    c.asked_at = std::max<std::uint64_t>(now_us, 1);
    c.forced = false;
    Say("boss ask: player " + std::to_string(owner) + "'s game asked a scene of its boss (ask " + std::to_string(seq) +
        "): our copy's request may pass");
}

void Book::CopyRose(std::uint64_t key, std::uint64_t now_us) {
    std::lock_guard lock(mutex_);
    copies_[key].rose_at = std::max<std::uint64_t>(now_us, 1);
}

std::vector<Boss> Book::Due(std::uint64_t now_us, const std::function<bool(const Boss&)>& can) {
    std::lock_guard lock(mutex_);
    std::vector<Boss> due;
    for (auto& [key, c] : copies_) {
        if (c.forced || c.asked_at == 0 || now_us < c.asked_at || now_us - c.asked_at < kForceAfterUs ||
            now_us - c.asked_at >= kOwnerAskUs) {
            continue;
        }
        // Its own flag rose since shortly before the owner's ask (the copy asks on its own: nothing to set).
        if (c.rose_at != 0 && c.rose_at + kForceAfterUs >= c.asked_at) {
            continue;
        }
        if (c.passed_at != 0 && c.passed_seq == c.seq) {
            continue;  // its own request went through for this ask (a flag's rise is not always read)
        }
        const auto b = std::find_if(bosses_.begin(), bosses_.end(), [key](const Boss& x) { return x.key == key; });
        if (b != bosses_.end() && can && !can(*b)) continue;
        c.forced = true;
        if (b != bosses_.end()) due.push_back(*b);
    }
    return due;
}

Verdict Book::Gate(std::string_view request, std::uint64_t now_us) {
    const std::string_view setting = CoopBossWatch::SettingOf(request);
    // design-rogue-bosses B0: a Trial run's mini-boss never plays its Appear, Die or Arrest scene (no story moves).
    if (CoopRogueBoss::TheRegistry().RefusesScene(setting)) return Verdict::trial_refused;
    std::lock_guard lock(mutex_);
    std::vector<std::uint64_t> asked_copies;
    bool owner_asked = false;
    bool repeat = false;  // C1: the owner's ask already let a request of this copy through (a repeat: refused)
    std::uint64_t hold_max = kHoldMaxUs;
    std::vector<std::uint64_t> appears;  // fix-gohma-one-starter-0152: the live copies whose Appear this is
    for (const Boss& b : bosses_) {
        const auto scene = CoopBossWatch::SceneOf(b.actor, setting);
        if (!scene) continue;
        if (!b.copy) {
            // Ours (or one of ours of that name): the game's own ask. fix-boss-end-hold-0144: it is its owner's ask
            // too (the flag's rise is not always read: rca-twinrova-downed-end-0144 (1) 6), so its copies may play it.
            Owned& o = owned_[b.key];
            if (o.rose_at == 0 || now_us < o.rose_at || now_us - o.rose_at >= kOwnerAskUs) {
                o.seq = ++next_seq_;
                o.rose_at = std::max<std::uint64_t>(now_us, 1);
            }
            return Verdict::pass;
        }
        asked_copies.push_back(b.key);
        if (scene->key == "Appear" && !b.dead) appears.push_back(b.key);
        // fix-twinrova-merge-0144 P1: a DEAD copy's MiddleDemo (the sisters' merge) is held kHoldDeadUs too.
        const std::uint64_t max = scene->key == "Arrest"                                  ? kHoldArrestUs
                                  : scene->key == "MiddleDemo" && b.dead                    ? kHoldDeadUs
                                  : scene->key == "Appear" || scene->key == "MiddleDemo" ? kHoldMaxUs
                                  : b.dead                                                  ? kHoldDeadUs
                                                                                            : kHoldMaxUs;
        hold_max = std::min(hold_max, max);
        const auto c = copies_.find(b.key);
        if (c != copies_.end() && c->second.asked_at != 0 && now_us >= c->second.asked_at &&
            now_us - c->second.asked_at < kOwnerAskUs) {
            Copy& k = c->second;
            if (k.passed_seq == k.seq && k.passed_at != 0 && now_us >= k.passed_at && now_us - k.passed_at >= kPassUs) {
                repeat = true;  // once per owner ask: its next ask lets the next request through
            } else {
                if (k.passed_seq != k.seq) {
                    k.passed_seq = k.seq;
                    k.passed_at = std::max<std::uint64_t>(now_us, 1);
                }
                owner_asked = true;
            }
        }
    }
    if (asked_copies.empty()) return Verdict::pass;
    const auto let_unasked = [&] {
        for (const std::uint64_t key : appears) copies_[key].let_at = std::max<std::uint64_t>(now_us, 1);
    };
    const auto said = [&](Verdict v, std::string_view why = {}) {
        const std::string name(why.empty() ? VerdictName(v) : why);
        const std::string tag = std::string(setting) + "/" + name;
        std::uint32_t& n = said_[tag];
        // fix-boss-end-hold-0144: a held request is asked every frame: one line, then one each 600 (about 10 s).
        if (v == Verdict::hold ? n++ == 0 || n % 600 == 0 : ++n <= 3 || n % 100 == 0) {
            Say("boss ask: request '" + std::string(setting) + "' of a boss copy: " + name +
                " (" + std::to_string(n) + "x)");
        }
        return v;
    };
    if (const auto a = allowed_.find(setting);
        a != allowed_.end() && now_us >= a->second && now_us - a->second < kGlueAskUs) {
        Waited(setting, Verdict::glue_asked, now_us, true);
        if (!owner_asked) let_unasked();
        return said(Verdict::glue_asked);  // (fix-gohma-intro-twice-0152: every pass of a copy's ask has its line)
    }
    if (owner_asked) {
        Waited(setting, Verdict::owner_asked, now_us, true);
        return said(Verdict::owner_asked);
    }
    if (repeat) {
        // C1: a repeat of an ask that went through (a reload, an owner change) waits
        return said(Verdict::hold, "held (its owner's last ask was used already)");
    }
    if (const auto old = held_since_.find(setting);
        old != held_since_.end() && !old->second.let && now_us >= old->second.last + kAskGapUs) {
        Ended(old, "our game stopped asking");
    }
    const std::uint64_t at = std::max<std::uint64_t>(now_us, 1);
    auto [it, fresh] = held_since_.try_emplace(std::string(setting), Held{at, at, {}});
    it->second.last = at;
    if (fresh) it->second.copies = std::move(asked_copies);  // (a copy that came later takes over no wait's age)
    if (!fresh && now_us >= it->second.since && now_us - it->second.since >= hold_max) {
        Waited(setting, Verdict::held_too_long, now_us, false);
        let_unasked();
        return said(Verdict::held_too_long);
    }
    held_appears_.insert(appears.begin(), appears.end());
    return said(Verdict::hold);
}

void Book::Waited(std::string_view setting, Verdict v, std::uint64_t now_us, bool drop) {
    const auto it = held_since_.find(setting);
    if (it == held_since_.end()) return;
    if (!std::exchange(it->second.let, true)) {
        const std::uint64_t ms = now_us >= it->second.since ? (now_us - it->second.since) / 1000 : 0;
        Say("boss: " + std::string(setting) + "'s scene waited " + std::to_string(ms / 1000) + "." +
            std::to_string(ms % 1000 / 100) + " s for its owner: " + std::string(VerdictName(v)));
    }
    if (drop) held_since_.erase(it);
}

Book::Holds::iterator Book::Ended(Holds::iterator it, std::string_view why) {
    const Held& h = it->second;
    if (!h.let) {
        const std::uint64_t ms = h.last >= h.since ? (h.last - h.since) / 1000 : 0;
        Say("boss: " + it->first + "'s scene waited " + std::to_string(ms / 1000) + "." +
            std::to_string(ms % 1000 / 100) + " s for its owner: not started here: " + std::string(why));
    }
    return held_since_.erase(it);
}

void Book::Step(std::uint64_t now_us) {
    std::lock_guard lock(mutex_);
    for (auto it = held_since_.begin(); it != held_since_.end();) {
        // (One let through keeps its entry, as before: its scene may play now, and its boss's end drops it.)
        const bool over = !it->second.let && now_us >= it->second.last + kAskGapUs;
        it = over ? Ended(it, "our game stopped asking") : std::next(it);
    }
}

void Book::Allow(std::string_view request, std::uint64_t now_us) {
    std::lock_guard lock(mutex_);
    allowed_[std::string(CoopBossWatch::SettingOf(request))] = std::max<std::uint64_t>(now_us, 1);
}

void Book::Say(std::string line) {
    if (lines_.size() < 64) lines_.push_back(std::move(line));
}

std::vector<std::string> Book::TakeLines() {
    std::lock_guard lock(mutex_);
    return std::exchange(lines_, {});
}

void Book::Forget(std::string_view why) {
    std::lock_guard lock(mutex_);
    for (auto it = held_since_.begin(); it != held_since_.end();) it = Ended(it, why);
    bosses_.clear();
    copies_.clear();
    held_appears_.clear();
    owned_.clear();
    allowed_.clear();
    said_.clear();
}

Book& TheBook() {
    static Book book;
    return book;
}

}  // namespace CoopBossAsk
