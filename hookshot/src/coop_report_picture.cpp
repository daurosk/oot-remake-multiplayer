// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_report_picture.h"

#include <algorithm>
#include <array>
#include <cstdlib>

namespace CoopReportPicture {
namespace {

Rgb FitBytes(const std::uint8_t* px, int width, int height, int channels, int max_width, int max_height) {
    Rgb out;
    if (width <= 0 || height <= 0 || max_width <= 0 || max_height <= 0) return out;
    long long w = width, h = height;
    if (w > max_width || h > max_height) {
        if (w * max_height >= h * max_width) {   // (the width is what does not fit)
            h = std::max(1LL, h * max_width / w);
            w = max_width;
        } else {
            w = std::max(1LL, w * max_height / h);
            h = max_height;
        }
    }
    out.width = static_cast<int>(w);
    out.height = static_cast<int>(h);
    out.rgb.resize(static_cast<std::size_t>(w * h * 3));
    std::uint8_t* to = out.rgb.data();
    for (long long y = 0; y < h; ++y) {
        const long long y0 = y * height / h, y1 = std::max(y0 + 1, (y + 1) * height / h);
        for (long long x = 0; x < w; ++x) {
            const long long x0 = x * width / w, x1 = std::max(x0 + 1, (x + 1) * width / w);
            std::array<std::uint64_t, 3> sum{};
            for (long long sy = y0; sy < y1; ++sy) {
                const std::uint8_t* from = px + static_cast<std::size_t>((sy * width + x0) * channels);
                for (long long sx = x0; sx < x1; ++sx, from += channels) {
                    for (std::size_t c = 0; c < 3; ++c) sum[c] += from[c];
                }
            }
            const std::uint64_t n = static_cast<std::uint64_t>((y1 - y0) * (x1 - x0));
            for (std::size_t c = 0; c < 3; ++c) *to++ = static_cast<std::uint8_t>((sum[c] + n / 2) / n);
        }
    }
    return out;
}

void U32(std::string& s, std::uint32_t v) {   // (PNG's numbers: the high byte first)
    for (int shift = 24; shift >= 0; shift -= 8) s.push_back(static_cast<char>((v >> shift) & 0xFF));
}

std::uint32_t Crc(const std::string& s) {
    static const std::array<std::uint32_t, 256> table = [] {
        std::array<std::uint32_t, 256> t{};
        for (std::uint32_t i = 0; i < 256; ++i) {
            std::uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) != 0 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            t[i] = c;
        }
        return t;
    }();
    std::uint32_t c = 0xFFFFFFFFu;
    for (const char ch : s) c = table[(c ^ static_cast<std::uint8_t>(ch)) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

void Chunk(std::string& file, const char* type, const std::string& data) {
    U32(file, static_cast<std::uint32_t>(data.size()));
    const std::string body = std::string(type, 4) + data;
    file += body;
    U32(file, Crc(body));
}

int Paeth(int a, int b, int c) {
    const int p = a + b - c, pa = std::abs(p - a), pb = std::abs(p - b), pc = std::abs(p - c);
    return pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
}

}  // namespace

Rgb Fit(const CoopPng::Image& image, int max_width, int max_height) {
    if (image.width <= 0 || image.height <= 0 ||
        image.rgba.size() < static_cast<std::size_t>(image.width) * static_cast<std::size_t>(image.height) * 4) {
        return {};
    }
    return FitBytes(image.rgba.data(), image.width, image.height, 4, max_width, max_height);
}

Rgb Fit(const Rgb& image, int max_width, int max_height) {
    if (image.width <= 0 || image.height <= 0 ||
        image.rgb.size() < static_cast<std::size_t>(image.width) * static_cast<std::size_t>(image.height) * 3) {
        return {};
    }
    return FitBytes(image.rgb.data(), image.width, image.height, 3, max_width, max_height);
}

std::string Png(const Rgb& image) {
    const std::size_t stride = static_cast<std::size_t>(std::max(0, image.width)) * 3;
    const std::size_t height = static_cast<std::size_t>(std::max(0, image.height));
    if (stride == 0 || height == 0 || image.rgb.size() < stride * height) return {};
    // The rows, each with its filter's number before it.
    std::string raw;
    raw.reserve((stride + 1) * height);
    const std::vector<std::uint8_t> none(stride, 0);
    for (std::size_t y = 0; y < height; ++y) {
        const std::uint8_t* row = image.rgb.data() + y * stride;
        const std::uint8_t* up = y == 0 ? none.data() : row - stride;
        std::string best;
        std::uint64_t best_cost = 0;
        for (const int filter : {0, 1, 2, 4}) {   // (none, the pixel left, the pixel above, Paeth)
            std::string line(1, static_cast<char>(filter));
            line.reserve(stride + 1);
            std::uint64_t cost = 0;
            for (std::size_t i = 0; i < stride; ++i) {
                const int a = i >= 3 ? row[i - 3] : 0, b = up[i], c = i >= 3 ? up[i - 3] : 0;
                const int guess = filter == 0 ? 0 : filter == 1 ? a : filter == 2 ? b : Paeth(a, b, c);
                const std::uint8_t v = static_cast<std::uint8_t>(row[i] - guess);
                cost += static_cast<std::uint64_t>(std::abs(static_cast<int>(static_cast<std::int8_t>(v))));
                line.push_back(static_cast<char>(v));
            }
            if (best.empty() || cost < best_cost) {
                best = std::move(line);
                best_cost = cost;
            }
        }
        raw += best;
    }
    // zlib around stored blocks of at most 65535 bytes.
    std::string z("\x78\x01", 2);
    z.reserve(raw.size() + raw.size() / 65535 * 5 + 16);
    std::uint32_t a = 1, b = 0;   // (Adler-32)
    for (const char ch : raw) {
        a = (a + static_cast<std::uint8_t>(ch)) % 65521;
        b = (b + a) % 65521;
    }
    for (std::size_t at = 0; at < raw.size();) {
        const std::size_t n = std::min<std::size_t>(65535, raw.size() - at);
        z.push_back(at + n == raw.size() ? 1 : 0);
        const std::uint16_t len = static_cast<std::uint16_t>(n), not_len = static_cast<std::uint16_t>(~len);
        for (const std::uint16_t v : {len, not_len}) {
            z.push_back(static_cast<char>(v & 0xFF));
            z.push_back(static_cast<char>(v >> 8));
        }
        z.append(raw, at, n);
        at += n;
    }
    U32(z, (b << 16) | a);

    std::string file("\x89PNG\r\n\x1a\n", 8);
    std::string head;
    U32(head, static_cast<std::uint32_t>(image.width));
    U32(head, static_cast<std::uint32_t>(image.height));
    head += std::string("\x08\x02\x00\x00\x00", 5);   // (8 bits, RGB, not interlaced)
    Chunk(file, "IHDR", head);
    Chunk(file, "IDAT", z);
    Chunk(file, "IEND", {});
    return file;
}

std::string Base64(const std::uint8_t* data, std::size_t size) {
    static constexpr char kLetters[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((size + 2) / 3 * 4);
    for (std::size_t i = 0; i < size; i += 3) {
        const std::uint32_t v = (static_cast<std::uint32_t>(data[i]) << 16) |
                                (i + 1 < size ? static_cast<std::uint32_t>(data[i + 1]) << 8 : 0u) |
                                (i + 2 < size ? static_cast<std::uint32_t>(data[i + 2]) : 0u);
        out.push_back(kLetters[(v >> 18) & 63]);
        out.push_back(kLetters[(v >> 12) & 63]);
        out.push_back(i + 1 < size ? kLetters[(v >> 6) & 63] : '=');
        out.push_back(i + 2 < size ? kLetters[v & 63] : '=');
    }
    return out;
}

}  // namespace CoopReportPicture
