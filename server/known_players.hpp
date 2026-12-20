#pragma once

// The players a host knows (design-perma-ban-0144 Phase 2): coop-known.txt beside coop-banlist.txt. Once the host has
// a ban, a player the host does not know waits for the host's answer (4.3 step 5); the official game's newcomers door
// lets in only its regulars while it is closed. Pure: parse, write, count; no file or clock here.
//
// One player a line, by the player id the host's list uses ("p:", made for this host only; never a key or address):
//   known | 2026-12-17 | 2026-12-18 | 42 | 12 | Riley | p:<hex>
//   known | 2026-12-17 | 2026-12-17 | 0 | 0 | Saria | p:<hex> allowed
// first day, last day, minutes played with this host in all, minutes of them on the last day, the name last seen, the
// id, and "allowed" when the host said to let them in always. Known = kKnownMinutes played, or allowed; a kick or a ban
// takes the line out. "# since <day>": the day this host started keeping the file (the words of the host's question
// say so in the first days, as no older file can tell who the host played with). Lines that do not read are kept.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace coop::server {

inline constexpr std::uint32_t kKnownMinutes = 10;     // (chosen) played this long with the host: known
inline constexpr std::uint32_t kRegularMinutes = 60;   // (chosen) the official game's regulars: on an earlier day
inline constexpr std::size_t kMaxKnownLines = 4096;
inline constexpr std::size_t kMaxKnownFileBytes = 4u << 20;   // coop-known.txt is read up to this (4096 lines of ~150 letters)
inline constexpr std::int32_t kKnownSinceNoteDays = 7;   // the question names the "since" day this long

class KnownPlayers {
 public:
  // A list for a host that had none yet: "since" today.
  static KnownPlayers fresh(std::int32_t today);
  static KnownPlayers parse(std::string_view text);
  std::string text() const;

  // Played kKnownMinutes with this host, or allowed.
  bool known(std::string_view p) const;
  // kRegularMinutes played on days before today.
  bool regular(std::string_view p, std::int32_t today) const;
  // One more minute played (a new line when there is none; the oldest last day goes when the list is full).
  void add_minute(std::string_view p, std::string_view name, std::int32_t today);
  // "/allow always": known from now on.
  void allow(std::string_view p, std::string_view name, std::int32_t today);
  // A kick or a ban: not known any more. False: there was no line.
  bool forget(std::string_view p);

  std::optional<std::int32_t> since() const { return since_; }
  std::size_t size() const;
  // Bumped on every change, so the owner writes the file only then.
  std::uint64_t version() const { return version_; }

 private:
  struct Entry {
    std::int32_t first = 0;
    std::int32_t last = 0;
    std::uint32_t minutes = 0;
    std::uint32_t last_minutes = 0;   // of minutes, on the last day
    std::string name;
    std::string p;
    bool allowed = false;
  };
  struct Line {
    std::optional<Entry> entry;
    std::string raw;   // a line that does not read (or a comment): kept as it is
  };
  Entry* find(std::string_view p);
  const Entry* find(std::string_view p) const;
  Entry& add(std::string_view p, std::string_view name, std::int32_t today);

  std::vector<Line> lines_;
  std::optional<std::int32_t> since_;
  std::uint64_t version_ = 0;
};

}  // namespace coop::server
