#include "ban_list.hpp"

#include <algorithm>
#include <cstdio>
#include <sstream>

namespace coop::server {

namespace {

bool is_hex(std::string_view s) {
  return s.size() >= 8 && s.size() <= 64 && s.find_first_not_of("0123456789abcdef") == std::string_view::npos;
}

bool known_kind(std::string_view k) { return k == "p" || k == "pc" || k == "m" || k == "k" || k == "k?"; }

std::string trim(std::string_view s) {
  const auto a = s.find_first_not_of(" \t\r");
  if (a == std::string_view::npos) return {};
  const auto b = s.find_last_not_of(" \t\r");
  return std::string(s.substr(a, b - a + 1));
}

std::vector<std::string> split_fields(std::string_view line) {
  std::vector<std::string> out;
  std::size_t at = 0;
  while (true) {
    const auto bar = line.find('|', at);
    out.push_back(trim(line.substr(at, bar == std::string_view::npos ? std::string_view::npos : bar - at)));
    if (bar == std::string_view::npos) break;
    at = bar + 1;
  }
  return out;
}

std::vector<std::string> words(std::string_view s) {
  std::vector<std::string> out;
  std::istringstream in{std::string(s)};
  std::string w;
  while (in >> w) out.push_back(w);
  return out;
}

const char* why_of(std::string_view kind) {
  if (kind == "p") return "same player";
  if (kind == "pc") return "same PC";
  if (kind == "m") return "same Steam account";
  return "same key";   // k, k?
}

std::size_t id_count(const BanEntry& e) { return e.ids.size() + e.nets.size(); }

}  // namespace

// ------------------------------------------------------------------ days (civil from days, H. Hinnant's algorithm)

std::string day_text(std::int32_t day) {
  std::int64_t z = static_cast<std::int64_t>(day) + 719468;
  const std::int64_t era = (z >= 0 ? z : z - 146096) / 146097;
  const auto doe = static_cast<std::uint32_t>(z - era * 146097);
  const std::uint32_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  std::int64_t y = static_cast<std::int64_t>(yoe) + era * 400;
  const std::uint32_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const std::uint32_t mp = (5 * doy + 2) / 153;
  const std::uint32_t d = doy - (153 * mp + 2) / 5 + 1;
  const std::uint32_t m = mp < 10 ? mp + 3 : mp - 9;
  if (m <= 2) ++y;
  char buf[40];   // (room for any int: gcc 13 reads 16 as too small, -Wformat-truncation)
  std::snprintf(buf, sizeof buf, "%04d-%02u-%02u", static_cast<int>(y), m, d);
  return buf;
}

std::optional<std::int32_t> day_of(std::string_view text) {
  if (text.size() != 10 || text[4] != '-' || text[7] != '-') return std::nullopt;
  for (std::size_t i : {0u, 1u, 2u, 3u, 5u, 6u, 8u, 9u}) {
    if (text[i] < '0' || text[i] > '9') return std::nullopt;
  }
  const auto num = [&](std::size_t at, std::size_t n) {
    int v = 0;
    for (std::size_t i = 0; i < n; ++i) v = v * 10 + (text[at + i] - '0');
    return v;
  };
  std::int64_t y = num(0, 4);
  const unsigned m = static_cast<unsigned>(num(5, 2)), d = static_cast<unsigned>(num(8, 2));
  if (m < 1 || m > 12 || d < 1 || d > 31) return std::nullopt;
  y -= m <= 2;
  const std::int64_t era = (y >= 0 ? y : y - 399) / 400;
  const auto yoe = static_cast<unsigned>(y - era * 400);
  const unsigned doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return static_cast<std::int32_t>(era * 146097 + static_cast<std::int64_t>(doe) - 719468);
}

std::string clean_ban_name(std::string_view name) {
  std::string out;
  for (const char ch : name) {
    const auto u = static_cast<unsigned char>(ch);
    out += (u < 0x20 || ch == '|' || u == 0x7f) ? ' ' : ch;
  }
  out = trim(out);
  if (out.size() > kMaxBanName) {
    std::size_t cut = kMaxBanName;
    while (cut > 0 && (static_cast<unsigned char>(out[cut]) & 0xC0) == 0x80) --cut;   // (never half a UTF-8 letter)
    out.resize(cut);
  }
  return out.empty() ? std::string("?") : out;
}

// ------------------------------------------------------------------ text

BanList BanList::parse(std::string_view text) {
  BanList list;
  std::size_t at = 0;
  while (at < text.size() && list.lines_.size() < kMaxBanLines) {
    auto nl = text.find('\n', at);
    std::string_view raw = text.substr(at, nl == std::string_view::npos ? std::string_view::npos : nl - at);
    at = nl == std::string_view::npos ? text.size() : nl + 1;
    while (!raw.empty() && raw.back() == '\r') raw.remove_suffix(1);
    Line line;
    line.raw = std::string(raw);
    const std::vector<std::string> f = split_fields(raw);
    if (f.size() >= 4 && (f[0] == "ban" || f[0] == "ok") && day_of(f[1])) {
      BanEntry e;
      e.ok = f[0] == "ok";
      e.date = f[1];
      e.name = clean_ban_name(f[2]);
      for (std::size_t i = 3; i < f.size(); ++i) {
        for (const std::string& w : words(f[i])) {
          std::string_view v = w;
          char mark = 0;
          if (!v.empty() && (v[0] == '+' || v[0] == '?')) {
            mark = v[0];
            v.remove_prefix(1);
          }
          const auto colon = v.find(':');
          const std::string kind(colon == std::string_view::npos ? std::string_view{} : v.substr(0, colon));
          std::string_view rest = colon == std::string_view::npos ? std::string_view{} : v.substr(colon + 1);
          if (kind == "net" && mark == 0) {
            const auto atsign = rest.find('@');
            const auto until = atsign == std::string_view::npos ? std::nullopt : day_of(rest.substr(atsign + 1));
            if (until && is_hex(rest.substr(0, atsign))) {
              e.nets.push_back(BanNet{std::string(rest.substr(0, atsign)), *until});
              continue;
            }
          } else if (known_kind(kind) && is_hex(rest)) {
            if (std::none_of(e.ids.begin(), e.ids.end(), [&](const BanId& d) { return d.kind == kind && d.hex == rest; })) {
              e.ids.push_back(BanId{kind, std::string(rest), mark});
            }
            continue;
          }
          e.unknown.push_back(w);
        }
      }
      line.entry = std::move(e);
    }
    list.lines_.push_back(std::move(line));
  }
  return list;
}

std::string BanList::text() const {
  std::string out;
  for (const Line& line : lines_) {
    if (!line.entry) {
      out += line.raw;
      out += '\n';
      continue;
    }
    const BanEntry& e = *line.entry;
    std::string lasting, added;
    const auto put = [](std::string& to, const std::string& word) {
      if (!to.empty()) to += ' ';
      to += word;
    };
    for (const BanId& id : e.ids) {
      std::string w = id.kind + ":" + id.hex;
      if (id.mark) put(added, std::string(1, id.mark) + w);
      else put(lasting, w);
    }
    for (const std::string& w : e.unknown) put(lasting, w);
    out += (e.ok ? "ok" : "ban");
    out += " | " + e.date + " | " + e.name + " | " + lasting;
    if (!e.ok) {
      std::string nets;
      for (const BanNet& n : e.nets) put(nets, "net:" + n.hex + "@" + day_text(n.until));
      out += " | " + nets + " | " + added;
    } else if (!added.empty()) {
      out += " | | " + added;
    }
    while (!out.empty() && (out.back() == ' ' || out.back() == '|')) out.pop_back();
    out += '\n';
  }
  return out;
}

// ------------------------------------------------------------------ matching

bool BanList::id_matches(const BanId& id, const BanCandidate& who) const {
  if (id.kind == "p") return !who.p.empty() && id.hex == who.p;
  if (id.kind == "pc") return std::find(who.pcs.begin(), who.pcs.end(), id.hex) != who.pcs.end();
  if (id.kind == "m") return !who.m.empty() && id.hex == who.m;
  if (id.kind == "k") return (!who.k.empty() && id.hex == who.k) || (who.old_proof && who.old_proof(id.hex));
  if (id.kind == "k?") return !who.k.empty() && id.hex == who.k;   // old games only (a new game's proof: step 4, asked)
  return false;
}

BanMatch BanList::check(const BanCandidate& who, std::int32_t today, bool network_refuses) {
  BanMatch out;
  // 2. An "ok" line for this player id: in.
  std::size_t number = 0;
  for (const Line& line : lines_) {
    if (!line.entry) continue;
    ++number;
    const BanEntry& e = *line.entry;
    if (e.ok && !who.p.empty() &&
        std::any_of(e.ids.begin(), e.ids.end(), [&](const BanId& id) { return id.kind == "p" && id.hex == who.p; })) {
      out.verdict = BanVerdict::ok;
      out.number = number;
      out.name = e.name;
      out.date = e.date;
      return out;
    }
  }
  // 3. A lasting id: refused. A first-hand id (no mark) links the new ids in, marked "+"; a "+" id only refuses, and the
  // PCs it brings are noted "?" (one step only: a brother who tried once on that PC does not spread the ban to his own).
  Line* hit = nullptr;
  std::size_t hit_number = 0;
  const BanId* hit_id = nullptr;
  bool first_hand = false;
  number = 0;
  for (Line& line : lines_) {
    if (!line.entry) continue;
    ++number;
    if (line.entry->ok) continue;
    for (const BanId& id : line.entry->ids) {
      if (id.mark == '?' || !id_matches(id, who)) continue;
      if (!hit || (id.mark == 0 && !first_hand)) {
        hit = &line;
        hit_number = number;
        hit_id = &id;
        first_hand = id.mark == 0;
      }
    }
    if (first_hand) break;
  }
  if (hit) {
    BanEntry& e = *hit->entry;
    out.verdict = BanVerdict::banned;
    out.number = hit_number;
    out.why = why_of(hit_id->kind);
    out.name = e.name;
    out.date = e.date;
    const auto add = [&](const std::string& kind, const std::string& hex, char mark) {
      if (hex.empty() || id_count(e) >= kMaxIdsPerBan) return;
      for (BanId& id : e.ids) {
        if (id.kind == kind && id.hex == hex) {
          if (id.mark == '?' && mark == '+') {   // seen before, now proven: it refuses from here on
            id.mark = '+';
            out.changed = true;
          }
          return;
        }
      }
      e.ids.push_back(BanId{kind, hex, mark});
      out.changed = true;
    };
    if (first_hand) {
      add("p", who.p, '+');
      for (const std::string& pc : who.pcs) add("pc", pc, '+');
      add("m", who.m, '+');
    } else {
      for (const std::string& pc : who.pcs) add("pc", pc, '?');
    }
    // A lasting match starts the network days again.
    for (BanNet& n : e.nets) {
      if (n.until != today + kNetBanDays) {
        n.until = today + kNetBanDays;
        out.changed = true;
      }
    }
    if (!who.net.empty() && first_hand &&
        std::none_of(e.nets.begin(), e.nets.end(), [&](const BanNet& n) { return n.hex == who.net; }) &&
        id_count(e) < kMaxIdsPerBan) {
      e.nets.push_back(BanNet{who.net, today + kNetBanDays});
      out.changed = true;
    }
    if (out.changed) ++version_;
    return out;
  }
  // 4. Network only (and a PC only seen with a banned player): a public or official game refuses a network, nothing
  // added; a private game asks. A seen PC always asks.
  number = 0;
  for (const Line& line : lines_) {
    if (!line.entry) continue;
    ++number;
    const BanEntry& e = *line.entry;
    if (e.ok) continue;
    const bool net = !who.net.empty() && std::any_of(e.nets.begin(), e.nets.end(), [&](const BanNet& n) {
      return n.hex == who.net && n.until >= today;
    });
    const bool seen = std::any_of(e.ids.begin(), e.ids.end(), [&](const BanId& id) {
      return id.mark == '?' && id.kind == "pc" && id_matches(id, who);
    });
    const bool old_key = who.old_proof && std::any_of(e.ids.begin(), e.ids.end(), [&](const BanId& id) {
      return id.kind == "k?" && who.old_proof(id.hex);
    });
    if (!net && !seen && !old_key) continue;
    out.verdict = net && network_refuses ? BanVerdict::banned : BanVerdict::ask;
    out.number = number;
    out.why = net ? "same network" : seen ? "PC seen with" : "same old key";
    out.name = e.name;
    out.date = e.date;
    return out;
  }
  return out;
}

std::size_t BanList::add_ban(const BanCandidate& who, std::string_view name, std::int32_t today) {
  if (lines_.size() >= kMaxBanLines) return 0;
  BanEntry e;
  e.date = day_text(today);
  e.name = clean_ban_name(name);
  const auto add = [&](const char* kind, const std::string& hex) {
    if (!hex.empty() && is_hex(hex) && id_count(e) < kMaxIdsPerBan &&
        std::none_of(e.ids.begin(), e.ids.end(), [&](const BanId& d) { return d.kind == kind && d.hex == hex; })) {
      e.ids.push_back(BanId{kind, hex, 0});
    }
  };
  add("p", who.p);
  for (const std::string& pc : who.pcs) add("pc", pc);
  add("m", who.m);
  add("k?", who.k);   // a raw key an old game showed now: refuses old games only (it may be a framer's copy)
  if (e.ids.empty()) return 0;   // a network alone is never a lasting ban
  if (!who.net.empty() && is_hex(who.net)) e.nets.push_back(BanNet{who.net, today + kNetBanDays});
  // An "ok" line for this player id goes: the host has changed their mind.
  if (!who.p.empty()) {
    std::erase_if(lines_, [&](const Line& l) {
      return l.entry && l.entry->ok &&
             std::any_of(l.entry->ids.begin(), l.entry->ids.end(),
                         [&](const BanId& id) { return id.kind == "p" && id.hex == who.p; });
    });
  }
  lines_.push_back(Line{std::move(e), {}});
  ++version_;
  return entries();
}

std::size_t BanList::add_old_ban(const std::string& hk, std::int32_t today) {
  if (lines_.size() >= kMaxBanLines || !is_hex(hk)) return 0;
  BanEntry e;
  e.date = day_text(today);
  e.name = "(an earlier ban)";
  e.ids.push_back(BanId{"k", hk, 0});
  lines_.push_back(Line{std::move(e), {}});
  ++version_;
  return entries();
}

std::size_t BanList::add_ok(std::string_view p, std::string_view name, std::int32_t today) {
  if (lines_.size() >= kMaxBanLines || !is_hex(p)) return 0;
  BanEntry e;
  e.ok = true;
  e.date = day_text(today);
  e.name = clean_ban_name(name);
  e.ids.push_back(BanId{"p", std::string(p), 0});
  lines_.push_back(Line{std::move(e), {}});
  ++version_;
  return entries();
}

BanList::Line* BanList::entry_line(std::size_t number) {
  std::size_t n = 0;
  for (Line& line : lines_) {
    if (line.entry && ++n == number) return &line;
  }
  return nullptr;
}

const BanList::Line* BanList::entry_line(std::size_t number) const {
  return const_cast<BanList*>(this)->entry_line(number);
}

bool BanList::remove(std::size_t number) {
  const Line* line = entry_line(number);
  if (!line) return false;
  lines_.erase(lines_.begin() + (line - lines_.data()));
  ++version_;
  return true;
}

bool BanList::expire(std::int32_t today) {
  bool changed = false;
  for (Line& line : lines_) {
    if (!line.entry) continue;
    changed |= std::erase_if(line.entry->nets, [&](const BanNet& n) { return n.until < today; }) != 0;
  }
  if (changed) ++version_;
  return changed;
}

std::vector<std::string> BanList::summary() const {
  std::vector<std::string> out;
  std::size_t n = 0;
  for (const Line& line : lines_) {
    if (!line.entry) continue;
    const BanEntry& e = *line.entry;
    out.push_back(std::to_string(++n) + (e.ok ? " ok " : " ban ") + e.date + " " + e.name +
                  (e.ok ? std::string() : " (" + std::to_string(id_count(e)) + " ids)"));
  }
  return out;
}

std::size_t BanList::bans() const {
  return static_cast<std::size_t>(
      std::count_if(lines_.begin(), lines_.end(), [](const Line& l) { return l.entry && !l.entry->ok; }));
}

std::size_t BanList::entries() const {
  return static_cast<std::size_t>(std::count_if(lines_.begin(), lines_.end(), [](const Line& l) { return l.entry; }));
}

namespace {

// An "admin | date | name | p:<hex>" line (kept raw: it is no entry).
std::optional<BanAdmin> admin_of(std::string_view raw) {
  const std::vector<std::string> f = split_fields(raw);
  if (f.size() < 4 || f[0] != "admin" || !day_of(f[1])) return std::nullopt;
  for (const std::string& w : words(f[3])) {
    if (w.rfind("p:", 0) == 0 && is_hex(std::string_view(w).substr(2))) return BanAdmin{f[1], clean_ban_name(f[2]), w.substr(2)};
  }
  return std::nullopt;
}

}  // namespace

std::vector<BanAdmin> BanList::admins() const {
  std::vector<BanAdmin> out;
  for (const Line& line : lines_) {
    if (line.entry) continue;
    if (auto a = admin_of(line.raw)) out.push_back(std::move(*a));
  }
  return out;
}

bool BanList::is_admin(std::string_view p) const {
  if (p.empty()) return false;
  for (const Line& line : lines_) {
    if (line.entry || line.raw.rfind("admin", 0) != 0) continue;
    if (const auto a = admin_of(line.raw); a && a->p == p) return true;
  }
  return false;
}

std::size_t BanList::add_admin(std::string_view p, std::string_view name, std::int32_t today) {
  if (lines_.size() >= kMaxBanLines || p.empty() || !is_hex(p) || is_admin(p)) return 0;
  std::string shown = clean_ban_name(name);
  if (shown.empty()) shown = "?";
  lines_.push_back(Line{std::nullopt, "admin | " + day_text(today) + " | " + shown + " | p:" + std::string(p)});
  ++version_;
  return admins().size();
}

bool BanList::remove_admin(std::size_t number) {
  std::size_t n = 0;
  for (auto it = lines_.begin(); it != lines_.end(); ++it) {
    if (it->entry || !admin_of(it->raw) || ++n != number) continue;
    lines_.erase(it);
    ++version_;
    return true;
  }
  return false;
}

const BanEntry* BanList::entry(std::size_t number) const {
  const Line* line = entry_line(number);
  return line ? &*line->entry : nullptr;
}


}  // namespace coop::server
