// SPDX-License-Identifier: GPL-3.0-or-later
// The text of a settings file a player may have saved by hand (coop.ini, coop-options.ini): Notepad's "UTF-8 with BOM"
// puts a byte-order mark (EF BB BF) before line 1, and its "Unicode" / "Unicode big endian" saves UTF-16 with a mark
// (FF FE / FE FF). Every reader of these files takes its text through here, so the mark never becomes part of line 1's
// key and a UTF-16 file reads as the UTF-8 it says. Any other text (the kit's and the game's own files: UTF-8, no mark)
// comes back byte for byte as it is. fix-coop-ini-bom-0152.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace coop::protocol {

inline std::string ini_text(std::string_view bytes) {
    const auto at = [&](std::size_t i) { return static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[i])); };
    if (bytes.size() >= 3 && at(0) == 0xEF && at(1) == 0xBB && at(2) == 0xBF) {
        return std::string(bytes.substr(3));
    }
    const bool le = bytes.size() >= 2 && at(0) == 0xFF && at(1) == 0xFE;
    const bool be = bytes.size() >= 2 && at(0) == 0xFE && at(1) == 0xFF;
    if (!le && !be) {
        return std::string(bytes);
    }
    const auto unit = [&](std::size_t i) { return le ? (at(i) | (at(i + 1) << 8)) : ((at(i) << 8) | at(i + 1)); };
    std::string out;
    out.reserve(bytes.size() / 2);
    std::size_t i = 2;
    while (i + 1 < bytes.size()) {
        std::uint32_t cp = unit(i);
        i += 2;
        if (cp >= 0xD800 && cp <= 0xDBFF && i + 1 < bytes.size() && unit(i) >= 0xDC00 && unit(i) <= 0xDFFF) {
            cp = 0x10000 + ((cp - 0xD800) << 10) + (unit(i) - 0xDC00);
            i += 2;
        } else if (cp >= 0xD800 && cp <= 0xDFFF) {
            cp = 0xFFFD;   // (half a pair)
        }
        if (cp < 0x80) {
            out += static_cast<char>(cp);
        } else if (cp < 0x800) {
            out += static_cast<char>(0xC0 | (cp >> 6));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        } else if (cp < 0x10000) {
            out += static_cast<char>(0xE0 | (cp >> 12));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        } else {
            out += static_cast<char>(0xF0 | (cp >> 18));
            out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        }
    }
    return out;
}

}  // namespace coop::protocol
