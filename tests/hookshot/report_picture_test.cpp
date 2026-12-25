// SPDX-License-Identifier: GPL-3.0-or-later
// The report's picture (hookshot/src/coop_report_picture.h): made small, written as a plain PNG, read back.
#include <doctest/doctest.h>

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include "coop_png.h"
#include "coop_report_picture.h"
#include "coop_test_paths.hpp"

using namespace CoopReportPicture;

namespace {
Rgb Noise(int w, int h) {
    Rgb p;
    p.width = w, p.height = h;
    std::uint32_t v = 12345;
    for (int i = 0; i < w * h * 3; ++i) {
        v = v * 1103515245u + 12345u;
        p.rgb.push_back(static_cast<std::uint8_t>(v >> 16));
    }
    return p;
}

std::vector<std::uint8_t> Rgba(const Rgb& p) {
    std::vector<std::uint8_t> out;
    for (std::size_t i = 0; i < p.rgb.size(); i += 3) out.insert(out.end(), {p.rgb[i], p.rgb[i + 1], p.rgb[i + 2], 255});
    return out;
}

// The file's chunks, "IHDR IDAT IEND".
std::string Chunks(const std::string& f) {
    std::string out;
    const auto at = [&](std::size_t i) { return static_cast<std::uint32_t>(static_cast<std::uint8_t>(f[i])); };
    for (std::size_t i = 8; i + 12 <= f.size();) {
        const std::uint32_t n = at(i) << 24 | at(i + 1) << 16 | at(i + 2) << 8 | at(i + 3);
        out += (out.empty() ? "" : " ") + f.substr(i + 4, 4);
        i += 12 + n;
    }
    return out;
}
}  // namespace

TEST_CASE("report picture: a PNG our own reader reads back the same, three chunks, under the kit's 800 KB") {
    for (const Rgb& p : {Noise(1, 1), Noise(7, 5), Noise(640, 360), Rgb{16, 9, std::vector<std::uint8_t>(16 * 9 * 3, 200)}}) {
        const std::string f = Png(p);
        CHECK(Chunks(f) == "IHDR IDAT IEND");
        CHECK(f.size() <= 800u * 1024u);
        const auto back = CoopPng::Decode(reinterpret_cast<const std::uint8_t*>(f.data()), f.size());
        REQUIRE(back);
        CHECK(back->width == p.width);
        CHECK(back->height == p.height);
        CHECK(back->rgba == Rgba(p));
    }
    CHECK(Png({}).empty());
}

TEST_CASE("report picture: made to fit, its shape kept, never larger") {
    const auto size = [](int w, int h) {
        CoopPng::Image i;
        i.width = w, i.height = h;
        i.rgba.assign(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4, 50);
        const Rgb r = Fit(i, kMaxWidth, kMaxHeight);
        for (const std::uint8_t v : r.rgb) REQUIRE(v == 50);
        return std::pair(r.width, r.height);
    };
    CHECK(size(1920, 1080) == std::pair(640, 360));
    CHECK(size(1280, 800) == std::pair(576, 360));    // (Steam Deck)
    CHECK(size(5120, 1440) == std::pair(640, 180));   // (an ultra-wide screen)
    CHECK(size(320, 240) == std::pair(320, 240));
    CHECK(size(3000, 1) == std::pair(640, 1));
    CHECK(Fit(CoopPng::Image{}, 640, 360).rgb.empty());
}

TEST_CASE("report picture: each pixel is the mean of those it covers") {
    Rgb p;
    p.width = 4, p.height = 2;
    p.rgb = {0, 0, 0, 100, 0, 0, 9, 9, 9, 9, 9, 9, 0, 0, 0, 100, 40, 0, 9, 9, 9, 9, 9, 9};
    const Rgb r = Fit(p, 2, 1);
    CHECK(r.rgb == std::vector<std::uint8_t>{50, 10, 0, 9, 9, 9});
}

TEST_CASE("report picture: a screen wider than 4096 is read") {
    Rgb wide;
    wide.width = 5120, wide.height = 4;
    wide.rgb.assign(5120u * 4u * 3u, 7);
    const std::string f = Png(wide);
    const auto back = CoopPng::Decode(reinterpret_cast<const std::uint8_t*>(f.data()), f.size());
    REQUIRE(back);
    CHECK(back->width == 5120);
}

TEST_CASE("report picture: the kit's golden picture is read") {
    CHECK(CoopPng::Load(std::filesystem::path(COOP_TEST_SOURCE_DIR) / "fixtures" / "player-report" / "request-v1" / "picture.png"));
}

TEST_CASE("report picture: base64") {
    const auto b = [](const std::string& s) { return Base64(reinterpret_cast<const std::uint8_t*>(s.data()), s.size()); };
    CHECK(b("") == "");
    CHECK(b("M") == "TQ==");
    CHECK(b("Ma") == "TWE=");
    CHECK(b("Man") == "TWFu");
}
