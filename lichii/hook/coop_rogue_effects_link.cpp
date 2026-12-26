// SPDX-License-Identifier: GPL-3.0-or-later
//
// The Link-side rows' pure rules (coop_rogue_effects_link.h).
#include "coop_rogue_effects_link.h"

#include "coop_rogue_combos.h"

#include <algorithm>
#include <utility>

namespace CoopRogueEffectsLink {
namespace {

namespace ra = CoopRogueArsenal;

std::uint32_t Permille(std::uint32_t ms, std::uint32_t permille) {
    return static_cast<std::uint32_t>(static_cast<std::uint64_t>(ms) * permille / 1000);
}

}  // namespace

std::uint32_t LookLife(std::string_view key) {
    return key.starts_with("Coop_Power_FireFeet") ? kFireFeetLifeMs : kLookLifeMs;
}

std::uint32_t SoundLife(std::string_view key) {
    const bool tune = key.starts_with("Healing_") || key.starts_with("NayruLove_") || key == kStepSound ||
                      key == "DinFire_Shoot";
    return tune ? kSoundTuneLifeMs : kSoundLifeMs;
}

std::uint32_t Mods::Cooldown(std::uint32_t ms) const {
    return Permille(ms, haste_permille);
}

std::uint32_t Mods::WardCooldown(std::uint32_t ms) const {
    return Permille(ms, std::max(haste_permille, kWardFloorPermille));
}

std::uint32_t Mods::MakePermille() const {
    return Permille(haste_permille, bloom_permille);
}

Mods Capped(Mods m) {
    m.might_pct = std::min(m.might_pct, kMightMostPct);
    m.fortitude_pct = std::max(m.fortitude_pct, kFortitudeLeastPct);
    m.haste_permille = std::max(m.haste_permille, kHasteLeastPermille);
    m.bloom_permille = std::max(m.bloom_permille, kBloomLeastPermille);
    m.stride_pct = std::min(m.stride_pct, kStrideMostPct);
    return m;
}

Loadout::Owned* Loadout::Find(std::string_view id) {
    for (Owned& o : owned_) {
        if (o.row->id == id) {
            return &o;
        }
    }
    return nullptr;
}

const Loadout::Owned* Loadout::Find(std::string_view id) const {
    for (const Owned& o : owned_) {
        if (o.row->id == id) {
            return &o;
        }
    }
    return nullptr;
}

Loadout::Armed Loadout::Arm(std::string_view id, int level) {
    const Row* row = ra::Find(id);
    if (row == nullptr) {
        return Armed::unknown;
    }
    if ((row->block == ra::Block::make || row->block == ra::Block::area) && !ra::LinkSideToo(*row)) {
        return Armed::make;  // (P2: a make combo with its own ward owns that ward here, its fires are the Runner's;
                             // cool-abilities P2: fairy_guardian's heal is here, its fairy the Runner's)
    }
    if (!(row->live || row->trial)) {
        return Armed::not_live;  // (a trial row: the dev command's, never offered by the pick)
    }
    if (Owned* o = Find(id)) {
        o->level = ra::ClampLevel(*row, level);  // (its timer runs on)
        return Armed::ok;
    }
    owned_.push_back(Owned{row, ra::ClampLevel(*row, level), std::nullopt});
    if (id == "embrace") {
        embrace_new_ = true;
    }
    return Armed::ok;
}

void Loadout::Disarm() {
    owned_.clear();
    wave_ = false;
    step_ready_ = false;
    stepped_ = false;
    if (ward_on_) {
        ward_until_ = 0;  // ends at the next Step
    }
}

void Loadout::Disarm(std::string_view id) {
    std::erase_if(owned_, [id](const Owned& o) { return o.row->id == id; });
    if (id == "farores_step") {
        step_ready_ = false;
        stepped_ = false;
    }
}

int Loadout::Level(std::string_view id) const {
    const Owned* o = Find(id);
    return o == nullptr ? 0 : o->level;
}

Mods Loadout::mods() const {
    Mods m;
    for (const Owned& o : owned_) {
        const Row& r = *o.row;
        if (r.id == "might") {
            m.might_pct = ra::At(r, r.pct, o.level);
        } else if (r.id == "fortitude") {
            m.fortitude_pct = ra::At(r, r.amount, o.level);
        } else if (r.id == "haste" || r.id == "blazing_stride" || r.id == "chu_stampede") {
            // (a combo keeps the timers of the haste it replaced)
            m.haste_permille = ra::At(r, r.amount, o.level);
        } else if (r.id == "bloom") {
            m.bloom_extra = ra::At(r, r.count, o.level);
            m.bloom_permille = ra::At(r, r.amount, o.level);
        } else if (r.id == "heart_vessel") {
            m.vessel_quarters = static_cast<std::int32_t>(ra::At(r, r.amount, o.level)) * 4;
        } else if (r.id == "magic_font") {
            m.font_pct += ra::At(r, r.amount, o.level);
            m.font_every_ms = ra::At(r, r.cooldown_ms, o.level);
        } else if (r.id == "kit_magic") {   // (Magic Font's own step, both at once: their period is one, rogue_effects_link_test)
            m.font_pct += ra::At(r, r.amount, o.level);
            m.font_every_ms = ra::At(r, r.cooldown_ms, o.level);
        } else if (r.id == "iron_hide") {
            m.might_pct = ra::At(r, r.pct, o.level);
            m.fortitude_pct = ra::At(r, r.amount, o.level);
            m.iron_every = r.every_nth;
        } else if (r.id == "embrace") {
            m.embrace = true;
            m.vessel_quarters = static_cast<std::int32_t>(ra::At(r, r.amount, o.level)) * 4;  // (the vessel's stay)
        } else if (r.id == "magnet") {
            m.magnet_dm = ra::At(r, r.amount, o.level);
        } else if (r.id == "swiftness") {
            m.stride_pct = ra::At(r, r.amount, o.level);
        } else if (r.id == "ice_arrow") {
            m.frost_pct = ra::At(r, r.pct, o.level);
        } else if (r.id == "sure_footing") {
            m.hit_levels = static_cast<int>(ra::At(r, r.amount, o.level));
        } else if (r.id == "full_stride") {
            m.full_stride_ms = ra::At(r, r.amount, o.level);
        } else if (r.id == "goron_tumble") {
            m.tumble_ms = ra::At(r, r.cooldown_ms, o.level);
            m.tumble_dm = r.touch_dm;
        }
    }
    std::int32_t vessel = 0;
    for (const Bonus& b : bonus_) {
        m.might_pct = m.might_pct * b.might_pct / 100;
        m.fortitude_pct = m.fortitude_pct * b.fortitude_pct / 100;
        m.haste_permille = Permille(m.haste_permille, b.haste_permille);
        m.stride_pct = m.stride_pct * b.stride_pct / 100;
        vessel += b.vessel_quarters;
    }
    m.vessel_quarters += std::clamp(vessel, 0, kBonusVesselMost);
    return Capped(m);
}

std::string Loadout::Show() const {
    std::string out;
    for (const Owned& o : owned_) {
        out += (out.empty() ? "" : ", ") + std::string(o.row->id) + " " + std::to_string(o.level);
    }
    return out;
}

void Loadout::Rearm(std::uint64_t now_ms) {
    for (Owned& o : owned_) {
        o.last = now_ms;
    }
    font_last_ = now_ms;
    if (ward_on_) {
        ward_until_ = 0;  // ends at the next Step (its look went with the scene)
        ward_own_ = false;  // ... with no sound in the new one
    }
}

bool Loadout::Due(const Owned& o, std::uint64_t now_ms, std::uint32_t cooldown) const {
    return !o.last || now_ms - *o.last >= cooldown;
}

void Loadout::StartWard(Orders& out, std::uint64_t now_ms, std::uint32_t ms, bool own) {
    if (ms == 0) {
        return;
    }
    if (own && !std::exchange(ward_own_, true)) {  // (one made longer: cast already)
        out.keys.push_back(kWardStartKey);
        out.sounds.push_back(kWardStartSound);
    }
    ward_until_ = std::max(ward_on_ ? ward_until_ : 0, now_ms + ms);
    ward_on_ = true;
    out.ward_up_ms = static_cast<std::uint32_t>(ward_until_ - now_ms);
    out.ward_end = false;
}

Orders Loadout::Step(std::uint64_t now_ms, const Hold& hold, const std::optional<Vitals>& vitals) {
    Orders out;
    const Mods m = mods();
    // The party's pause holds the world: a ward up keeps the time it had left (0: Rearm ended it).
    const std::uint64_t before = std::exchange(step_ms_, now_ms);
    if (hold.party && ward_on_ && ward_until_ != 0 && before != 0 && now_ms > before) {
        ward_until_ += now_ms - before;
        out.ward_moved = true;
    }
    // Else a ward up ends on its time, held or not.
    if (ward_on_ && now_ms >= ward_until_) {
        ward_on_ = false;
        ward_until_ = 0;
        out.ward_end = true;
        if (std::exchange(ward_own_, false)) {
            out.sounds.push_back(kWardEndSound);
        }
    }
    std::optional<Vitals> v = vitals;
    if (v && v->max <= 0) {
        v.reset();  // (no Life component read: nothing written)
    }
    step_ready_ = false;  // (farores_step: set again below while owned and due)
    // (hearts taken back do not wait for the revive; a Heart Vessel never fills a downed Link, nor touches a dead one)
    const bool take_back = hold.OnlyDowned() && v && v->life > 0 && m.vessel_quarters < vessel_target_;
    if (hold.Any() && !take_back) {
        return out;  // (a held wave's gift waits)
    }
    // Heart Vessel: what is in force follows the level (filled on the pick), and goes when the row goes.
    if (v && m.vessel_quarters != vessel_target_) {
        if (m.vessel_quarters > vessel_target_) {
            const std::int32_t add = std::clamp(m.vessel_quarters - vessel_target_, 0, kMostQuarters - v->max);
            v->max += add;
            vessel_ += add;
            v->life = v->max;
            out.keys.push_back(kHealFullKey);  // (fix-trial-effects-show-0152: the fill shows the game's heal look)
            out.sounds.push_back(kHealFullSound);
            out.lines.push_back("heart_vessel: " + std::to_string(add) + " quarter(s) more, max " +
                                std::to_string(v->max) + ", filled");
        } else {
            const std::int32_t back = std::min(vessel_, vessel_target_ - m.vessel_quarters);
            const std::int32_t to = std::max(kLeastQuarters, v->max - back);
            vessel_ -= v->max - std::min(v->max, to);
            v->max = std::min(v->max, to);
            v->life = std::min(v->life, v->max);
            out.lines.push_back("heart_vessel: max back to " + std::to_string(v->max));
        }
        if (m.vessel_quarters == 0) {
            vessel_ = 0;
        }
        vessel_target_ = m.vessel_quarters;
        out.max = v->max;
        out.life = v->life;
    }
    if (hold.Any()) {
        return out;  // (down: the hearts taken back were all)
    }
    for (Owned& o : owned_) {
        const Row& r = *o.row;
        if (hold.in_form && !CoopRogueEffects::FiresInForm(r)) {
            continue;  // (phase C: a row on Link's own body rests in a form, its timer kept)
        }
        if (r.id == "nayrus_ward") {
            if (Due(o, now_ms, m.WardCooldown(ra::At(r, r.cooldown_ms, o.level)))) {
                o.last = now_ms;
                StartWard(out, now_ms, ra::At(r, r.amount, o.level), true);
                out.lines.push_back("nayrus_ward: up " + std::to_string(ra::At(r, r.amount, o.level)) + " ms (level " +
                                    std::to_string(o.level) + ")");
            }
        } else if (r.ward_every_ms[0] != 0) {
            // P2: a make combo's own ward (ward_breaker, goddess_wrath), with its looks. Phase C: a ward is Link's own
            // body, so none starts in a form (one would also take the form death's lethal loss: OnOurLink).
            if (!hold.in_form && Due(o, now_ms, m.WardCooldown(ra::At(r, r.ward_every_ms, o.level)))) {
                o.last = now_ms;
                StartWard(out, now_ms, ra::At(r, r.ward_ms, o.level), true);
                for (const std::string_view k : r.ward_looks) {
                    if (!k.empty()) {
                        out.keys.push_back(k);
                    }
                }
                out.lines.push_back(std::string(r.id) + ": ward up " + std::to_string(ra::At(r, r.ward_ms, o.level)) +
                                    " ms");
            }
        } else if (r.id == "farores_step") {
            // cool-abilities P2: the Life step dropped one enemy hit (Stepped): the ward and Farore's look now, and
            // the cooldown from here; ready again once it passed.
            if (std::exchange(stepped_, false)) {
                o.last = now_ms;
                const std::uint32_t ward = ra::At(r, r.ward_ms, o.level);
                StartWard(out, now_ms, ward);
                out.keys.push_back(kStepKey);
                out.sounds.push_back(kStepSound);
                out.lines.push_back("farores_step: a hit dodged, ward " + std::to_string(ward) + " ms (level " +
                                    std::to_string(o.level) + ")");
            }
            step_ready_ = Due(o, now_ms, m.Cooldown(ra::At(r, r.cooldown_ms, o.level)));
        } else if (r.id == "fairys_favor" || r.id == "fairy_fountain" || r.id == "fairy_guardian") {
            if (!v || v->life <= 0 || v->life >= v->max || !Due(o, now_ms, m.Cooldown(ra::At(r, r.cooldown_ms, o.level)))) {
                continue;  // (full: it waits, the timer kept ready)
            }
            o.last = now_ms;
            const std::int32_t heal =
                std::min<std::int32_t>(static_cast<std::int32_t>(ra::At(r, r.amount, o.level)), v->max - v->life);
            v->life += heal;
            out.life = v->life;
            out.keys.push_back(v->life >= v->max ? kHealFullKey : kHealKey);
            out.sounds.push_back(kHealSound);
            out.lines.push_back(std::string(r.id) + ": +" + std::to_string(heal) + " quarter(s), life " +
                                std::to_string(v->life) + " of " + std::to_string(v->max));
            if (const std::uint32_t ward = ra::At(r, r.ward_ms, o.level); ward != 0 && !hold.in_form) {
                StartWard(out, now_ms, ward);  // (P2b fairy_fountain: the ward comes with every heal)
            }
        }
    }
    if (const Owned* e = Find("embrace")) {
        if (wave_) {
            embrace_new_ = true;  // (P2b: once per wave)
        }
        if (std::exchange(embraced_, false)) {
            const Row& r = *e->row;
            StartWard(out, now_ms, ra::At(r, r.ward_ms, e->level));
            out.keys.push_back(kHealFullKey);
            out.sounds.push_back(kHealFullSound);
            std::string what = "embrace: a killing blow turned, ward " + std::to_string(ra::At(r, r.ward_ms, e->level)) + " ms";
            if (v && v->life < CoopRogueCombos::kEmbraceQuarters) {
                v->life = std::min(v->max, CoopRogueCombos::kEmbraceQuarters);
                out.life = v->life;
                what += ", life " + std::to_string(v->life);
            }
            out.lines.push_back(what);
        }
    } else {
        embraced_ = false;
        embrace_new_ = false;
    }
    if (std::exchange(wave_, false)) {
        if (const Owned* o = Find("great_fairys_gift")) {
            const Row& r = *o->row;
            out.keys.push_back(kMagicFullKey);
            out.sounds.push_back(kMagicFullSound);
            std::string what = "great_fairys_gift: wave";
            if (v && v->mp && v->mp_max && *v->mp_max > 0) {
                const auto add = std::max<std::int32_t>(
                    1, static_cast<std::int32_t>(static_cast<std::int64_t>(*v->mp_max) * ra::At(r, r.amount, o->level) / 100));
                const std::int32_t to = std::min(*v->mp_max, *v->mp + add);
                if (to != *v->mp) {
                    v->mp = to;
                    out.mp = to;
                }
                what += ", magic " + std::to_string(*v->mp) + " of " + std::to_string(*v->mp_max);
            } else {
                what += ", no magic to fill";
            }
            const std::uint32_t ward = ra::At(r, r.ward_ms, o->level);
            if (ward != 0 && !hold.in_form) {
                StartWard(out, now_ms, ward);
                what += ", ward " + std::to_string(ward) + " ms";
            }
            out.lines.push_back(what);
        }
    }
    if (m.font_every_ms != 0) {
        if (!font_last_) {
            font_last_ = now_ms;  // (counts from its pick)
        } else if (now_ms - *font_last_ >= m.font_every_ms) {
            font_last_ = now_ms;
            if (v && v->mp && v->mp_max && *v->mp_max > 0 && *v->mp < *v->mp_max) {
                const auto add = std::max<std::int32_t>(
                    1, static_cast<std::int32_t>(static_cast<std::int64_t>(*v->mp_max) * m.font_pct / 100));
                v->mp = std::min(*v->mp_max, *v->mp + add);
                out.mp = v->mp;
                out.keys.push_back(kMagicKey);  // (fix-trial-effects-show-0152: each fill shows the game's magic glow)
            }
        }
    } else {
        font_last_.reset();
    }
    return out;
}

std::int32_t Taken(std::int32_t sum, std::uint32_t pct, std::int32_t& carry) {
    if (sum <= 0 || pct == 100) {
        return sum;
    }
    const std::int64_t total = static_cast<std::int64_t>(sum) * pct + std::clamp(carry, 0, 99);
    carry = static_cast<std::int32_t>(total % 100);
    return static_cast<std::int32_t>(std::min<std::int64_t>(total / 100, 2147483647));
}

}  // namespace CoopRogueEffectsLink
