#pragma once

// The host's ban list (design-perma-ban-0144): coop-banlist.txt beside coop.ini (the official game: beside bans.txt).
// Pure: parse, write, match, link, expire; no file or clock here (the caller gives the text and the day).
//
// One ban a line, every id seen of that player in one entry, so a new name, key or kit does not get them back in:
//   ban | 2026-12-17 | Riley | p:<hex> pc:<hex> m:<hex> k:<hex> | net:<hex>@2027-01-16 | +p:<hex> ?pc:<hex>
//   ok | 2026-12-17 | Riley | p:<hex>
// p: the player id (per host); pc: a PC id part (per host); m: a Steam account the host's helper proved (hashed with the
// host's key); k: hk of an old ban's raw player key (protocol::old_key_hk; only from coop-bans.txt, read once): it refuses
// an old game showing that key and a new game proving it; k?: hk of a raw key an OLD game showed after 0.15.0: it refuses
// only old games showing it, a new game proving it is asked about (anyone who hosted that player before holds the raw
// key: it must not frame the real player); net: a network (address or relay tag, hashed with the host's key), until
// the day after "@". A "+" id was added
// by the game (it refuses, but never adds others: one step only); a "?" id was only seen (the host is asked about it).
//   admin | 2026-12-17 | Riley | p:<hex>
// (Phase 3, a server with no hosting game: that player id may use the host's Lobby powers and the Banned players page;
// the console's /admin N writes it. Kept as an unknown line by builds before it, so it never counts as a ban.)
// "ok" = let in although the PC or network matches. Deleting a line undoes it. Lines that do not read and words this
// build does not know are kept as they are.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace coop::server {

inline constexpr std::size_t kMaxBanLines = 4096;
inline constexpr std::size_t kMaxIdsPerBan = 16;
inline constexpr std::int32_t kNetBanDays = 30;    // (chosen) how long a network keeps a ban
inline constexpr std::size_t kMaxBanName = 32;

// Days since 1970-01-01 and back.
std::string day_text(std::int32_t day);
std::optional<std::int32_t> day_of(std::string_view text);

struct BanId {
  std::string kind;   // p, pc, m, k, k?
  std::string hex;    // lowercase hex
  char mark = 0;      // 0: lasting, '+': added by the game (refuses, never adds), '?': only seen (asks)
  bool operator==(const BanId&) const = default;
};

struct BanNet {
  std::string hex;
  std::int32_t until = 0;   // the last day it holds
  bool operator==(const BanNet&) const = default;
};

struct BanEntry {
  bool ok = false;               // an "ok" line, else a ban
  std::string date;              // as written
  std::string name;
  std::vector<BanId> ids;
  std::vector<BanNet> nets;
  std::vector<std::string> unknown;   // words this build does not know: kept
};

// What the server knows of a joining player. Empty strings: not known.
struct BanCandidate {
  std::string p;                 // player id tag (a game that proved one)
  std::vector<std::string> pcs;  // PC id parts (the host's own PC's already taken out)
  std::string m;                 // proven Steam account, hashed
  std::string k;                 // an old game (no PLAYER_ID): hk of the raw key it showed
  // A new game: whether its old key's proof matches this hk (protocol::old_key_proof over its join); unset: no proof.
  std::function<bool(const std::string& hk_hex)> old_proof;
  std::string net;               // network, hashed
};

enum class BanVerdict : std::uint8_t {
  none,     // not on the list
  ok,       // an "ok" line: in, whatever else matches
  banned,   // refused
  ask,      // the host is asked (a network-only match in a private game, a PC only seen with a banned player)
};

struct BanMatch {
  BanVerdict verdict = BanVerdict::none;
  std::size_t number = 0;    // the entry's number (1-based, /bans), 0: none
  std::string why;           // "same PC", "same player", "same Steam account", "same key", "same network", "PC seen with",
                             // "same old key"
  std::string name;          // the entry's name
  std::string date;          // the entry's date
  bool changed = false;      // the list changed (ids linked, network days started again)
};

// Phase 3: an "admin" line (a server with no hosting game: the official game).
struct BanAdmin {
  std::string date;
  std::string name;
  std::string p;   // the player id tag (hex)
};

class BanList {
 public:
  static BanList parse(std::string_view text);
  std::string text() const;

  // 4.3 steps 2 to 4 (step 1, the host's own game and PC, is the caller's). network_refuses: a public or official game
  // (a network-only match refuses, nothing added); else it asks. Links new ids into a matched ban (one step only).
  BanMatch check(const BanCandidate& who, std::int32_t today, bool network_refuses);

  // A kept ban of every id given (an old game's key as "k?"); returns its number (0: the list is full or nothing to
  // ban by). `old_bans`: hk of the raw keys of coop-bans.txt (read once) as "k:" lines.
  std::size_t add_ban(const BanCandidate& who, std::string_view name, std::int32_t today);
  std::size_t add_old_ban(const std::string& hk, std::int32_t today);
  // An "ok" line for this player id (Let in anyway); returns its number (0: full or no id).
  std::size_t add_ok(std::string_view p, std::string_view name, std::int32_t today);
  // Takes entry `number` (1-based, as /bans shows) out; false: no such entry.
  bool remove(std::size_t number);
  // Network ids past their day go.
  bool expire(std::int32_t today);

  // /bans: one line an entry, never an id ("1 ban 2026-12-17 Riley (4 ids)").
  std::vector<std::string> summary() const;
  std::size_t bans() const;
  std::size_t entries() const;
  const BanEntry* entry(std::size_t number) const;
  // Phase 3: the "admin" lines (never entries: /bans, the page and matching skip them), whether a player id is one,
  // one more (its number among them, 0: the list is full, no id, or it is one already) and one less (1-based).
  std::vector<BanAdmin> admins() const;
  bool is_admin(std::string_view p) const;
  std::size_t add_admin(std::string_view p, std::string_view name, std::int32_t today);
  bool remove_admin(std::size_t number);
  // Bumped on every change, so the owner writes the file only then.
  std::uint64_t version() const { return version_; }


 private:
  struct Line {
    std::optional<BanEntry> entry;
    std::string raw;   // a line that does not read (or a comment): kept as it is
  };
  bool id_matches(const BanId& id, const BanCandidate& who) const;
  Line* entry_line(std::size_t number);
  const Line* entry_line(std::size_t number) const;

  std::vector<Line> lines_;
  std::uint64_t version_ = 0;
};

std::string clean_ban_name(std::string_view name);

}  // namespace coop::server
