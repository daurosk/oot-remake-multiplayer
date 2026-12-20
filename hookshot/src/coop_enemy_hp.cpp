// design-enemy-health-display phase 0: the probe (coop_enemy_hp.h).
#include "coop_enemy_hp.h"

#include <algorithm>
#include <cstring>
#include <utility>

#include "coop_boss_native.h"
#include "coop_fairy.h"
#include "coop_puppet.h"

namespace CoopEnemyHp {

std::int32_t Eff(std::int32_t raw, int pct) {
    if (raw <= 0) return raw;
    const std::int64_t p = pct <= 0 ? 100 : pct;
    return static_cast<std::int32_t>((static_cast<std::int64_t>(raw) * p + 99) / 100);
}

std::optional<Hearts> HeartsFor(std::int32_t eff_life, std::int32_t eff_max) {
    if (eff_max <= 0) return std::nullopt;
    constexpr std::int64_t kFull = static_cast<std::int64_t>(kPointsPerHeart) * kMaxHearts;
    Hearts h;
    h.per = static_cast<int>(std::max<std::int64_t>(1, (eff_max + kFull - 1) / kFull));
    const std::int64_t heart = 4LL * h.per;
    h.hearts = static_cast<int>(std::clamp<std::int64_t>((eff_max + heart - 1) / heart, 1, kMaxHearts));
    const std::int64_t q = eff_life <= 0 ? 0 : (eff_life + h.per - 1) / h.per;
    h.quarters = static_cast<int>(std::clamp<std::int64_t>(q, 0, 4LL * h.hearts));
    return h;
}

std::vector<int> HeartQuarters(const Hearts& h) {
    std::vector<int> out;
    for (int i = 0; i < h.hearts; ++i) out.push_back(std::clamp(h.quarters - 4 * i, 0, 4));
    return out;
}

std::string_view HideName(Hide h) {
    switch (h) {
    case Hide::unlock: return "unlock";
    case Hide::dead: return "dead";
    case Hide::unload: return "unload";
    case Hide::no_actor: return "no-actor";
    case Hide::no_life: return "no-life";
    case Hide::player: return "player";
    case Hide::menu: return "menu";
    case Hide::no_part: return "no-part";
    }
    return "?";
}

bool PlayerName(std::string_view name) {
    for (const std::string_view p : {"CoopForm", "CoopPuppet_", "CoopNative_"}) {
        if (name.starts_with(p)) return true;
    }
    return false;
}

std::optional<std::string> Guesses::Kind(std::string_view name, std::int32_t max, int pct) {
    if (kinds_.size() >= kMaxKinds || max <= 0 ||
        std::find(kinds_.begin(), kinds_.end(), name) != kinds_.end()) {
        return std::nullopt;
    }
    kinds_.emplace_back(name);
    const std::int32_t eff = Eff(max, pct);
    const auto h = HeartsFor(eff, eff);
    if (!h) return std::nullopt;
    return "enemy-hp guess: kPointsPerHeart=" + std::to_string(kPointsPerHeart) + ": " + std::string(name) +
           " max=" + std::to_string(max) + " pct=" + std::to_string(pct <= 0 ? 100 : pct) + " -> " +
           std::to_string(eff) + " points as " + std::to_string(h->hearts) + " hearts x" + std::to_string(h->per) +
           " (confirm or overturn: the 'enemy-hp: show " + std::string(name) +
           " life=N' lines before and after one sword hit; " + std::to_string(kPointsPerHeart) +
           " points a hit = 1 heart a hit)";
}

std::optional<std::string> Guesses::Owner(std::string_view name, std::int32_t life) {
    if (owner_said_) return std::nullopt;
    owner_said_ = true;
    return "enemy-hp guess: owner_life fresh within one sample: " + std::string(name) +
           " src=owner life=" + std::to_string(life) +
           " (confirm or overturn: the owner's own 'enemy-hp: show " + std::string(name) +
           " ... src=own' line after the same hit in the same 2-player session, at most one sample apart)";
}

void Probe::Say(std::vector<std::string>& out, std::string line) {
    if (lines_ >= kMaxLines) return;
    ++lines_;
    out.push_back("enemy-hp: " + std::move(line));
}

void Probe::Hidden(std::vector<std::string>& out, Hide why) {
    Say(out, "hide " + std::string(HideName(why)));
}

void Probe::Clear() {
    id_.reset();
    shown_ = had_actor_ = had_life_ = no_actor_said_ = no_part_said_ = false;
    last_.reset();
    last_owner_ = false;
    name_.clear();
    linger_until_.reset();
}

std::vector<std::string> Probe::Frame(std::uint64_t now_ms, bool menu, std::optional<std::uint32_t> lock,
                                      const std::function<Look(std::uint32_t id)>& look) {
    std::vector<std::string> out;
    if (gone_ && lock != gone_) gone_.reset();  // (the lock left the target whose hide was said)
    if (menu) {
        if (shown_) Hidden(out, Hide::menu);
        Clear();  // (a lock that outlives the menu shows again after it)
        return out;
    }
    if (lock && lock == gone_) return out;
    if (lock && lock != id_) {
        Clear();  // a new target (the old one is replaced, no hide line)
        id_ = lock;
    } else if (lock) {
        if (linger_until_ && linger_why_ == Hide::unlock) linger_until_.reset();  // (locked again)
    } else if (!id_) {
        return out;  // no lock, nothing kept
    } else if (!shown_) {
        Clear();  // unlocked from a target that never showed (no-actor, player): nothing to hide
        return out;
    } else if (!linger_until_) {
        linger_until_ = now_ms + kLingerMs;
        linger_why_ = Hide::unlock;
    }
    const std::uint32_t id = *id_;
    const Look l = look(id);
    if (!l.found) {
        if (had_actor_) {
            if (shown_) Hidden(out, Hide::unload);
            Clear();
            gone_ = lock;
        } else if (!no_actor_said_) {
            no_actor_said_ = true;
            Hidden(out, Hide::no_actor);
        }
        return out;
    }
    had_actor_ = true;
    name_ = l.name;
    if (l.player) {
        Hidden(out, Hide::player);
        Clear();
        gone_ = lock;
        return out;
    }
    const bool readable = l.life && l.life->max > 0;
    if (!readable) {
        if (!shown_) {
            shown_ = true;
            Say(out, "show " + l.name + " life=- max=- src=none");
        } else if (had_life_) {
            Hidden(out, Hide::no_life);
            Clear();
            gone_ = lock;
            return out;
        }
        Expire(out, now_ms, lock);
        return out;
    }
    const Life now = *l.life;
    if (!shown_ || !last_ || last_->life != now.life || last_->max != now.max || last_owner_ != l.owner) {
        Say(out, "show " + l.name + " life=" + std::to_string(now.life) + " max=" + std::to_string(now.max) +
                     (l.owner ? " src=owner" : " src=own"));
        shown_ = true;
        if (last_ && last_->life <= 0 && now.life > 0 && linger_until_ && linger_why_ == Hide::dead) {
            linger_until_.reset();  // (a refill: alive again)
        }
    }
    had_life_ = true;
    last_ = now;
    last_owner_ = l.owner;
    if (now.life <= 0 && !linger_until_) {
        linger_until_ = now_ms + kLingerMs;
        linger_why_ = Hide::dead;
    }
    Expire(out, now_ms, lock);
    return out;
}

std::optional<Probe::Showing> Probe::Shown() const {
    if (!id_ || !shown_ || !had_life_ || !last_) return std::nullopt;
    return Showing{*id_, *last_, name_, last_owner_};
}

void Probe::NoPart(std::vector<std::string>& out, bool no_part) {
    if (!no_part || no_part_said_ || !Shown()) return;
    no_part_said_ = true;
    Hidden(out, Hide::no_part);
}

void Probe::Expire(std::vector<std::string>& out, std::uint64_t now_ms, std::optional<std::uint32_t> lock) {
    if (!linger_until_ || now_ms < *linger_until_) return;
    Hidden(out, linger_why_);
    Clear();
    gone_ = lock;  // (a lock still on a dead target: no new show)
}

std::optional<Life> ReadLife(CoopPuppet::Guest& guest, std::uint64_t actor) {
    std::uint64_t table = 0, component = 0, value = 0, max_value = 0;
    Life r;
    if (actor == 0 || !guest.Read(actor + CoopBossNative::addr::kActorComponents, &table, sizeof table) ||
        table == 0 || !guest.Read(table + CoopBossNative::addr::kComponentLife, &component, sizeof component) ||
        component == 0 || !guest.Read(component + kLifeValue, &value, sizeof value) || value == 0 ||
        !guest.Read(value + kEntryValue, &r.life, sizeof r.life) ||
        !guest.Read(component + kLifeMax, &max_value, sizeof max_value) || max_value == 0 ||
        !guest.Read(max_value + kEntryValue, &r.max, sizeof r.max)) {
        return std::nullopt;
    }
    r.component = component;
    return r;
}

Look LookAt(CoopPuppet::Guest& guest, std::uint64_t main_base, CoopFairy::IdActor& find, std::uint32_t id,
            std::uint64_t frame, const LookHelp& help) {
    Look l;
    const std::uint64_t actor = find.Find(guest, main_base, id, frame, kFindEveryFrames).actor;
    if (actor == 0 || !CoopFairy::ActorPresent(guest, actor)) return l;  // (a walk takes any state: unload)
    l.found = true;
    std::uint64_t text = 0;
    char name[48] = {};
    if (guest.Read(actor + CoopFairy::addr::kActorName, &text, sizeof text) && text != 0 &&
        guest.Read(text, name, sizeof name - 1)) {
        name[sizeof name - 1] = 0;
        l.name = name;
    }
    if (l.name.empty()) l.name = "?";
    if (PlayerName(l.name) || (help.player && help.player(actor))) {
        l.player = true;  // (phase 2: hide player; its life is never read)
        return l;
    }
    l.life = ReadLife(guest, actor);
    if (l.life && help.owner_life) {
        if (const auto owner = help.owner_life(l.life->component)) {
            l.life->life = *owner;  // (a boss copy: its owner's life, never the held copy's)
            l.owner = true;
        }
    }
    return l;
}

}  // namespace CoopEnemyHp
