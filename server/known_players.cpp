#include "known_players.hpp"

#include <algorithm>
#include <charconv>

#include "ban_list.hpp"   // day_text, day_of, clean_ban_name

namespace coop::server {

namespace {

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

bool is_hex(std::string_view s) {
  return s.size() >= 8 && s.size() <= 64 && s.find_first_not_of("0123456789abcdef") == std::string_view::npos;
}

std::optional<std::uint32_t> number(std::string_view s) {
  std::uint32_t v = 0;
  const auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
  if (ec != std::errc() || end != s.data() + s.size() || s.empty()) return std::nullopt;
  return v;
}

constexpr std::string_view kSince = "# since ";

}  // namespace

KnownPlayers KnownPlayers::fresh(std::int32_t today) {
  KnownPlayers out = parse(
      "# The players this host knows (design-perma-ban-0144): once you have banned someone, a player you have not\n"
      "# played with for 10 minutes waits for your answer. Delete a line to forget one.\n");
  out.lines_.push_back(Line{std::nullopt, std::string(kSince) + day_text(today)});
  out.since_ = today;
  out.version_ = 1;   // (written at once: the "since" day is kept)
  return out;
}

KnownPlayers KnownPlayers::parse(std::string_view text) {
  KnownPlayers out;
  std::size_t at = 0;
  while (at < text.size() && out.lines_.size() < kMaxKnownLines + 8) {
    auto nl = text.find('\n', at);
    if (nl == std::string_view::npos) nl = text.size();
    std::string raw(text.substr(at, nl - at));
    at = nl + 1;
    while (!raw.empty() && raw.back() == '\r') raw.pop_back();
    if (raw.rfind(kSince, 0) == 0) {
      if (const auto d = day_of(trim(std::string_view(raw).substr(kSince.size())))) out.since_ = *d;
    }
    const std::vector<std::string> f = split_fields(raw);
    Line line;
    if (f.size() == 7 && f[0] == "known") {
      Entry e;
      const auto first = day_of(f[1]), last = day_of(f[2]);
      const auto minutes = number(f[3]), last_minutes = number(f[4]);
      std::string id = f[6];
      const auto space = id.find(' ');
      const std::string tail = space == std::string::npos ? std::string() : trim(std::string_view(id).substr(space));
      if (space != std::string::npos) id.resize(space);
      if (first && last && minutes && last_minutes && id.rfind("p:", 0) == 0 && is_hex(std::string_view(id).substr(2)) &&
          (tail.empty() || tail == "allowed")) {
        e.first = *first;
        e.last = *last;
        e.minutes = *minutes;
        e.last_minutes = std::min(*last_minutes, *minutes);
        e.name = clean_ban_name(f[5]);
        e.p = id.substr(2);
        e.allowed = tail == "allowed";
        if (!out.find(e.p)) line.entry = std::move(e);
      }
    }
    if (!line.entry) line.raw = std::move(raw);
    out.lines_.push_back(std::move(line));
  }
  while (!out.lines_.empty() && !out.lines_.back().entry && out.lines_.back().raw.empty()) out.lines_.pop_back();
  return out;
}

std::string KnownPlayers::text() const {
  std::string out;
  for (const Line& line : lines_) {
    if (line.entry) {
      const Entry& e = *line.entry;
      out += "known | " + day_text(e.first) + " | " + day_text(e.last) + " | " + std::to_string(e.minutes) + " | " +
             std::to_string(e.last_minutes) + " | " + e.name + " | p:" + e.p + (e.allowed ? " allowed" : "");
    } else {
      out += line.raw;
    }
    out += '\n';
  }
  return out;
}

KnownPlayers::Entry* KnownPlayers::find(std::string_view p) {
  for (Line& line : lines_) {
    if (line.entry && line.entry->p == p) return &*line.entry;
  }
  return nullptr;
}

const KnownPlayers::Entry* KnownPlayers::find(std::string_view p) const {
  for (const Line& line : lines_) {
    if (line.entry && line.entry->p == p) return &*line.entry;
  }
  return nullptr;
}

KnownPlayers::Entry& KnownPlayers::add(std::string_view p, std::string_view name, std::int32_t today) {
  if (Entry* e = find(p)) {
    e->name = clean_ban_name(name);
    return *e;
  }
  if (size() >= kMaxKnownLines) {   // full: the player last seen longest ago goes (an allowed one last)
    auto oldest = lines_.end();
    for (auto it = lines_.begin(); it != lines_.end(); ++it) {
      if (!it->entry) continue;
      if (oldest == lines_.end() || std::pair(it->entry->allowed, it->entry->last) <
                                        std::pair(oldest->entry->allowed, oldest->entry->last)) {
        oldest = it;
      }
    }
    if (oldest != lines_.end()) lines_.erase(oldest);
  }
  Entry e;
  e.first = e.last = today;
  e.name = clean_ban_name(name);
  e.p = std::string(p);
  lines_.push_back(Line{std::move(e), {}});
  return *lines_.back().entry;
}

bool KnownPlayers::known(std::string_view p) const {
  const Entry* e = p.empty() ? nullptr : find(p);
  return e && (e->allowed || e->minutes >= kKnownMinutes);
}

bool KnownPlayers::regular(std::string_view p, std::int32_t today) const {
  const Entry* e = p.empty() ? nullptr : find(p);
  if (!e) return false;
  const std::uint32_t before = e->last < today ? e->minutes : e->minutes - e->last_minutes;
  return before >= kRegularMinutes;
}

void KnownPlayers::add_minute(std::string_view p, std::string_view name, std::int32_t today) {
  if (p.empty()) return;
  Entry& e = add(p, name, today);
  if (e.last != today) {
    e.last = today;
    e.last_minutes = 0;
  }
  if (e.minutes < 0xFFFFFFF0u) {
    ++e.minutes;
    ++e.last_minutes;
  }
  ++version_;
}

void KnownPlayers::allow(std::string_view p, std::string_view name, std::int32_t today) {
  if (p.empty()) return;
  Entry& e = add(p, name, today);
  e.allowed = true;
  ++version_;
}

bool KnownPlayers::forget(std::string_view p) {
  const auto it = std::find_if(lines_.begin(), lines_.end(), [&](const Line& l) { return l.entry && l.entry->p == p; });
  if (p.empty() || it == lines_.end()) return false;
  lines_.erase(it);
  ++version_;
  return true;
}

std::size_t KnownPlayers::size() const {
  return static_cast<std::size_t>(std::count_if(lines_.begin(), lines_.end(), [](const Line& l) { return l.entry.has_value(); }));
}

}  // namespace coop::server
