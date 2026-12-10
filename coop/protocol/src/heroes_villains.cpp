// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop/protocol/heroes_villains.hpp"

#include <algorithm>
#include <charconv>
#include <string>

namespace coop::protocol {

namespace {
// A whole decimal number clamped to lo..hi, else `keep`.
template <typename T>
T number_or(const std::string& v, T lo, T hi, T keep) {
  unsigned n = 0;
  const char* end = v.data() + v.size();
  auto [p, ec] = std::from_chars(v.data(), end, n);
  if (v.empty() || ec != std::errc{} || p != end) return keep;
  return static_cast<T>(std::clamp<unsigned>(n, lo, hi));
}
std::uint8_t count_or(const std::string& v, std::uint8_t lo, std::uint8_t hi, std::uint8_t keep) {
  if (v == "unlimited") return kHvUnlimited;
  return number_or<std::uint8_t>(v, lo, hi, keep);
}
// hv_malice: "off", or "start,seconds,loss%,hit%" (a part missing or not a number keeps its default).
void malice_of(const std::string& v, HvSettings& s) {
  s.malice = v != "off";
  if (!s.malice) return;
  std::size_t from = 0;
  for (int i = 0; i < 4 && from <= v.size(); ++i) {
    const std::size_t comma = std::min(v.find(',', from), v.size());
    const std::string part = v.substr(from, comma - from);
    if (i == 0) s.malice_start = number_or<std::uint8_t>(part, 0, 3, s.malice_start);
    if (i == 1) s.malice_s = number_or<std::uint16_t>(part, 0, 600, s.malice_s);
    if (i == 2) s.malice_loss_pct = number_or<std::uint8_t>(part, 0, 200, s.malice_loss_pct);
    if (i == 3) s.malice_hit_pct = number_or<std::uint8_t>(part, 0, 100, s.malice_hit_pct);
    from = comma + 1;
  }
}
void more_of(const std::string& v, HvSettings& s) {
  std::size_t from = 0;
  while (from <= v.size()) {
    const std::size_t comma = std::min(v.find(',', from), v.size());
    const std::string word = v.substr(from, comma - from);
    if (word == "navi") s.navi_look = true;
    if (word == "area") s.round_area = true;
    if (word == "swap") s.swap_sides = true;
    if (word == "norefill") s.banish_hearts = false;
    if (word == "noscore") s.score = false;
    if (word == "nofanfare") s.fanfare = false;
    from = comma + 1;
  }
}
std::string more_text(const HvSettings& s) {
  std::string out;
  const auto word = [&](bool say, const char* w) {
    if (say) out += (out.empty() ? "" : ",") + std::string(w);
  };
  word(s.navi_look, "navi");
  word(s.round_area, "area");
  word(s.swap_sides, "swap");
  word(!s.banish_hearts, "norefill");
  word(!s.score, "noscore");
  word(!s.fanfare, "nofanfare");
  return out;
}
std::string malice_text(const HvSettings& s) {
  if (!s.malice) return "off";
  return std::to_string(s.malice_start) + ',' + std::to_string(s.malice_s) + ',' +
         std::to_string(s.malice_loss_pct) + ',' + std::to_string(s.malice_hit_pct);
}
}  // namespace

HvSettings hv_settings_of(const std::vector<ModSetting>& settings) {
  HvSettings s;
  for (const ModSetting& e : settings) {
    if (e.mod_id != kHvModId) continue;
    const std::string& k = e.key;
    const std::string& v = e.value;
    if (k == "heroes_villains") {
      s.on = v == "on";
    } else if (k == "hv_villains") {
      s.villains = v == "auto" ? std::uint8_t{0} : number_or<std::uint8_t>(v, 1, kMaxPlayers - 1, s.villains);
    } else if (k == "hv_villain_lives") {
      s.villain_lives = count_or(v, 1, 20, s.villain_lives);
    } else if (k == "hv_hero_respawns") {
      s.hero_respawns = count_or(v, 0, 20, s.hero_respawns);
    } else if (k == "hv_bonus_pct") {
      s.bonus_pct = number_or<std::uint16_t>(v, 0, 400, s.bonus_pct);
    } else if (k == "hv_friendly_fire") {
      s.friendly_fire = v == "on";
    } else if (k == "hv_rounds") {
      s.rounds = v == "on";
    } else if (k == "hv_round_goal") {
      s.goal = v == "banish" ? RoundGoal::banish : RoundGoal::survive;
    } else if (k == "hv_round_min") {
      s.round_min = number_or<std::uint8_t>(v, 2, 60, s.round_min);
    } else if (k == "hv_eject_s") {
      s.eject_s = number_or<std::uint8_t>(v, 0, 60, s.eject_s);
    } else if (k == "hv_leave_s") {
      s.leave_s = number_or<std::uint8_t>(v, 0, 30, s.leave_s);
    } else if (k == "hv_hop_s") {
      s.hop_s = number_or<std::uint8_t>(v, 0, 30, s.hop_s);
    } else if (k == "hv_near_m") {
      s.near_m = number_or<std::uint8_t>(v, 0, 30, s.near_m);
    } else if (k == "hv_see_heroes") {
      s.see_heroes = v == "on";
    } else if (k == "hv_infection") {
      s.infection = v == "on";
    } else if (k == "hv_ambush") {
      s.ambush = v != "off";
    } else if (k == "hv_lock_s") {
      s.lock_s = number_or<std::uint8_t>(v, 0, 30, s.lock_s);
    } else if (k == "hv_engaged") {
      s.engaged = v == "chasing" ? HvEngaged::chasing : HvEngaged::noticed;
    } else if (k == "hv_protect") {
      s.protect = v != "off";
    } else if (k == "hv_grace_s") {
      s.grace_s = number_or<std::uint8_t>(v, 0, 10, s.grace_s);
    } else if (k == "hv_warn") {
      s.warn = v == "off" ? HvWarn::off : v == "glow" ? HvWarn::glow : HvWarn::sound;
    } else if (k == "hv_windup_s") {
      s.windup_s = number_or<std::uint8_t>(v, 0, 3, s.windup_s);
    } else if (k == "hv_more") {
      more_of(v, s);
    } else if (k == "hv_malice") {
      malice_of(v, s);
    } else if (k == "hv_sides") {
      s.host_sides = v == "host";
    } else if (k == "hv_show_names") {
      // "on" and "off": the setting when it was a switch.
      if (v == "always" || v == "on") {
        s.show_names = HvNames::always;
      } else if (v == "never" || v == "off") {
        s.show_names = HvNames::never;
      } else if (v == "after_hit") {
        s.show_names = HvNames::after_hit;
      }
    }
  }
  return s;
}

std::vector<ModSetting> hv_setting_entries(const HvSettings& s) {
  const std::string id(kHvModId);
  auto onoff = [](bool b) { return std::string(b ? "on" : "off"); };
  auto count = [](std::uint8_t n) { return n == kHvUnlimited ? std::string("unlimited") : std::to_string(n); };
  std::vector<ModSetting> out = {
      {id, "heroes_villains", onoff(s.on)},
      {id, "hv_villains", s.villains == 0 ? std::string("auto") : std::to_string(s.villains)},
      {id, "hv_villain_lives", count(s.villain_lives)},
      {id, "hv_bonus_pct", std::to_string(s.bonus_pct)},
      {id, "hv_friendly_fire", onoff(s.friendly_fire)},
      {id, "hv_rounds", onoff(s.rounds)},
      {id, "hv_round_goal", s.goal == RoundGoal::banish ? "banish" : "survive"},
      {id, "hv_round_min", std::to_string(s.round_min)},
      {id, "hv_eject_s", std::to_string(s.eject_s)},
      {id, "hv_leave_s", std::to_string(s.leave_s)},
      {id, "hv_hop_s", std::to_string(s.hop_s)},
      {id, "hv_near_m", std::to_string(s.near_m)},
      {id, "hv_see_heroes", onoff(s.see_heroes)},
      {id, "hv_show_names", s.show_names == HvNames::always  ? "always"
                            : s.show_names == HvNames::never ? "never"
                                                             : "after_hit"},
      {id, "hv_sides", s.host_sides ? "host" : "pick"},
      {id, "hv_infection", onoff(s.infection)},
      {id, "hv_ambush", onoff(s.ambush)},
      {id, "hv_lock_s", std::to_string(s.lock_s)},
      {id, "hv_engaged", s.engaged == HvEngaged::chasing ? "chasing" : "noticed"},
      {id, "hv_protect", onoff(s.protect)},
      {id, "hv_grace_s", std::to_string(s.grace_s)},
      {id, "hv_warn", s.warn == HvWarn::off ? "off" : s.warn == HvWarn::glow ? "glow" : "sound"},
      {id, "hv_windup_s", std::to_string(s.windup_s)},
      {id, "hv_malice", malice_text(s)},
      {id, "hv_more", more_text(s)},
  };
  if (s.hero_respawns != kHvByMode) out.push_back({id, "hv_hero_respawns", count(s.hero_respawns)});
  return out;
}

std::vector<ModSetting> hv_wire_entries(const HvSettings& s) {
  std::vector<ModSetting> all = hv_setting_entries(s);
  if (!s.on) return {all.front()};  // heroes_villains: off
  const std::vector<ModSetting> defaults = hv_setting_entries(HvSettings{});
  std::erase_if(all, [&](const ModSetting& e) {
    return std::any_of(defaults.begin(), defaults.end(),
                       [&](const ModSetting& d) { return d.key == e.key && d.value == e.value; });
  });
  return all;
}

std::uint8_t hv_hero_respawns(const HvSettings& s) {
  if (s.hero_respawns != kHvByMode) return s.hero_respawns;
  return s.rounds ? kHvRoundRespawns : kHvUnlimited;
}

bool hv_kind(std::string_view actor) {
  return std::find(kHvKinds.begin(), kHvKinds.end(), actor) != kHvKinds.end();
}

}  // namespace coop::protocol
