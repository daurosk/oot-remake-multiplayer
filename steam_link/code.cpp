// SPDX-License-Identifier: MIT
// squadala-steam-link: a separate program, MIT-licensed (steam_link/LICENSE), not part of the GPL co-op code.
#include "code.hpp"

namespace sqsl {
namespace {
constexpr char kSymbols[] = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";

int symbol_value(char c) {
  if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
  if (c == 'O') return 0;
  if (c == 'I' || c == 'L') return 1;
  for (int i = 0; i < 32; ++i) {
    if (kSymbols[i] == c) return i;
  }
  return -1;
}
}  // namespace

std::string steam_code(std::uint64_t lobby) {
  std::string out = "S-";
  for (int i = 12; i >= 0; --i) {
    out += kSymbols[(lobby >> (5 * i)) & 31u];
  }
  return out;
}

bool looks_like_steam_code(std::string_view text) {
  while (!text.empty() && text.front() == ' ') text.remove_prefix(1);
  return text.size() >= 2 && (text[0] == 'S' || text[0] == 's') && text[1] == '-';
}

std::optional<std::uint64_t> parse_steam_code(std::string_view text) {
  while (!text.empty() && text.front() == ' ') text.remove_prefix(1);
  while (!text.empty() && text.back() == ' ') text.remove_suffix(1);
  if (!looks_like_steam_code(text)) return std::nullopt;
  text.remove_prefix(2);
  std::uint64_t value = 0;
  int count = 0;
  for (const char c : text) {
    if (c == '-' || c == ' ') continue;
    const int v = symbol_value(c);
    if (v < 0) return std::nullopt;
    if (count == 0 && v > 15) return std::nullopt;   // 13 symbols hold 65 bits: the first holds 4
    value = (value << 5) | static_cast<std::uint64_t>(v);
    if (++count > 13) return std::nullopt;
  }
  if (count != 13 || value == 0) return std::nullopt;
  return value;
}

}  // namespace sqsl
