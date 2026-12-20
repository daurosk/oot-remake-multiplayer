// SPDX-License-Identifier: GPL-3.0-or-later
//
// Trial of Courage, the records file (reports/design-rogue-core.md 4.5, phase P1c). Pure: text in, text out; the
// module reads and writes the file (coop-trial-records.txt beside coop-options.ini, each game its own, never sent).
//
// A line: "v1 <arena> <players> <wave> <time_ms> <kills> <level> <yyyy-mm-dd>". Kept: the best 10 per (arena, players
// 1/2/3/4+) by wave, then time (the shorter first). Written at the result. A line this version does not read (another
// version's, a comment, a hand edit) is kept as it is.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace CoopRogue {

inline constexpr const char* kRecordsFile = "coop-trial-records.txt";
inline constexpr std::size_t kRecordsKept = 10;   // per (arena, players bucket)

struct Record {
    std::string arena;            // the scene name ("BarinadeStage")
    int players = 1;
    std::uint32_t wave = 0;
    std::uint32_t time_ms = 0;
    std::uint32_t kills = 0;
    std::uint32_t level = 0;
    std::string date;             // yyyy-mm-dd
    bool operator==(const Record&) const = default;
};

// 1, 2, 3, or 4 for four players or more.
int PlayersBucket(int players);
// One line of the file, or nothing (not a v1 line).
std::optional<Record> ParseRecord(std::string_view line);
std::string FormatRecord(const Record& r);
// Better: a higher wave, then a shorter time.
bool Better(const Record& a, const Record& b);

struct Recorded {
    std::string text;             // the whole file after the record
    bool new_record = false;      // the record is the best of its (arena, players) now
    bool kept = false;            // it is among the 10 kept
};
// The file's text with 'r' in it: every unknown line kept in place first, then the v1 lines grouped as they come
// (each group its best kRecordsKept, best first). A file with nothing in it starts empty.
Recorded AddRecord(std::string_view file_text, const Record& r);

}  // namespace CoopRogue
