// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop/protocol/mod_world.hpp"

#include <algorithm>
#include <tuple>
#include <utility>

namespace coop::protocol {

namespace {
constexpr std::size_t kWayAt = std::tuple_size_v<ModHash> - 3;  // 'S', 'Q', the way
constexpr std::string_view kSeedPrefix = "randomizer-";

bool has_id(const ModList& list, const std::string& id) {
  for (const auto& e : list.mods) {
    if (e.id == id) return true;
  }
  return false;
}

// The host's mods that `mine` has under another id: same known hash (its last bytes say the way it was made, so the
// same way too), neither id in the other list, no seed and not the randomizer's control mod. Each mod in one pair.
using SameMod = std::pair<const ModEntry*, const ModEntry*>;  // the host's, mine
std::vector<SameMod> same_under_other_id(const ModList& host, const ModList& mine) {
  const auto by_id = [](const std::string& id) { return is_seed_id(id) || id == kRandoModId; };
  std::vector<SameMod> out;
  for (const auto& h : host.mods) {
    if (h.hash == ModHash{} || by_id(h.id) || has_id(mine, h.id)) continue;
    for (const auto& m : mine.mods) {
      if (m.hash != h.hash || by_id(m.id) || has_id(host, m.id)) continue;
      if (std::any_of(out.begin(), out.end(), [&](const SameMod& p) { return p.second == &m; })) continue;
      out.emplace_back(&h, &m);
      break;
    }
  }
  return out;
}
}  // namespace

void mark_hash_way(ModHash& hash, std::uint8_t way) {
  hash[kWayAt] = 'S';
  hash[kWayAt + 1] = 'Q';
  hash[kWayAt + 2] = way;
}

std::uint8_t hash_way(const ModHash& hash) {
  if (hash[kWayAt] != 'S' || hash[kWayAt + 1] != 'Q' || hash[kWayAt + 2] < 2) return 1;
  return hash[kWayAt + 2];
}

bool is_seed_id(std::string_view id) {
  if (id.size() <= kSeedPrefix.size() || id.substr(0, kSeedPrefix.size()) != kSeedPrefix) return false;
  for (const char c : id.substr(kSeedPrefix.size())) {
    if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return false;
  }
  return true;
}

std::string seed_word_of(std::string_view id) {
  std::string word(id.size() > kSeedPrefix.size() ? id.substr(kSeedPrefix.size()) : std::string_view());
  for (char& c : word) {
    if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
  }
  return word;
}

std::string seed_missing(const ModList& host, const ModList& theirs) {
  for (const auto& h : host.mods) {
    if (is_seed_id(h.id) && !has_id(theirs, h.id)) return seed_word_of(h.id);
  }
  return {};
}

std::string seed_files_other(const ModList& host, const ModList& theirs) {
  for (const auto& h : host.mods) {
    if (!is_seed_id(h.id) || h.hash == ModHash{}) continue;
    for (const auto& t : theirs.mods) {
      if (t.id == h.id && t.hash != ModHash{} && t.hash != h.hash && hash_way(t.hash) == hash_way(h.hash)) {
        return seed_word_of(h.id);
      }
    }
  }
  return {};
}

int seed_kit_other(const ModList& host, const ModList& theirs, std::string* seed) {
  for (const auto& h : host.mods) {
    if (!is_seed_id(h.id) || h.hash == ModHash{}) continue;
    for (const auto& t : theirs.mods) {
      if (t.id != h.id || t.hash == ModHash{} || hash_way(t.hash) == hash_way(h.hash)) continue;
      if (seed != nullptr) *seed = seed_word_of(h.id);
      return hash_way(t.hash) > hash_way(h.hash) ? 1 : -1;
    }
  }
  return 0;
}

std::string seed_extra(const ModList& host, const ModList& theirs) {
  for (const auto& t : theirs.mods) {
    if (is_seed_id(t.id) && !has_id(host, t.id)) return seed_word_of(t.id);
  }
  return {};
}

std::vector<ModEntry> seed_entries(const ModList& list) {
  std::vector<ModEntry> out;
  for (const auto& e : list.mods) {
    if (!is_seed_id(e.id)) continue;
    if (out.size() == kMaxHelloSeeds) break;
    out.push_back(ModEntry{e.id, std::string(), e.hash});
  }
  return out;
}

bool same_enemies(const std::optional<EnemyFiles>& a, const std::optional<EnemyFiles>& b) {
  if (!a || !b) return a.has_value() == b.has_value();
  return a->built == b->built && a->extra == b->extra;
}

JoinCheck join_check(const ModList* host, const std::vector<ModEntry>& joiner_seeds,
                     const std::optional<EnemyFiles>& host_enemies, const std::optional<EnemyFiles>& joiner_enemies) {
  if (host == nullptr) return {JoinGate::wait, WorldMismatch::missing, {}};
  const std::vector<ModEntry> hs = seed_entries(*host);
  for (const ModEntry& h : hs) {
    if (h.hash == ModHash{}) return {JoinGate::wait, WorldMismatch::missing, {}};
  }
  for (const ModEntry& h : hs) {
    const ModEntry* mine = nullptr;
    for (const ModEntry& j : joiner_seeds) {
      if (j.id == h.id) mine = &j;
    }
    if (mine == nullptr) return {JoinGate::refuse, WorldMismatch::missing, seed_word_of(h.id)};
    // (another way of hashing is another kit: it can't be checked, so it is not let in)
    if (mine->hash != h.hash) return {JoinGate::refuse, WorldMismatch::other_files, seed_word_of(h.id)};
  }
  for (const ModEntry& j : joiner_seeds) {
    if (!is_seed_id(j.id)) continue;
    bool hosts = false;
    for (const ModEntry& h : hs) hosts = hosts || h.id == j.id;
    if (!hosts) return {JoinGate::refuse, WorldMismatch::extra, seed_word_of(j.id)};
  }
  if (!same_enemies(host_enemies, joiner_enemies)) return {JoinGate::refuse, WorldMismatch::enemies, {}};
  return {};
}

std::string rando_settings_name(const std::vector<ModSetting>& values) {
  std::string preset, settings;
  bool any = false;
  for (const ModSetting& s : values) {
    if (s.mod_id != kRandoModId) continue;
    any = true;
    if (s.key == "preset") preset = s.value;
    if (s.key == "settings") settings = s.value;
  }
  if (!any) return {};
  while (!settings.empty() && settings.front() == ' ') settings.erase(settings.begin());
  if (settings.rfind("OOTRR", 0) == 0) {
    return "settings string " + (settings.size() > 20 ? settings.substr(0, 20) + "..." : settings);
  }
  return preset.empty() ? std::string("default") : preset;
}

std::string world_tag(const ModList& host, const std::vector<ModSetting>* values) {
  const std::string seed = seed_missing(host, ModList{});  // (the host's seed: what a player without any misses)
  if (seed.empty()) return {};
  std::string tag = "Randomizer " + seed;
  std::string name = values != nullptr ? rando_settings_name(*values) : std::string();
  for (char& c : name) {
    if (c < 0x20 || c > 0x7E) c = '?';
  }
  if (!name.empty()) {
    const std::size_t room = kMaxWorldTagBytes > tag.size() + 3 ? kMaxWorldTagBytes - tag.size() - 3 : 0;
    if (name.size() > room) name = room > 3 ? name.substr(0, room - 3) + "..." : std::string();
    if (!name.empty()) tag += " (" + name + ")";
  }
  if (tag.size() > kMaxWorldTagBytes) tag.resize(kMaxWorldTagBytes);
  return tag;
}

World world_of(const ModList& host, const ModList& theirs) {
  if (std::string s = seed_missing(host, theirs); !s.empty()) return {WorldDiff::missing, std::move(s)};
  if (std::string s = seed_files_other(host, theirs); !s.empty()) return {WorldDiff::other_files, std::move(s)};
  if (std::string s = seed_extra(host, theirs); !s.empty()) return {WorldDiff::extra, std::move(s)};
  return {};
}

std::vector<ModDiff> mod_diffs(const ModList& host, const ModList& mine) {
  std::vector<ModDiff> out;
  const auto find = [](const ModList& list, const std::string& id) -> const ModEntry* {
    for (const auto& e : list.mods) {
      if (e.id == id) return &e;
    }
    return nullptr;
  };
  const std::vector<SameMod> same = same_under_other_id(host, mine);
  const auto paired = [&](const ModEntry* e) {
    return std::any_of(same.begin(), same.end(), [&](const SameMod& p) { return p.first == e || p.second == e; });
  };
  int kit_other = 0;  // > 0: the host's kit is older (its hashes made an older way), < 0: ours is
  for (const auto& h : host.mods) {
    const ModEntry* m = find(mine, h.id);
    if (m == nullptr) {
      if (!paired(&h)) out.push_back({ModDiffKind::missing, &h, nullptr});
    } else if (m->version != h.version) {
      out.push_back({ModDiffKind::version, &h, m});
    } else if (m->hash != h.hash && m->hash != ModHash{} && h.hash != ModHash{}) {
      if (hash_way(m->hash) == hash_way(h.hash)) {
        out.push_back({ModDiffKind::files, &h, m});
      } else if (kit_other == 0) {
        kit_other = hash_way(m->hash) > hash_way(h.hash) ? 1 : -1;
      }
    }
  }
  if (kit_other > 0) out.push_back({ModDiffKind::host_kit_older, nullptr, nullptr});
  if (kit_other < 0) out.push_back({ModDiffKind::own_kit_older, nullptr, nullptr});
  for (const auto& m : mine.mods) {
    if (find(host, m.id) == nullptr && !paired(&m)) out.push_back({ModDiffKind::extra, nullptr, &m});
  }
  return out;
}

std::vector<std::string> mod_fix_lines(const ModList& host, const ModList& mine, std::size_t max) {
  // (a version is the other game's text: nothing that is no printable character goes into a chat line)
  const auto plain = [](std::string text) {
    for (char& c : text) {
      if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f) c = '?';
    }
    return text;
  };
  const auto named = [&](const ModEntry& e) {
    if (is_seed_id(e.id)) return "randomizer seed " + seed_word_of(e.id);
    return e.version.empty() ? e.id : e.id + " " + plain(e.version);
  };
  const auto version = [&](const ModEntry& e) { return e.version.empty() ? std::string("no version") : plain(e.version); };
  std::vector<std::string> out;
  std::size_t more = 0;
  for (const ModDiff& d : mod_diffs(host, mine)) {
    std::string line;
    switch (d.kind) {
      case ModDiffKind::missing:
        line = named(*d.host) + (is_seed_id(d.host->id)
                                     ? ": the host plays it and you do not: join again to get it"
                                     : ": the host has it on: switch it on, or ask the host for its mod folder");
        break;
      case ModDiffKind::version:
        line = d.host->id + ": you have " + version(*d.mine) + ", the host " + version(*d.host) + ": get the host's";
        break;
      case ModDiffKind::files:
        line = named(*d.host) + ": your files differ from the host's: ask the host for its mod folder";
        break;
      case ModDiffKind::extra:
        line = named(*d.mine) + ": the host does not have it on: switch it off";
        break;
      case ModDiffKind::host_kit_older:
      case ModDiffKind::own_kit_older:
        continue;
    }
    if (out.size() < max) {
      out.push_back(std::move(line));
    } else {
      ++more;
    }
  }
  if (more > 0) out.push_back("and " + std::to_string(more) + " more");
  return out;
}

MatchPlan match_plan(const ModList& host, const std::vector<InstalledMod>& installed, const ModList* mine) {
  MatchPlan plan;
  const auto seed_gates = [](const std::string& id) { return is_seed_id(id) || id == kRandoModId; };
  const std::vector<SameMod> same = mine != nullptr ? same_under_other_id(host, *mine) : std::vector<SameMod>{};
  for (const ModEntry& h : host.mods) {
    if (seed_gates(h.id)) continue;
    const auto pair = std::find_if(same.begin(), same.end(), [&](const SameMod& p) { return p.first == &h; });
    if (pair != same.end()) {
      // (on in this run under another id; switched off here for the next start: on again)
      for (const InstalledMod& m : installed) {
        if (m.id == pair->second->id && !m.on) plan.on.push_back(m.id);
      }
      continue;
    }
    const InstalledMod* here = nullptr;
    for (const InstalledMod& m : installed) {
      if (m.id == h.id) {
        here = &m;
        break;
      }
    }
    if (here == nullptr) {
      plan.missing.push_back(h);
    } else if (here->version != h.version) {
      plan.other_version.push_back(h);
    } else if (!here->on) {
      plan.on.push_back(h.id);
    } else if (mine != nullptr) {
      for (const ModEntry& m : mine->mods) {
        if (m.id == h.id && m.hash != h.hash && m.hash != ModHash{} && h.hash != ModHash{} &&
            hash_way(m.hash) == hash_way(h.hash)) {
          plan.other_files.push_back(h);
        }
      }
    }
  }
  for (const InstalledMod& m : installed) {
    if (!m.on || seed_gates(m.id)) continue;
    bool hosts = false;
    for (const ModEntry& h : host.mods) hosts = hosts || h.id == m.id;
    for (const SameMod& p : same) hosts = hosts || p.second->id == m.id;
    if (!hosts) plan.off.push_back(m.id);
  }
  return plan;
}

}  // namespace coop::protocol
