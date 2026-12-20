// SPDX-License-Identifier: MIT
// squadala-steam-link: a separate program, MIT-licensed (steam_link/LICENSE), not part of the GPL co-op code.
// Steam codes: "S-" + a lobby id in 13 Crockford base32 symbols (no I, L, O, U; read either case; 1/I/L and 0/O
// read the same), so a code can be read out and typed.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace sqsl {

std::string steam_code(std::uint64_t lobby);
std::optional<std::uint64_t> parse_steam_code(std::string_view text);
// "S-..." (either case), the only codes this program reads.
bool looks_like_steam_code(std::string_view text);

}  // namespace sqsl
