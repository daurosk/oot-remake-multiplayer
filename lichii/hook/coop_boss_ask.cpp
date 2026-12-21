// SPDX-License-Identifier: GPL-3.0-or-later
// design-boss-event-flag-0142: the boss ask rules (coop_boss_ask.h).
#include "coop_boss_ask.h"

#include <algorithm>
#include <cstdlib>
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

void Book::Publish(std::span<const Boss> bosses) {
    std::lock_guard lock(mutex_);
    bosses_.assign(bosses.begin(), bosses.end());
    const auto gone = [&](const auto& e) {
        return std::none_of(bosses_.begin(), bosses_.end(), [&](const Boss& b) { return b.key == e.first; });
    };
    std::erase_if(copies_, gone);
    std::erase_if(owned_, gone);
    for (const Boss& b : bosses_) {
        if (b.copy) {
            copies_.try_emplace(b.key);
            owned_.erase(b.key);
        } else {
            copies_.erase(b.key);  // made ours: its own asks are the owner's now
        }
    }
    if (copies_.empty()) held_since_.clear();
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
}

void Book::CopyRose(std::uint64_t key, std::uint64_t now_us) {
    std::lock_guard lock(mutex_);
    copies_[key].rose_at = std::max<std::uint64_t>(now_us, 1);
}

std::vector<Boss> Book::Due(std::uint64_t now_us) {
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
        c.forced = true;
        const auto b = std::find_if(bosses_.begin(), bosses_.end(), [key](const Boss& x) { return x.key == key; });
        if (b != bosses_.end()) due.push_back(*b);
    }
    return due;
}

Verdict Book::Gate(std::string_view request, std::uint64_t now_us) {
    const std::string_view setting = CoopBossWatch::SettingOf(request);
    // design-rogue-bosses B0: a Trial run's mini-boss never plays its Appear, Die or Arrest scene (no story moves).
    if (CoopRogueBoss::TheRegistry().RefusesScene(setting)) return Verdict::trial_refused;
    std::lock_guard lock(mutex_);
    bool copy_here = false;
    bool owner_asked = false;
    bool repeat = false;  // C1: the owner's ask already let a request of this copy through (a repeat: refused)
    std::uint64_t hold_max = kHoldMaxUs;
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
        copy_here = true;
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
    if (!copy_here) return Verdict::pass;
    if (const auto a = allowed_.find(setting);
        a != allowed_.end() && now_us >= a->second && now_us - a->second < kGlueAskUs) {
        Waited(setting, Verdict::glue_asked, now_us, true);
        return Verdict::glue_asked;  // (no line of its own: the glue's line says it)
    }
    const auto said = [&](Verdict v) {
        const std::string tag = std::string(setting) + "/" + std::string(VerdictName(v));
        std::uint32_t& n = said_[tag];
        // fix-boss-end-hold-0144: a held request is asked every frame: one line, then one each 600 (about 10 s).
        if (v == Verdict::hold ? n++ == 0 || n % 600 == 0 : ++n <= 3 || n % 100 == 0) {
            Say("boss ask: request '" + std::string(setting) + "' of a boss copy: " + std::string(VerdictName(v)) +
                " (" + std::to_string(n) + "x)");
        }
        return v;
    };
    if (owner_asked) {
        Waited(setting, Verdict::owner_asked, now_us, true);
        return said(Verdict::owner_asked);
    }
    if (repeat) {
        return said(Verdict::hold);  // C1: a repeat of an ask that went through (a reload, an owner change) waits
    }
    auto [it, fresh] = held_since_.try_emplace(std::string(setting), Held{std::max<std::uint64_t>(now_us, 1)});
    if (!fresh && now_us >= it->second.since && now_us - it->second.since >= hold_max) {
        Waited(setting, Verdict::held_too_long, now_us, false);
        return said(Verdict::held_too_long);
    }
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

void Book::Forget() {
    std::lock_guard lock(mutex_);
    bosses_.clear();
    copies_.clear();
    owned_.clear();
    held_since_.clear();
    allowed_.clear();
    said_.clear();
    lines_.clear();
}

Book& TheBook() {
    static Book book;
    return book;
}

}  // namespace CoopBossAsk
