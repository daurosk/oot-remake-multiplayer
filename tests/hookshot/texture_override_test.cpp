// SPDX-License-Identifier: GPL-3.0-or-later
// Longshot's texture overrides (patch 0020): hookshot/src/coop_texture.c, the
// same file as the patch's host/coop_texture.c, built here with stand-ins for
// the two Longshot functions it calls.
#include <doctest/doctest.h>

#include <cstdint>
#include <cstring>
#include <vector>

#include "hos_coop_texture.h"

extern "C" {
void hos_coop_texture_made(const void* tex, std::uint64_t address, std::uint64_t size, std::uint32_t width,
                           std::uint32_t height, std::uint32_t levels, std::uint32_t format);
void hos_coop_texture_gone(const void* tex);
int hos_coop_textures(std::uint64_t size_min, std::uint64_t size_max, HosCoopTexture* out, int max,
                      std::uint64_t* generation);
int hos_coop_texture_override(std::uint64_t address, std::uint64_t serial, const void* bytes, std::uint64_t n);
int hos_coop_texture_overridden(std::uint64_t address, std::uint64_t n);
int hos_coop_texture_overlay(std::uint64_t address, std::uint8_t* data, std::uint64_t n);
int hos_coop_texture_paint(const void* from, const void* to, std::uint64_t n);

// Stand-ins: the guest's base is null here, so a marked page's pointer is its guest address.
static std::vector<std::pair<std::uint64_t, std::size_t>> g_marked;
std::uint8_t* hos_guest_base(void) {
    return nullptr;
}
void hos_mark_written(const void* p, std::size_t n) {
    g_marked.push_back({reinterpret_cast<std::uintptr_t>(p), n});
}
}

namespace {

// The texture of `tex` as the exe lists it (size kSize).
constexpr std::uint64_t kSize = 0x1000;
HosCoopTexture Listed(std::uint64_t address) {
    HosCoopTexture out[64];
    const int n = hos_coop_textures(kSize, kSize, out, 64, nullptr);
    for (int i = 0; i < n && i < 64; ++i) {
        if (out[i].address == address) {
            return out[i];
        }
    }
    return HosCoopTexture{};
}
std::vector<std::uint8_t> Seen(std::uint64_t address, std::size_t n, std::uint8_t guest) {
    std::vector<std::uint8_t> v(n, guest);
    hos_coop_texture_overlay(address, v.data(), n);
    return v;
}

}  // namespace

TEST_CASE("texture overrides: set on a texture the game has, read over the guest's bytes, taken away") {
    int a = 0;
    const std::uint64_t at = 0x10000000;
    std::uint64_t gen0 = 0, gen1 = 0;
    hos_coop_textures(1, 0, nullptr, 0, &gen0);
    hos_coop_texture_made(&a, at, kSize, 64, 64, 1, 0x42);
    hos_coop_textures(1, 0, nullptr, 0, &gen1);
    CHECK(gen1 != gen0);
    const HosCoopTexture t = Listed(at);
    REQUIRE(t.serial != 0);
    CHECK(t.width == 64);
    CHECK(t.format == 0x42);

    const std::uint8_t red[16] = {9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9};
    g_marked.clear();
    // Outside its storage, or with another serial: refused.
    CHECK(hos_coop_texture_override(at + kSize - 8, t.serial, red, 16) == 0);
    CHECK(hos_coop_texture_override(at, t.serial + 1000, red, 16) == 0);
    CHECK(hos_coop_texture_overridden(at, kSize) == 0);
    CHECK(g_marked.empty());
    // Inside: the overlay lays it at its offset of a range read part of the way in; the pages are marked.
    REQUIRE(hos_coop_texture_override(at + 0x100, t.serial, red, 16) == 1);
    CHECK(g_marked.size() == 1);
    CHECK(g_marked.back().first == at + 0x100);
    CHECK(hos_coop_texture_overridden(at, kSize) == 1);
    CHECK(hos_coop_texture_overridden(at + 0x200, 0x10) == 0);
    const auto seen = Seen(at + 0x108, 16, 1);   // the override's second half, then the guest's
    CHECK(seen == std::vector<std::uint8_t>{9, 9, 9, 9, 9, 9, 9, 9, 1, 1, 1, 1, 1, 1, 1, 1});
    // A new override over the same bytes replaces it.
    const std::uint8_t blue[8] = {5, 5, 5, 5, 5, 5, 5, 5};
    REQUIRE(hos_coop_texture_override(at + 0x104, t.serial, blue, 8) == 1);
    CHECK(Seen(at + 0x100, 16, 1) == std::vector<std::uint8_t>{1, 1, 1, 1, 5, 5, 5, 5, 5, 5, 5, 5, 1, 1, 1, 1});
    // Taken away: the guest's bytes again, marked.
    g_marked.clear();
    CHECK(hos_coop_texture_override(at, t.serial, nullptr, kSize) == 1);
    CHECK(hos_coop_texture_overridden(at, kSize) == 0);
    CHECK(g_marked.size() == 1);
    hos_coop_texture_gone(&a);
    CHECK(Listed(at).serial == 0);
}

TEST_CASE("texture overrides: a texture finalized or made again takes its overrides, a late call never lands on the next") {
    int a = 0, b = 0;
    const std::uint64_t at = 0x20000000;
    const std::uint8_t red[16] = {9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9};

    hos_coop_texture_made(&a, at, kSize, 64, 64, 1, 0);
    const std::uint64_t first = Listed(at).serial;
    REQUIRE(hos_coop_texture_override(at, first, red, 16) == 1);
    hos_coop_texture_gone(&a);
    CHECK(hos_coop_texture_overridden(at, kSize) == 0);

    // Another texture over the same storage: the old serial is refused there.
    hos_coop_texture_made(&b, at, kSize, 64, 64, 1, 0);
    const std::uint64_t second = Listed(at).serial;
    CHECK(second != first);
    CHECK(hos_coop_texture_override(at, first, red, 16) == 0);
    CHECK(hos_coop_texture_overridden(at, kSize) == 0);

    // Made again without a finalize (nvnTextureInitialize twice): a new serial, the override gone.
    REQUIRE(hos_coop_texture_override(at, second, red, 16) == 1);
    hos_coop_texture_made(&b, at, kSize, 64, 64, 1, 0);
    CHECK(Listed(at).serial != second);
    CHECK(hos_coop_texture_overridden(at, kSize) == 0);
    // Taking away with a stale serial leaves the new texture's override.
    const std::uint64_t third = Listed(at).serial;
    REQUIRE(hos_coop_texture_override(at, third, red, 16) == 1);
    CHECK(hos_coop_texture_override(at, second, nullptr, kSize) == 1);
    CHECK(hos_coop_texture_overridden(at, kSize) == 1);
    hos_coop_texture_gone(&b);
    CHECK(hos_coop_texture_overridden(at, kSize) == 0);
}

TEST_CASE("texture paintings (fix-donor-tunic-flash-0142): a texture made with a painting's texels is drawn so from the start") {
    // The guest's base is null here: a texture's storage is real memory, its address the pointer.
    constexpr std::size_t kN = 0x400;
    std::vector<std::uint8_t> from(kN), to(kN), again(kN);
    for (std::size_t i = 0; i < kN; ++i) {
        from[i] = static_cast<std::uint8_t>(i * 7 + 1);
        to[i] = static_cast<std::uint8_t>(i * 3 + 2);
        again[i] = static_cast<std::uint8_t>(i * 5 + 3);
    }
    std::vector<std::uint8_t> one(kSize, 0), two(kSize, 0), other(kSize, 0);
    std::memcpy(one.data(), from.data(), kN);
    std::memcpy(two.data(), from.data(), kN);
    const auto addr = [](std::vector<std::uint8_t>& v) { return static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(v.data())); };
    const auto drawn = [&](std::vector<std::uint8_t>& v) {
        std::vector<std::uint8_t> d(v.begin(), v.begin() + kN);
        if (hos_coop_texture_overridden(addr(v), kSize)) hos_coop_texture_overlay(addr(v), d.data(), kN);
        return d;
    };
    int a = 0, b = 0, c = 0;

    // A texture the game has when the painting is asked for: painted at once.
    hos_coop_texture_made(&a, addr(one), kSize, 64, 64, 1, 0);
    REQUIRE(hos_coop_texture_paint(from.data(), to.data(), kN) == 1);
    CHECK(drawn(one) == to);
    CHECK(std::memcmp(one.data(), from.data(), kN) == 0);   // (the guest's memory left as it is)
    // Made again (nvnTextureInitialize over the same storage, 0.14.0: hundreds of times a session): painted with it,
    // before any upload, no module call in between.
    hos_coop_texture_made(&a, addr(one), kSize, 64, 64, 1, 0);
    CHECK(drawn(one) == to);
    // A new texture with those texels (a puppet's copy made anew): painted from its making.
    hos_coop_texture_made(&b, addr(two), kSize, 64, 64, 1, 0);
    CHECK(drawn(two) == to);
    // Other texels: never.
    hos_coop_texture_made(&c, addr(other), kSize, 64, 64, 1, 0);
    CHECK(hos_coop_texture_overridden(addr(other), kSize) == 0);
    // Its texels came after the making: painted at its upload (the renderer asks overridden first).
    std::memcpy(other.data(), from.data(), kN);
    CHECK(hos_coop_texture_overridden(addr(other), kSize) == 1);
    CHECK(drawn(other) == to);
    // Then the game put something else there: the painting is not laid over it.
    other[5] ^= 0xFF;
    std::vector<std::uint8_t> guest(other.begin(), other.begin() + kN);
    CHECK(drawn(other) == guest);
    // A module's own override over a painted texture replaces the painting there.
    const std::uint8_t red[16] = {9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9};
    REQUIRE(hos_coop_texture_override(addr(two), Listed(addr(two)).serial, red, 16) == 1);
    CHECK(drawn(two)[0] == 9);
    CHECK(drawn(two)[16] == from[16]);
    // Painted anew: what it lies on follows.
    g_marked.clear();
    REQUIRE(hos_coop_texture_paint(from.data(), again.data(), kN) == 1);
    CHECK(drawn(one) == again);
    CHECK_FALSE(g_marked.empty());
    // Taken away: the game's own texels again, and a texture made since is not painted.
    REQUIRE(hos_coop_texture_paint(from.data(), nullptr, kN) == 1);
    CHECK(drawn(one) == from);
    hos_coop_texture_made(&a, addr(one), kSize, 64, 64, 1, 0);
    CHECK(hos_coop_texture_overridden(addr(one), kSize) == 0);
    hos_coop_texture_override(addr(two), Listed(addr(two)).serial, nullptr, kSize);
    hos_coop_texture_gone(&a);
    hos_coop_texture_gone(&b);
    hos_coop_texture_gone(&c);
    CHECK(hos_coop_texture_overridden(addr(one), kSize) == 0);
    CHECK(hos_coop_texture_overridden(addr(two), kSize) == 0);
}
