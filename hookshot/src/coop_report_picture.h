// SPDX-License-Identifier: GPL-3.0-or-later
// The picture of a player's own problem report (design-ingame-bug-report-0153): Longshot saves the whole frame as a PNG
// (gfx.screenshot); this makes the small copy that is sent (at most 640x360, 8-bit RGB, chunks IHDR + IDAT + IEND only,
// the picture's bytes in stored deflate blocks: the report's zip compresses them) and the tiny one the Squadala window
// shows. No library; reading is CoopPng's. Never on a frame's thread: a 4K picture takes a good part of a second.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "coop_png.h"

namespace CoopReportPicture {

inline constexpr int kMaxWidth = 640, kMaxHeight = 360;   // the picture that is sent
inline constexpr int kPreviewWidth = 96, kPreviewHeight = 54;

struct Rgb {
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> rgb{};   // width * height * 3, rows top to bottom
};

// The picture made to fit in max_width x max_height, its shape kept, each pixel the mean of those it covers (never made
// larger). Its alpha is not read: a frame has none. An empty picture for a broken one.
Rgb Fit(const CoopPng::Image& image, int max_width, int max_height);
Rgb Fit(const Rgb& image, int max_width, int max_height);

// The picture as a PNG file's bytes ("" for an empty one). Each row has the filter that leaves the smallest numbers, so
// the report's zip gets small though the PNG itself is not compressed.
std::string Png(const Rgb& image);

std::string Base64(const std::uint8_t* data, std::size_t size);

}  // namespace CoopReportPicture
