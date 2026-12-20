// SPDX-License-Identifier: GPL-3.0-or-later
// fix-title-stuck-quiet-0144: the always-on made count's diff (lichii/hook/coop_made_diff.h).
#include <doctest/doctest.h>

#include <cstdint>
#include <vector>

#include "coop_made_diff.h"

namespace M = CoopMadeDiff;

TEST_CASE("made diff: new addresses against the last good scan, a first scan, a gap, another scene seed") {
    const std::vector<std::uint64_t> a{0x30, 0x10, 0x20};
    const std::vector<std::uint64_t> b{0x20, 0x40, 0x10, 0x30};
    const std::vector<std::uint64_t> c{0x10, 0x30};
    M::Tracker t;
    CHECK(t.Scan(a, 1000, true) == 0);    // (first scan: seeded)
    CHECK(t.Scan(a, 1033, true) == 0);    // (same list twice)
    CHECK(t.Scan(b, 1066, true) == 1);    // (one new address)
    CHECK(t.Scan(c, 1100, true) == 0);    // (two gone: none made)
    CHECK(t.Scan(b, 1133, true) == 2);    // (gone one scan and back: made again)
    CHECK(t.Scan(a, 1633, true) == 0);    // (500 ms: still counted, none new)
    CHECK(t.Scan(b, 2134, true) == 0);    // (gap 501 ms: seeded)
    CHECK(t.Scan(c, 2167, true) == 0);
    CHECK(t.Scan(b, 2200, false) == 0);   // (another scene: seeded)
    CHECK(t.Scan(c, 2233, true) == 0);
    CHECK(t.Scan(b, 2266, true) == 2);
    t.Reset();
    CHECK(t.Scan(a, 2300, true) == 0);    // (after Reset: a first scan again)
    // the pure helper
    const std::vector<std::uint64_t> last{1, 2, 3}, now{1, 2, 3, 4};
    CHECK(M::Made(last, last, 33, true, false) == 0);
    CHECK(M::Made(last, now, 33, true, false) == 1);
    CHECK(M::Made(last, now, 33, true, true) == 0);
    CHECK(M::Made(last, now, 501, true, false) == 0);
    CHECK(M::Made(last, now, 500, true, false) == 1);
    CHECK(M::Made(last, now, 33, false, false) == 0);
    const std::vector<std::uint64_t> gone{1, 3}, back{1, 2, 3};
    CHECK(M::Made(gone, back, 33, true, false) == 1);   // (an address gone one scan and back)
    // duplicates in a scan count once
    M::Tracker d;
    d.Scan(std::vector<std::uint64_t>{5}, 0, true);
    CHECK(d.Scan(std::vector<std::uint64_t>{7, 7, 5}, 33, true) == 1);
}
