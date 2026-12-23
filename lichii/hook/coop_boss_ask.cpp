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

namespace {
// A boss's own start scene (kAskScenes' Appear: Queen Gohma's).
bool IsStart(std::string_view setting) {
    return std::any_of(CoopBossWatch::kAskScenes.begin(), CoopBossWatch::kAskScenes.end(),
                       [&](const auto& s) { return s.key == "Appear" && s.setting == setting; });
}

// The start scene of this boss (empty: it asks none).
std::string_view StartOf(std::string_view actor) {
    for (const auto& s : CoopBossWatch::kAskScenes) {
        if (s.key == "Appear" && CoopBossWatch::SceneOf(actor, s.setting)) return s.setting;
    }
    return {};
}

// boss-start-ask: a scene of one Link only (the Gerudo thief caught him): each game's own, no owner's ask.
bool PerPlayer(const CoopBossWatch::AskScene& s) { return s.key == "Arrest"; }

bool HasPerPlayer(std::string_view actor) {
    return std::any_of(CoopBossWatch::kAskScenes.begin(), CoopBossWatch::kAskScenes.end(), [&](const auto& s) {
        return PerPlayer(s) && CoopBossWatch::SceneOf(actor, s.setting).has_value();
    });
}
}  // namespace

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
    std::erase_if(played_, gone);
    for (const Boss& b : bosses_) {
        if (b.copy) {
            copies_.try_emplace(b.key);
            if (owned_.erase(b.key) != 0 && played_.contains(b.key)) {
                // gohma-start-2: lost with her start just asked: the mark may not have reached every copy (AskOwner).
                starts_[std::string(StartOf(b.actor))].tell = true;
            }
        } else {
            copies_.erase(b.key);  // made ours: its own asks are the owner's now
        }
    }
    if (copies_.empty()) held_since_.clear();
}

void Book::OwnerRose(std::uint64_t key, std::uint64_t now_us) {
    std::lock_guard lock(mutex_);
    // The rise may be her Arrest of our Link alone: her death's mark comes from Gate, which sees the scene's name.
    if (std::any_of(bosses_.begin(), bosses_.end(),
                    [key](const Boss& b) { return b.key == key && HasPerPlayer(b.actor); })) {
        return;
    }
    Owned& o = owned_[key];
    // gohma-start-2: Gate marked this very ask a moment ago: a second mark would bring its copies the scene again.
    if (o.rose_at != 0 && now_us - std::min(now_us, o.rose_at) < kSameAskUs) return;
    o.seq = ++next_seq_;
    o.rose_at = std::max<std::uint64_t>(now_us, 1);
}

std::optional<std::uint32_t> Book::OutFor(std::uint64_t key, std::uint64_t now_us, bool* fresh) {
    std::lock_guard lock(mutex_);
    if (fresh != nullptr) *fresh = false;
    if (!owned_.contains(key) && PlayedHere(key, now_us, kMarkUs) &&
        std::any_of(bosses_.begin(), bosses_.end(), [key](const Boss& b) { return b.key == key && !b.copy; })) {
        // gohma-start-2: made ours right after our game played her start as a copy: the others may not have it.
        owned_[key] = Owned{++next_seq_, std::max<std::uint64_t>(now_us, 1), 0};
        Say("boss ask: a boss made ours right after its start played here: the others are told to play it");
    }
    const auto it = owned_.find(key);
    if (it == owned_.end() || it->second.rose_at == 0 || now_us < it->second.rose_at ||
        now_us - it->second.rose_at >= kMarkUs) {
        return std::nullopt;
    }
    if (it->second.sent != it->second.seq) {
        it->second.sent = it->second.seq;
        if (fresh != nullptr) *fresh = true;
        Say("boss ask: our boss's mark " + std::to_string(it->second.seq) + " goes out on its samples");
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
    Say("boss ask: mark " + std::to_string(seq) + " came from player " + std::to_string(owner) + ", the boss's owner");
    c.asked_at = std::max<std::uint64_t>(now_us, 1);
    c.marked_at = c.asked_at;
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
        const auto b = std::find_if(bosses_.begin(), bosses_.end(), [key](const Boss& x) { return x.key == key; });
        // gohma-start-2: alive, its ask is its start, and our game played that moments ago.
        if (b != bosses_.end() && !b->dead && PlayedHere(key, now_us, kStartPlayedUs)) continue;
        // gohma-start-2: our game took its scene (our glue asked it) shortly before the mark came: it is that ask's.
        if (c.taken_at != 0 && c.taken_at + kMarkUs >= c.asked_at) continue;
        // Its own flag rose since shortly before the owner's ask (the copy asks on its own: nothing to set).
        if (c.rose_at != 0 && c.rose_at + kForceAfterUs >= c.asked_at) {
            continue;
        }
        // boss-start-ask: this ask already let our copy's own request through (it may have waited here long before
        // the owner's ask), or our game played this start alone after kHoldMaxUs: set now, it would play it again.
        if (c.passed_seq == c.seq) continue;
        if (c.played_alone_at != 0 && c.asked_at - std::min(c.asked_at, c.played_alone_at) < kPlayedAloneUs) {
            c.forced = true;
            continue;
        }
        c.forced = true;
        c.forced_at = std::max<std::uint64_t>(now_us, 1);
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
    const bool start = IsStart(setting);
    std::uint64_t played_at = 0;  // gohma-start-2: a start our game played moments ago (0: not)
    bool repeat = false;  // C1: the owner's ask already let a request of this copy through (a repeat: refused)
    std::uint64_t hold_max = kHoldMaxUs;
    for (const Boss& b : bosses_) {
        const auto scene = CoopBossWatch::SceneOf(b.actor, setting);
        if (!scene) continue;
        if (PerPlayer(*scene)) return Verdict::pass;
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
        if (start && PlayedHere(b.key, now_us, kStartPlayedUs)) played_at = played_.find(b.key)->second;
        // fix-twinrova-merge-0144 P1: a DEAD copy's MiddleDemo (the sisters' merge) is held kHoldDeadUs too.
        const std::uint64_t max = scene->key == "MiddleDemo" && b.dead                    ? kHoldDeadUs
                                  : scene->key == "Appear" || scene->key == "MiddleDemo" ? kHoldMaxUs
                                  : b.dead                                                  ? kHoldDeadUs
                                                                                            : kHoldMaxUs;
        hold_max = std::min(hold_max, max);
        const auto c = copies_.find(b.key);
        if (c != copies_.end() && c->second.asked_at != 0 && now_us >= c->second.asked_at &&
            now_us - c->second.asked_at < kOwnerAskUs) {
            Copy& k = c->second;
            // (a start: until our game took it, StartTaken: it may be busy with its own shut-in intro)
            if (!start && k.passed_seq == k.seq && k.passed_at != 0 && now_us >= k.passed_at && now_us - k.passed_at >= kPassUs) {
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
    const auto said = [&](Verdict v, const std::string& why = {}) {
        const std::string tag = std::string(setting) + "/" + std::string(VerdictName(v)) + (why.empty() ? "" : "/why");
        std::uint32_t& n = said_[tag];
        // fix-boss-end-hold-0144: a held request is asked every frame: one line, then one each 600 (about 10 s).
        if (v == Verdict::hold ? n++ == 0 || n % 600 == 0 : ++n <= 3 || n % 100 == 0) {
            Say("boss ask: request '" + std::string(setting) + "' of a boss copy: " + std::string(VerdictName(v)) +
                why + " (" + std::to_string(n) + "x)");
        }
        return v;
    };
    if (played_at != 0) {
        return said(Verdict::hold, ": its start played here " + std::to_string((now_us - played_at) / 1'000'000) +
                                       " s ago, not again");
    }
    if (const auto a = allowed_.find(setting);
        a != allowed_.end() && now_us >= a->second && now_us - a->second < kGlueAskUs) {
        Waited(setting, Verdict::glue_asked, now_us, true);
        return said(Verdict::glue_asked);
    }
    if (owner_asked) {
        if (start) starts_.erase(std::string(setting));
        Waited(setting, Verdict::owner_asked, now_us, true);
        return said(Verdict::owner_asked);
    }
    if (repeat) {
        return said(Verdict::hold);  // C1: a repeat of an ask that went through (a reload, an owner change) waits
    }
    auto [it, fresh] = held_since_.try_emplace(std::string(setting), Held{std::max<std::uint64_t>(now_us, 1)});
    if (!fresh && now_us >= it->second.since && now_us - it->second.since >= hold_max) {
        Waited(setting, Verdict::held_too_long, now_us, false);
        if (start) {
            // boss-start-ask: ours plays it alone now; its owner is told once more, so both games have it.
            bool first = false;
            for (const Boss& b : bosses_) {
                if (!b.copy || !CoopBossWatch::SceneOf(b.actor, setting)) continue;
                const auto c = copies_.find(b.key);
                if (c == copies_.end() || c->second.played_alone_at != 0) continue;
                c->second.played_alone_at = std::max<std::uint64_t>(now_us, 1);
                first = true;
            }
            if (first) starts_[std::string(setting)] = Start{std::max<std::uint64_t>(now_us, 1), 0, false};
        }
        return said(Verdict::held_too_long);
    }
    if (start) starts_[std::string(setting)].held_at = std::max<std::uint64_t>(now_us, 1);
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

std::vector<std::string> Book::AskOwner(std::uint64_t now_us) {
    std::lock_guard lock(mutex_);
    std::vector<std::string> out;
    for (auto& [setting, s] : starts_) {
        if (std::exchange(s.tell, false)) {
            // gohma-start-2: our game played it and its owner may not have it: once, while that is new.
            const bool recent = std::any_of(bosses_.begin(), bosses_.end(), [&, name = std::string_view(setting)](const Boss& b) {
                return b.copy && StartOf(b.actor) == name && PlayedHere(b.key, now_us, kMarkUs);
            });
            if (recent) {
                s.told_at = std::max<std::uint64_t>(now_us, 1);
                out.push_back(setting);
            }
            continue;
        }
        if (s.held_at == 0 || now_us < s.held_at || now_us - s.held_at > kHeldNowUs ||
            (s.told_at != 0 && now_us - std::min(now_us, s.told_at) < kTellOwnerUs)) {
            continue;
        }
        s.told_at = std::max<std::uint64_t>(now_us, 1);
        out.push_back(setting);
    }
    return out;
}

std::vector<Boss> Book::Late(std::uint64_t now_us) {
    std::lock_guard lock(mutex_);
    std::vector<Boss> late;
    for (auto& [key, c] : copies_) {
        if (c.forced_at == 0 || now_us < c.forced_at || now_us - c.forced_at < kForceAfterUs) continue;
        c.forced_at = 0;
        if (c.passed_seq == c.seq || c.asked_at == 0 || now_us - std::min(now_us, c.asked_at) >= kOwnerAskUs) continue;
        const auto b = std::find_if(bosses_.begin(), bosses_.end(), [key](const Boss& x) { return x.key == key; });
        if (b != bosses_.end() && !b->dead) late.push_back(*b);
    }
    return late;
}

bool Book::PlayedHere(std::uint64_t key, std::uint64_t now_us, std::uint64_t within_us) const {
    const auto it = played_.find(key);
    return it != played_.end() && now_us - std::min(now_us, it->second) < within_us;
}

void Book::StartTaken(std::string_view request, std::uint64_t now_us) {
    const std::string_view setting = CoopBossWatch::SettingOf(request);
    std::lock_guard lock(mutex_);
    if (!IsStart(setting)) {
        for (const Boss& b : bosses_) {
            const auto scene = b.copy ? CoopBossWatch::SceneOf(b.actor, setting) : std::nullopt;
            if (scene && !PerPlayer(*scene)) copies_[b.key].taken_at = std::max<std::uint64_t>(now_us, 1);
        }
        return;
    }
    for (const Boss& b : bosses_) {
        if (b.dead || StartOf(b.actor) != setting) continue;
        played_[b.key] = std::max<std::uint64_t>(now_us, 1);
        starts_.erase(std::string(setting));
        if (!b.copy) continue;  // ours: Gate has raised the mark
        const auto c = copies_.find(b.key);
        const bool asked = c != copies_.end() && c->second.asked_at != 0 &&
                           now_us - std::min(now_us, c->second.asked_at) < kOwnerAskUs;
        if (!asked) starts_[std::string(setting)].tell = true;
    }
}

void Book::Reloaded() {
    std::lock_guard lock(mutex_);
    played_.clear();
    for (auto& [key, c] : copies_) c.taken_at = 0;
}

void Book::MarkAgain(std::string_view actor, std::uint64_t now_us) {
    std::lock_guard lock(mutex_);
    for (const Boss& b : bosses_) {
        if (b.copy || b.dead || b.actor != actor) continue;
        Owned& o = owned_[b.key];
        if (o.rose_at != 0 && now_us - std::min(now_us, o.rose_at) < kMarkUs) return;  // still out: it reaches them
        o.seq = ++next_seq_;
        o.rose_at = std::max<std::uint64_t>(now_us, 1);
        Say("boss ask: " + b.actor + ": a late player's game asks its start: told again to play it");
        return;
    }
}

void Book::Busy(std::uint64_t now_us) {
    std::lock_guard lock(mutex_);
    for (const Boss& b : bosses_) {
        if (!b.copy || b.dead || StartOf(b.actor).empty() || PlayedHere(b.key, now_us, kStartPlayedUs)) continue;
        const auto it = copies_.find(b.key);
        if (it == copies_.end()) continue;
        Copy& c = it->second;
        if (c.asked_at == 0 || now_us < c.asked_at || now_us - c.asked_at >= kOwnerAskUs ||
            now_us - c.marked_at >= kHoldMaxUs) {
            continue;
        }
        c.asked_at = now_us;
        c.forced = false;  // (set during the event it may have brought nothing: once more after it)
        c.forced_at = 0;
    }
}

std::optional<std::uint64_t> Book::OursNamed(std::string_view actor) const {
    std::lock_guard lock(mutex_);
    for (const Boss& b : bosses_) {
        if (!b.copy && !b.dead && b.actor == actor) return b.key;
    }
    return std::nullopt;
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
    played_.clear();
    held_since_.clear();
    allowed_.clear();
    starts_.clear();
    said_.clear();
    lines_.clear();
}

Book& TheBook() {
    static Book book;
    return book;
}

}  // namespace CoopBossAsk
