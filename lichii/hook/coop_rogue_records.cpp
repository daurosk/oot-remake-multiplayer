// SPDX-License-Identifier: GPL-3.0-or-later
//
// Trial of Courage, the records file (coop_rogue_records.h; design-rogue-core 4.5, P1c).
#include "coop_rogue_records.h"

#include <algorithm>
#include <charconv>

namespace CoopRogue {
namespace {

std::vector<std::string_view> Words(std::string_view line) {
    std::vector<std::string_view> out;
    std::size_t i = 0;
    while (i < line.size()) {
        while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) ++i;
        const std::size_t start = i;
        while (i < line.size() && line[i] != ' ' && line[i] != '\t') ++i;
        if (i > start) out.push_back(line.substr(start, i - start));
    }
    return out;
}

template <typename T>
bool Num(std::string_view s, T& v) {
    const auto r = std::from_chars(s.data(), s.data() + s.size(), v);
    return r.ec == std::errc{} && r.ptr == s.data() + s.size();
}

bool SameGroup(const Record& a, const Record& b) {
    return a.arena == b.arena && PlayersBucket(a.players) == PlayersBucket(b.players);
}

}  // namespace

int PlayersBucket(int players) { return std::clamp(players, 1, 4); }

std::optional<Record> ParseRecord(std::string_view line) {
    if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
    const auto w = Words(line);
    if (w.size() != 8 || w[0] != "v1") return std::nullopt;
    Record r;
    r.arena = std::string(w[1]);
    if (!Num(w[2], r.players) || r.players < 1) return std::nullopt;
    if (!Num(w[3], r.wave) || !Num(w[4], r.time_ms) || !Num(w[5], r.kills) || !Num(w[6], r.level)) return std::nullopt;
    if (w[7].size() != 10 || w[7][4] != '-' || w[7][7] != '-') return std::nullopt;
    r.date = std::string(w[7]);
    return r;
}

std::string FormatRecord(const Record& r) {
    return "v1 " + r.arena + " " + std::to_string(r.players) + " " + std::to_string(r.wave) + " " +
           std::to_string(r.time_ms) + " " + std::to_string(r.kills) + " " + std::to_string(r.level) + " " +
           (r.date.empty() ? std::string("0000-00-00") : r.date);
}

bool Better(const Record& a, const Record& b) {
    if (a.wave != b.wave) return a.wave > b.wave;
    return a.time_ms < b.time_ms;
}

Recorded AddRecord(std::string_view file_text, const Record& r) {
    std::vector<std::string> unknown;
    std::vector<Record> known;
    std::size_t at = 0;
    while (at < file_text.size()) {
        const std::size_t end = file_text.find('\n', at);
        std::string_view line = file_text.substr(at, end == std::string_view::npos ? std::string_view::npos : end - at);
        at = end == std::string_view::npos ? file_text.size() : end + 1;
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        if (line.empty()) continue;
        if (auto rec = ParseRecord(line)) {
            known.push_back(std::move(*rec));
        } else {
            unknown.emplace_back(line);
        }
    }
    Recorded out;
    out.new_record = std::none_of(known.begin(), known.end(),
                                  [&](const Record& k) { return SameGroup(k, r) && !Better(r, k); });
    known.push_back(r);
    // Groups in the order they first come; each its best kRecordsKept, best first (a tie keeps the older first).
    std::vector<Record> kept;
    std::vector<bool> done(known.size(), false);
    for (std::size_t i = 0; i < known.size(); ++i) {
        if (done[i]) continue;
        std::vector<Record> group;
        for (std::size_t j = i; j < known.size(); ++j) {
            if (!done[j] && SameGroup(known[i], known[j])) {
                done[j] = true;
                group.push_back(known[j]);
            }
        }
        std::stable_sort(group.begin(), group.end(), Better);
        if (group.size() > kRecordsKept) group.resize(kRecordsKept);
        for (auto& g : group) {
            if (g == r) out.kept = true;
            kept.push_back(std::move(g));
        }
    }
    for (const auto& u : unknown) out.text += u + "\n";
    for (const auto& k : kept) out.text += FormatRecord(k) + "\n";
    return out;
}

}  // namespace CoopRogue
