// Tests for issue #242's per-actor note trims, memory probe line and low-memory warning (lichii/hook/coop_mem_probe.h).
#include <doctest/doctest.h>

#include <algorithm>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "coop_mem_probe.h"

using CoopMemProbe::kNoteCap;
using CoopMemProbe::TrimToLive;

namespace {
// A fake scene's actor addresses: each area change gives new ones (as a real heap gives, often unseen before).
std::vector<std::uint64_t> SceneActors(std::uint64_t area, std::size_t n) {
    std::vector<std::uint64_t> out;
    for (std::size_t i = 0; i < n; ++i) {
        out.push_back(0x1'0000'0000ull + area * 0x10'0000ull + i * 0x400ull);
    }
    return out;
}
}  // namespace

TEST_CASE("mem probe: a note table trimmed each frame stays bounded over 500 area changes and 100k frames") {
    // As the Mover: checked_sample_ / played_at_ get one entry per played copy each frame; TrimToLive with this play
    // list each frame. Before #242 nothing trimmed them: 500 areas x 300 actors = 150000 entries kept.
    std::unordered_map<std::uint64_t, std::uint64_t> checked;
    std::unordered_map<std::uint64_t, std::pair<std::string, std::uint64_t>> played;
    std::size_t largest = 0;
    std::uint64_t frame = 0;
    for (std::uint64_t area = 0; area < 500; ++area) {
        const auto live = SceneActors(area, 300);
        const std::unordered_set<std::uint64_t> live_set(live.begin(), live.end());
        for (int f = 0; f < 200; ++f, ++frame) {   // 500 x 200 = 100k frames
            for (const std::uint64_t a : live) {
                checked[a] = frame;
                played[a] = {"Wait", frame};
            }
            const auto is_live = [&live_set](std::uint64_t k) { return live_set.contains(k); };
            TrimToLive(checked, kNoteCap, is_live);
            TrimToLive(played, kNoteCap, is_live);
            largest = std::max({largest, checked.size(), played.size()});
        }
    }
    CHECK(frame == 100'000);
    CHECK(largest <= kNoteCap + 300);   // at most the cap plus one frame's new copies before the trim
    CHECK(checked.size() <= kNoteCap);
    CHECK(played.size() <= kNoteCap);
    // The live copies of the last area are kept: their notes still work.
    for (const std::uint64_t a : SceneActors(499, 300)) {
        CHECK(checked.contains(a));
    }
}

TEST_CASE("mem probe: a log-once set trimmed by the live list stays bounded (anim_logged_, not_built_said)") {
    std::set<std::uint64_t> said;
    std::size_t largest = 0;
    for (std::uint64_t area = 0; area < 500; ++area) {
        const auto live = SceneActors(area, 250);
        const std::set<std::uint64_t> live_set(live.begin(), live.end());
        TrimToLive(said, kNoteCap, [&live_set](std::uint64_t a) { return live_set.contains(a); });
        said.insert(live.begin(), live.end());
        largest = std::max(largest, said.size());
    }
    CHECK(largest <= kNoteCap + 250);
}

TEST_CASE("mem probe: under the cap nothing is dropped, all live over the cap clears it") {
    std::unordered_map<std::uint64_t, int> t;
    for (std::uint64_t i = 0; i < 10; ++i) t[i] = 1;
    CHECK(TrimToLive(t, 10, [](std::uint64_t) { return false; }) == 0);
    CHECK(t.size() == 10);
    CHECK(TrimToLive(t, 4, [](std::uint64_t k) { return k < 2; }) == 8);
    CHECK(t.size() == 2);
    for (std::uint64_t i = 0; i < 10; ++i) t[i] = 1;
    CHECK(TrimToLive(t, 4, [](std::uint64_t) { return true; }) == 10);   // still over the cap: cleared (notes only)
    CHECK(t.empty());
}

TEST_CASE("mem probe: the line names free commit, ours, actors and notes") {
    CoopMemProbe::Note(CoopMemProbe::Source::walk, {120, 300, 3u << 20});
    CoopMemProbe::Note(CoopMemProbe::Source::plays, {0, 50, 1});
    const CoopMemProbe::Counts c = CoopMemProbe::Read();
    CHECK(c.actors == 120);
    CHECK(c.notes == 350);
    CHECK(CoopMemProbe::Line(5120, c) == "mem: commit_free=5120 ours=4 actors=120 notes=350");
    CHECK(CoopMemProbe::Line(std::nullopt, {}) == "mem: commit_free=? ours=0 actors=0 notes=0");
    CoopMemProbe::Note(CoopMemProbe::Source::walk, {});
    CoopMemProbe::Note(CoopMemProbe::Source::plays, {});
}

TEST_CASE("mem probe: the low-memory warning comes once per low spell") {
    CoopMemProbe::LowCommit low;
    CHECK_FALSE(low.Check(8000));
    const auto first = low.Check(900);
    REQUIRE(first);
    CHECK(first->find("900 MB left") != std::string::npos);
    CHECK_FALSE(low.Check(500));    // still low: not again
    CHECK_FALSE(low.Check(1500));   // between the marks: not re-armed
    CHECK_FALSE(low.Check(900));
    CHECK_FALSE(low.Check(3000));   // back over kRearmMb
    CHECK(low.Check(800));          // a new low spell: said again
}

TEST_CASE("mem probe: the notice is taken once") {
    CHECK(CoopMemProbe::TakeNotice().empty());
    CoopMemProbe::PostNotice("low");
    CHECK(CoopMemProbe::TakeNotice() == "low");
    CHECK(CoopMemProbe::TakeNotice().empty());
}
