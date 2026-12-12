// SPDX-License-Identifier: GPL-3.0-or-later
// Your Link's look changed in the pause menu (hookshot/src/coop_look.h) and
// its tunic rewritten in memory (coop_look_tunic.h).
#include <doctest/doctest.h>

#include <algorithm>
#include <cstring>
#include <cstdlib>
#include <iterator>
#include <fstream>
#include <filesystem>
#include <map>
#include <memory>
#include <new>
#include <set>
#include <string>
#include <vector>

#include "coop/protocol/codec.hpp"
#include "coop/protocol/messages.hpp"
#include "coop_colors.h"
#include "coop_look.h"
#include "coop_char_colours.h"
#include "coop_look_paint.h"
#include "coop_look_parts.h"
#include "coop_look_tunic.h"
#include "coop_settings.h"
#include "coop_title_menu.h"
#include "../test_temp.h"

using CoopLook::Look;
using CoopLook::Part;

namespace {

Look Tunic(std::optional<std::uint32_t> c) {
    Look l;
    l[Part::tunic] = c;
    return l;
}

// One block of the game's memory at `base` (anything else is not there), the
// textures the game made in it and Longshot's overrides of them, as
// host/coop_texture.c keeps them (patch 0020).
class FakeTextures final : public CoopLookTunic::Textures {
public:
    FakeTextures(std::uint64_t base, std::size_t size) : base_(base), bytes_(size) {}
    std::vector<CoopLookTunic::Live> List(std::uint64_t lo, std::uint64_t hi, std::uint64_t* generation) const override {
        std::vector<CoopLookTunic::Live> out;
        for (const auto& t : made_) {
            if (t.size >= lo && t.size <= hi) {
                out.push_back(t);
            }
        }
        if (generation != nullptr) {
            *generation = generation_;
        }
        return out;
    }
    bool Read(std::uint64_t a, void* out, std::size_t n) const override {
        if (!In(a, n)) {
            return false;
        }
        ++reads[a];
        max_read = std::max(max_read, n);
        std::memcpy(out, bytes_.data() + (a - base_), n);
        return true;
    }
    bool Override(std::uint64_t a, std::uint64_t serial, const void* in, std::size_t n) override {
        if (in == nullptr) {
            Drop(a, n);
            return true;
        }
        const bool inside = std::any_of(made_.begin(), made_.end(), [&](const auto& t) {
            return t.serial == serial && t.address <= a && a + n <= t.address + t.size;
        });
        if (!inside) {
            return false;
        }
        Drop(a, n);
        const auto* p = static_cast<const std::uint8_t*>(in);
        overrides_[a] = std::vector<std::uint8_t>(p, p + n);
        ++overridden;
        return true;
    }
    // fix-donor-tunic-flash-0142: Longshot's paintings (hos_coop_texture_paint), when paints_on (else an older game).
    bool Paint(const void* from, const void* to, std::size_t n) override {
        if (!paints_on) return false;
        const auto* f = static_cast<const std::uint8_t*>(from);
        std::vector<std::uint8_t> key(f, f + n);
        if (to == nullptr) {
            for (const std::uint64_t a : painted_[key]) Drop(a, n);
            painted_.erase(key);
            paints_.erase(key);
            return true;
        }
        const auto* t = static_cast<const std::uint8_t*>(to);
        paints_[key] = std::vector<std::uint8_t>(t, t + n);
        for (const std::uint64_t a : painted_[key]) overrides_[a] = paints_[key];
        for (const auto& m : made_) PaintMade(m);
        return true;
    }
    // The game makes a texture whose storage is [a, a + n) (its file already in memory).
    void Make(std::uint64_t a, std::uint64_t n) {
        Finalize(a);
        made_.push_back({a, n, ++serials_});
        ++generation_;
        PaintMade(made_.back());
    }
    bool paints_on = false;
    std::size_t paints() const { return paints_.size(); }
    void Finalize(std::uint64_t a) {
        for (auto it = made_.begin(); it != made_.end(); ++it) {
            if (it->address == a) {
                Drop(it->address, it->size);
                made_.erase(it);
                ++generation_;
                return;
            }
        }
    }
    // What the renderer draws at a: the game's memory with the overrides over it.
    std::vector<std::uint8_t> Drawn(std::uint64_t a, std::size_t n) const {
        std::vector<std::uint8_t> out(bytes_.begin() + static_cast<std::ptrdiff_t>(a - base_),
                                      bytes_.begin() + static_cast<std::ptrdiff_t>(a - base_ + n));
        for (const auto& [at, o] : overrides_) {
            for (std::size_t i = 0; i < o.size(); ++i) {
                if (at + i >= a && at + i < a + n) {
                    out[at + i - a] = o[i];
                }
            }
        }
        return out;
    }
    std::uint8_t* at(std::uint64_t a) { return bytes_.data() + (a - base_); }
    std::size_t overrides() const { return overrides_.size(); }
    int overridden = 0;
    mutable std::map<std::uint64_t, int> reads;   // Read calls by address
    mutable std::size_t max_read = 0;               // the largest Read asked for

private:
    // (as host/coop_texture.c paint_made: a texture nothing overrides whose memory holds a painting's texels)
    void PaintMade(const CoopLookTunic::Live& t) {
        if (overrides_.count(t.address) != 0 || !In(t.address, static_cast<std::size_t>(t.size))) return;
        for (const auto& [from, to] : paints_) {
            if (from.size() > t.size || std::memcmp(at(t.address), from.data(), from.size()) != 0) continue;
            overrides_[t.address] = to;
            painted_[from].push_back(t.address);
            return;
        }
    }
    // Byte keys compared with an explicit compare function: std::less<std::vector<std::uint8_t>> takes the
    // memcmp path, which GCC 13 -O2 flags as -Werror=stringop-overread (a false bound; Build full linux gcc).
    struct BytesLess {
        bool operator()(const std::vector<std::uint8_t>& a, const std::vector<std::uint8_t>& b) const {
            return std::lexicographical_compare(a.begin(), a.end(), b.begin(), b.end(),
                                                [](std::uint8_t x, std::uint8_t y) { return x < y; });
        }
    };
    std::map<std::vector<std::uint8_t>, std::vector<std::uint8_t>, BytesLess> paints_;
    std::map<std::vector<std::uint8_t>, std::vector<std::uint64_t>, BytesLess> painted_;
    void Drop(std::uint64_t a, std::uint64_t n) {
        for (auto it = overrides_.begin(); it != overrides_.end();) {
            it = it->first < a + n && a < it->first + it->second.size() ? overrides_.erase(it) : std::next(it);
        }
    }
    bool In(std::uint64_t a, std::size_t n) const { return a >= base_ && a + n <= base_ + bytes_.size(); }
    std::uint64_t base_;
    std::vector<std::uint8_t> bytes_;
    std::vector<CoopLookTunic::Live> made_;
    std::map<std::uint64_t, std::vector<std::uint8_t>> overrides_;
    std::uint64_t generation_ = 0, serials_ = 0;
};

constexpr std::uint64_t kOffset = 0x100;   // the texels' place in the texture's file
constexpr std::size_t kTexels = 256;
constexpr std::uint64_t kBase = 0x10000;   // where the fake heap starts

std::vector<std::uint8_t> TexelsOf(std::uint8_t seed) {
    std::vector<std::uint8_t> t(kTexels);
    for (std::size_t i = 0; i < t.size(); ++i) {
        t[i] = static_cast<std::uint8_t>(seed + i * 7);
    }
    return t;
}

// A puppet copy's texels as the pack writes them (look_live.py mark).
std::vector<std::uint8_t> Marked(std::vector<std::uint8_t> t, std::size_t copy) {
    CoopLookParts::Mark(t, copy);
    return t;
}

// A texture file's image at `address`: a header naming `name`, then the
// texels; and the game makes the texture over them.
void PutFile(FakeTextures& m, std::uint64_t address, const std::string& name, const std::vector<std::uint8_t>& texels) {
    std::uint8_t* p = m.at(address);
    std::memcpy(p, "BNTX", 4);
    std::memcpy(p + 0x40, name.c_str(), name.size() + 1);
    std::memcpy(p + kOffset - 16, "BRTD", 4);
    std::memcpy(p + kOffset, texels.data(), texels.size());
    m.Make(address + kOffset, texels.size());
}

using Named = std::vector<std::pair<std::string, std::vector<std::uint8_t>>>;

// A coop_look file, as tools/puppet_pack/look_live.py packs it.
std::vector<std::uint8_t> LookFile(const Named& textures) {
    std::vector<std::uint8_t> out = {'C', 'O', 'O', 'P', 'L', 'O', 'O', 'K'};
    const auto put = [&](std::uint64_t v, int bytes) {
        for (int i = 0; i < bytes; ++i) {
            out.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
        }
    };
    put(1, 4);
    put(textures.size(), 4);
    for (const auto& [name, texels] : textures) {
        std::string n = name;
        n.resize(64, '\0');
        out.insert(out.end(), n.begin(), n.end());
        put(kOffset, 8);
        put(texels.size(), 8);
        out.insert(out.end(), texels.begin(), texels.end());
    }
    return out;
}

std::shared_ptr<const CoopLookTunic::Texels> Colour(const Named& textures) {
    auto t = CoopLookTunic::Parse(LookFile(textures));
    REQUIRE(t);
    return std::make_shared<const CoopLookTunic::Texels>(std::move(*t));
}

// The renderer draws the texture at `at` in that seed's texels.
bool Drawn(const FakeTextures& m, std::uint64_t at, std::uint8_t seed) {
    return m.Drawn(at, kTexels) == TexelsOf(seed);
}
// The game's memory holds that seed's texels at `at`.
bool Holding(FakeTextures& m, std::uint64_t at, std::uint8_t seed) {
    return std::memcmp(m.at(at), TexelsOf(seed).data(), kTexels) == 0;
}

}  // namespace

TEST_CASE("look: a chosen look waits for the pause screen to close") {
    CoopLook::Choice c(Tunic(0x3070FF));
    CHECK(c.Shown() == Tunic(0x3070FF));
    CHECK_FALSE(c.Unpause());
    c.SetPending(Tunic(0xFF3030));
    CHECK(c.Shown() == Tunic(0xFF3030));
    CHECK(c.Worn() == Tunic(0x3070FF));   // nothing changes before the unpause
    const auto worn = c.Unpause();
    REQUIRE(worn);
    CHECK(*worn == Tunic(0xFF3030));
    CHECK(c.Worn() == Tunic(0xFF3030));
    CHECK_FALSE(c.Unpause());   // once
    // Choosing the worn look again takes the waiting one away.
    c.SetPending(Tunic(std::nullopt));
    c.SetPending(Tunic(0xFF3030));
    CHECK_FALSE(c.Unpause());
}

TEST_CASE("look: colours as the settings files and the puppet pack name them") {
    CHECK(CoopLook::ColourText(std::nullopt).empty());
    CHECK(CoopLook::ColourText(CoopColors::Parse("blue")) == "blue");
    CHECK(CoopLook::ColourText(0x123456u) == "#123456");
    CHECK(CoopColors::Parse(CoopLook::ColourText(0x123456u)) == 0x123456u);
    CHECK(CoopLook::TunicName(std::nullopt) == "green");
    CHECK(CoopLook::TunicName(CoopColors::Parse("green")) == "green");
    CHECK(CoopLook::TunicName(CoopColors::Parse("blue")) == "blue");
    CHECK(CoopLook::TunicName(0xF03020u) == "red");   // the nearest pack colour
}

TEST_CASE("look: the colour is saved in coop-options.ini for a kit, else in coop.ini") {
    std::string coop = "server = 1.2.3.4\n";
    std::string options = "# color = blue\nLICHII_COOP_TUNICS=1\n";
    CHECK(CoopLook::WriteSettings(Tunic(CoopColors::Parse("red")), coop, &options));
    CHECK(coop == "server = 1.2.3.4\n");
    CHECK(options == "color = red\nLICHII_COOP_TUNICS=1\n");
    CHECK_FALSE(CoopLook::WriteSettings(Tunic(CoopColors::Parse("red")), coop, &options));   // unchanged
    CHECK(CoopLook::WriteSettings(Tunic(std::nullopt), coop, &options));
    CHECK(options.rfind("color", 0) != 0);   // commented out: the player number's colour
    CHECK_FALSE(CoopTitleMenu::IniGet(options, "color").has_value());
    CHECK(CoopLook::WriteSettings(Tunic(0x123456u), coop, nullptr));
    CHECK(coop == "server = 1.2.3.4\ncolor = #123456\n");
}

TEST_CASE("look: every part has its number, a key and a row, and the numbers never move") {
    std::set<std::string> keys;
    for (std::size_t i = 0; i < CoopLook::kParts; ++i) {
        const auto part = CoopLook::PartOf(static_cast<std::uint8_t>(i));
        REQUIRE(part);
        const CoopLook::PartInfo& info = CoopLook::InfoOf(*part);
        CHECK(info.part == *part);
        CHECK(keys.insert(info.key).second);
        CHECK(std::string(info.item).size() > 0);
        CHECK(std::string(info.name).size() > 0);
    }
    CHECK_FALSE(CoopLook::PartOf(static_cast<std::uint8_t>(CoopLook::kParts)));
    // The numbers are the settings' and the network's: they never change.
    CHECK(static_cast<int>(Part::tunic) == 0);
    CHECK(static_cast<int>(Part::hylian_frame) == 3);
    CHECK(static_cast<int>(Part::master_blade) == 11);
    CHECK(static_cast<int>(Part::gauntlets) == 16);
    CHECK(static_cast<int>(Part::cap_trim) == 17);
    CHECK(static_cast<int>(Part::char_hair) == 20);   // (npc-customize: a character's own parts)
    CHECK(static_cast<int>(Part::char_eyes) == 21);
    CHECK(static_cast<int>(Part::char_cloth1) == 22);
    CHECK(static_cast<int>(Part::char_gear) == 25);
    CHECK(CoopCharColours::kCharHairPart == static_cast<int>(Part::char_hair));   // (the dresser's numbers are these)
    CHECK(CoopCharColours::kCharEyesPart == static_cast<int>(Part::char_eyes));
    CHECK(CoopCharColours::kCharCloth1Part == static_cast<int>(Part::char_cloth1));
    CHECK(CoopCharColours::kCharGearPart == static_cast<int>(Part::char_gear));
    CHECK(CoopCharColours::kLinkEyesPart == static_cast<int>(Part::eyes));
    CHECK(CoopCharColours::kLinkHairPart == static_cast<int>(Part::hair));
    CHECK(CoopCharColours::kLinkVestPart == static_cast<int>(Part::link_vest));   // (look-link-cs)
    CHECK(CoopCharColours::kLinkLeatherPart == static_cast<int>(Part::link_leather));
    CHECK(CoopCharColours::kLinkGearPart == static_cast<int>(Part::link_gear));
    CHECK(static_cast<int>(Part::navi_body) == 30);   // (row 316)
    CHECK(static_cast<int>(Part::navi_glow) == 31);
    CHECK(static_cast<int>(Part::navi_wings) == 32);
    CHECK(CoopLook::kParts == 37);
}

TEST_CASE("look (look-link-cs): Link's vest, leather and equipment are saved and read back") {
    Look look;
    look[Part::link_vest] = CoopColors::Parse("red");
    look[Part::link_leather] = CoopColors::Parse("black");
    look[Part::link_gear] = CoopLook::kGearHidden;
    std::string ini;
    CHECK(CoopLook::WriteSettings(look, ini, nullptr));
    CHECK(ini.find("look_link_gear = hidden") != std::string::npos);
    CHECK(ini.find("look_link_vest") != std::string::npos);
    std::vector<std::string> errors;
    const Look back = CoopLook::ReadParts(ini, &errors);
    CHECK(errors.empty());
    CHECK(back[Part::link_vest] == look[Part::link_vest]);
    CHECK(back[Part::link_leather] == look[Part::link_leather]);
    CHECK(back[Part::link_gear] == CoopLook::kGearHidden);
    CHECK(CoopLook::ReadParts("look_link_gear = maybe\n", &errors)[Part::link_gear] == std::nullopt);
    CHECK_FALSE(errors.empty());
}

TEST_CASE("look (row 316): Navi's three parts are saved and read back, the Dark preset's colours among them") {
    Look look;
    look[Part::navi_body] = CoopLook::kDarkNaviBody;
    look[Part::navi_glow] = CoopLook::kDarkNaviGlow;
    look[Part::navi_wings] = CoopLook::kDarkNaviWings;
    std::string ini;
    CHECK(CoopLook::WriteSettings(look, ini, nullptr));
    CHECK(ini.find("look_navi_body") != std::string::npos);
    CHECK(ini.find("look_navi_glow") != std::string::npos);
    CHECK(ini.find("look_navi_wings") != std::string::npos);
    std::vector<std::string> errors;
    const Look back = CoopLook::ReadParts(ini, &errors);
    CHECK(errors.empty());
    CHECK(back == look);
    CHECK(CoopLook::IsNaviPart(Part::navi_glow));
    CHECK_FALSE(CoopLook::IsNaviPart(Part::link_gear));
    CHECK_FALSE(CoopLook::IsCharacterPart(Part::navi_body));   // (on every character's Customize: Navi is yours)
}

// Epona's four parts: saved, read back and sent as any colour (join mid-game and 3+ players: the same PLAYER_LOOK, one
// per player, as every part).
TEST_CASE("look: Epona's four parts are saved, read back and sent to the others") {
    Look look;
    look[Part::horse_coat] = CoopColors::Parse("black");
    look[Part::horse_mane] = CoopColors::Parse("white");
    look[Part::horse_saddle] = CoopColors::Parse("red");
    look[Part::horse_eyes] = CoopColors::Parse("blue");
    std::string ini;
    CHECK(CoopLook::WriteSettings(look, ini, nullptr));
    CHECK(ini.find("look_horse_coat") != std::string::npos);
    CHECK(ini.find("look_horse_eyes") != std::string::npos);
    std::vector<std::string> errors;
    CHECK(CoopLook::ReadParts(ini, &errors) == look);
    CHECK(errors.empty());
    const auto wire = CoopLook::Wire(look);
    REQUIRE(wire.size() == 4);
    CHECK(wire[0].first == 33);
    CHECK(wire[3].first == 36);
    CHECK(CoopLook::FromWire(wire) == look);
    CHECK(CoopLook::IsHorsePart(Part::horse_saddle));
    CHECK_FALSE(CoopLook::IsHorsePart(Part::navi_wings));
    CHECK_FALSE(CoopLook::IsCharacterPart(Part::horse_coat));   // (on every character's Customize: Epona is yours)
}

TEST_CASE("look (row 354): Dark = an indigo body, a dim violet glow (never pink, never black), pale wings") {
    const auto ch = [](std::uint32_t c, int shift) { return static_cast<int>(c >> shift & 0xFF); };
    // The glow: blue the strongest, red over green (violet), not near black, and dark (row 358: 6A40C0 clipped the
    // halo's bright core to white up close): blue at most 0x50, red and green well under it.
    const std::uint32_t g = CoopLook::kDarkNaviGlow;
    CHECK(ch(g, 0) > ch(g, 16));
    CHECK(ch(g, 16) > ch(g, 8));
    CHECK(ch(g, 0) >= 0x30);
    CHECK(ch(g, 0) <= 0x50);
    CHECK(ch(g, 16) * 2 <= ch(g, 0));
    CHECK(ch(g, 8) * 4 <= ch(g, 0));
    // The body: deep indigo (blue over red over green). The wings: pale (every channel high).
    const std::uint32_t b = CoopLook::kDarkNaviBody;
    CHECK(ch(b, 0) > ch(b, 16));
    CHECK(ch(b, 16) > ch(b, 8));
    for (const int s : {0, 8, 16}) CHECK(ch(CoopLook::kDarkNaviWings, s) >= 0xB0);
    // An rc kit's saved Dark (its pink glow E0206A) reads back as today's Dark; a free pink glow stays pink.
    const std::string rc = "look_navi_body = #2A1050\nlook_navi_glow = #E0206A\nlook_navi_wings = #B8C4D8\n";
    const Look back = CoopLook::ReadParts(rc);
    CHECK(back[Part::navi_glow] == CoopLook::kDarkNaviGlow);
    CHECK(back[Part::navi_body] == CoopLook::kDarkNaviBody);
    const Look free = CoopLook::ReadParts("look_navi_glow = #E0206A\n");
    CHECK(free[Part::navi_glow] == 0xE0206Au);
    // Row 358: the rc9-rc12 kits' saved Dark (glow 6A40C0) reads back as today's Dark too; a free 6A40C0 stays.
    const Look rc2 = CoopLook::ReadParts("look_navi_body = #2A1050\nlook_navi_glow = #6A40C0\nlook_navi_wings = #B8C4D8\n");
    CHECK(rc2[Part::navi_glow] == CoopLook::kDarkNaviGlow);
    CHECK(CoopLook::ReadParts("look_navi_glow = #6A40C0\n")[Part::navi_glow] == 0x6A40C0u);
}

TEST_CASE("look (npc-customize): a character's parts are saved, read back and sent like the others") {
    Look look;
    look[Part::char_hair] = 0xC02020u;
    look[Part::char_cloth2] = CoopColors::Parse("blue");
    look[Part::char_gear] = CoopLook::kGearHidden;
    std::string coop = "server = 1.2.3.4\n";
    CHECK(CoopLook::WriteSettings(look, coop, nullptr));
    CHECK(coop.find("look_char_hair = #C02020") != std::string::npos);
    CHECK(coop.find("look_char_cloth2 = blue") != std::string::npos);
    CHECK(coop.find("look_char_gear = hidden") != std::string::npos);
    std::vector<std::string> errors;
    const Look back = CoopLook::ReadParts(coop, &errors);
    CHECK(errors.empty());
    CHECK(back[Part::char_hair] == 0xC02020u);
    CHECK(back[Part::char_cloth2] == look[Part::char_cloth2]);
    CHECK(back[Part::char_gear] == CoopLook::kGearHidden);
    CHECK_FALSE(CoopLook::ReadParts("look_char_gear = shown\n")[Part::char_gear]);
    CoopLook::ReadParts("look_char_gear = maybe\n", &errors);
    CHECK(errors.size() == 1);
    // the wire: by number, and back
    const auto wire = CoopLook::Wire(look);
    REQUIRE(wire.size() == 3);
    CHECK(wire[0] == std::pair<std::uint8_t, std::uint32_t>{20, 0xC02020u});
    CHECK(wire[2] == std::pair<std::uint8_t, std::uint32_t>{25, CoopLook::kGearHidden});
    CHECK(CoopLook::FromWire(wire) == look);
    // unset again: its line leaves the file
    look[Part::char_gear].reset();
    CHECK(CoopLook::WriteSettings(look, coop, nullptr));
    CHECK_FALSE(CoopTitleMenu::IniGet(coop, "look_char_gear").has_value());   // (IniUnset leaves it as a "# " comment)
    CHECK_FALSE(CoopLook::ReadParts(coop)[Part::char_gear]);
}

TEST_CASE("look: LICHII_COOP_LOOK (an in-game test's parts) reads as the settings would, and names a bad pair") {
    std::vector<std::string> errors;
    const Look look = CoopLook::ReadParts(CoopLook::EnvParts(" cap_trim:yellow , boots:#FF0000,", &errors), &errors);
    CHECK(errors.empty());
    CHECK(look[Part::cap_trim] == CoopColors::Parse("yellow"));
    CHECK(look[Part::boots] == 0xFF0000u);
    CHECK(CoopLook::Wire(look).size() == 2);   // nothing else: a lane file's leftovers never count
    CHECK(CoopLook::EnvParts("cap_trim_hoods:on") == "look_cap_trim_hoods = on\n");
    // the tunic is LICHII_COOP_COLOR's; a key that is no part, or no ':'
    CHECK(CoopLook::EnvParts("tunic:blue,nose:red,cap_trim", &errors).empty());
    CHECK(errors.size() == 3);
}

TEST_CASE("look: every part is saved under its own key, and read back") {
    Look look;
    look[Part::tunic] = CoopColors::Parse("red");
    look[Part::hylian_frame] = 0xE0C030u;
    look[Part::master_hilt] = CoopColors::Parse("blue");
    std::string coop = "server = 1.2.3.4\n";
    CHECK(CoopLook::WriteSettings(look, coop, nullptr));
    CHECK(coop == "server = 1.2.3.4\ncolor = red\nlook_hylian_frame = #E0C030\nlook_master_hilt = blue\n");
    std::vector<std::string> errors;
    const Look back = CoopLook::ReadParts(coop, &errors);
    CHECK(errors.empty());
    CHECK_FALSE(back[Part::tunic]);   // the tunic comes with the co-op settings, not here
    CHECK(back[Part::hylian_frame] == 0xE0C030u);
    CHECK(back[Part::master_hilt] == CoopColors::Parse("blue"));
    CHECK_FALSE(back[Part::boots]);
    // A part set back to the game's own is commented out; one never set stays out of the file.
    look[Part::hylian_frame].reset();
    CHECK(CoopLook::WriteSettings(look, coop, nullptr));
    CHECK_FALSE(CoopTitleMenu::IniGet(coop, "look_hylian_frame").has_value());
    CHECK(coop.find("look_boots") == std::string::npos);
    CHECK(CoopLook::ReadParts("look_boots = sparkly\n", &errors) == Look{});
    CHECK(errors.size() == 1);
}

TEST_CASE("look: the wire form lists the set parts by number") {
    Look look;
    look[Part::zora_tunic] = 0x102030u;
    look[Part::boots] = 0xFFFFFFu;
    const auto wire = CoopLook::Wire(look);
    REQUIRE(wire.size() == 2);
    CHECK(wire[0] == std::pair<std::uint8_t, std::uint32_t>{2, 0x102030u});
    CHECK(wire[1] == std::pair<std::uint8_t, std::uint32_t>{15, 0xFFFFFFu});
    CHECK(CoopLook::FromWire(wire) == look);
    // A part a newer build has is passed over.
    CHECK(CoopLook::FromWire({{2, 0x102030u}, {15, 0xFFFFFFu}, {40, 1u}}) == look);
    CHECK(CoopLook::Wire(Look{}).empty());
}

TEST_CASE("look: the module applies a chosen look on the frame after the unpause, once") {
    std::vector<Look> applied;
    CoopLook::Init(Tunic(std::nullopt), [&](const Look& l) { applied.push_back(l); });
    CoopLook::Frame();
    CHECK(applied.empty());   // the start's look is not applied again
    CoopLook::SetPending(Tunic(0x3070FF));
    CoopLook::Frame();
    CHECK(applied.empty());   // still paused
    CHECK(CoopLook::Shown() == Tunic(0x3070FF));
    CHECK(CoopLook::Worn() == Tunic(std::nullopt));
    CoopLook::ApplyOnUnpause();
    CoopLook::Frame();
    REQUIRE(applied.size() == 1);
    CHECK(applied[0] == Tunic(0x3070FF));
    CHECK(CoopLook::Worn() == Tunic(0x3070FF));
    CoopLook::Frame();
    CoopLook::ApplyOnUnpause();   // a pause with no change
    CoopLook::Frame();
    CHECK(applied.size() == 1);
    CoopLook::Init({}, nullptr);
}

TEST_CASE("look tunic: look files are read whole or not at all") {
    const auto file = LookFile({{"Tile_A", TexelsOf(1)}, {"Vest", TexelsOf(2)}});
    const auto t = CoopLookTunic::Parse(file);
    REQUIRE(t);
    REQUIRE(t->size() == 2);
    CHECK((*t)[1].name == "Vest");
    CHECK((*t)[1].offset == kOffset);
    CHECK((*t)[1].texels == TexelsOf(2));
    std::string why;
    CHECK_FALSE(CoopLookTunic::Parse({file.begin(), file.end() - 1}, &why));
    CHECK(why == "the look file is cut short");
    auto other = file;
    other[8] = 2;   // another version
    CHECK_FALSE(CoopLookTunic::Parse(other));
    CHECK(CoopLookTunic::SameLayout(*t, *Colour({{"Tile_A", TexelsOf(9)}, {"Vest", TexelsOf(8)}})));
    CHECK_FALSE(CoopLookTunic::SameLayout(*t, *Colour({{"Tile_A", TexelsOf(9)}})));
}

TEST_CASE("look tunic: a texture is known by its exact texels, with no file in front, a marked copy left alone") {
    FakeTextures m(kBase, 0x10000);
    const auto green = Colour({{"Tile_A", TexelsOf(1)}});
    std::memcpy(m.at(kBase + 0x3000), TexelsOf(1).data(), kTexels);
    m.Make(kBase + 0x3000, kTexels);   // your own: the game copied the texels into its texture memory
    std::memcpy(m.at(kBase + 0x4000), Marked(TexelsOf(1), 2).data(), kTexels);
    m.Make(kBase + 0x4000, kTexels);   // a puppet's copy 2: the same texels, marked
    m.Make(kBase + 0x20000, kTexels);  // a storage outside the readable memory

    const auto found = CoopLookTunic::Find(m, {green});
    REQUIRE(found.places.size() == 1);
    CHECK(found.places[0].address == kBase + 0x3000);
    CHECK(found.listed == 3);
    CHECK(found.unread == 1);
    CHECK(found.heads == 1);
}

TEST_CASE("look tunic: a large texture is compared a piece at a time, its last byte too (row 260)") {
    // Larger than one piece and not a whole number of them: the compare reads the game's memory in pieces of at most
    // kComparePiece (a buffer on the worker's stack, no heap per texture) and still sees every byte.
    constexpr std::size_t kLarge = 3 * CoopLookTunic::kComparePiece + 100;
    std::vector<std::uint8_t> texels(kLarge);
    for (std::size_t i = 0; i < texels.size(); ++i) {
        texels[i] = static_cast<std::uint8_t>(i * 13 + i / 251);
    }
    FakeTextures m(kBase, 0x40000);
    std::memcpy(m.at(kBase + 0x1000), texels.data(), kLarge);
    m.Make(kBase + 0x1000, kLarge);   // the same texels
    std::memcpy(m.at(kBase + 0x20000), texels.data(), kLarge);
    m.at(kBase + 0x20000)[kLarge - 1] ^= 0xFF;
    m.Make(kBase + 0x20000, kLarge);   // the same but its very last byte

    const auto colour = std::make_shared<const CoopLookTunic::Texels>(
        CoopLookTunic::Texels{CoopLookTunic::Texture{"Big", 0, texels}});
    const auto found = CoopLookTunic::Find(m, {colour});
    REQUIRE(found.places.size() == 1);
    CHECK(found.places[0].address == kBase + 0x1000);
    CHECK(found.places[0].size == kLarge);
    CHECK(found.heads == 1);   // the other: its first bytes only
    CHECK(m.max_read > 0);
    CHECK(m.max_read <= CoopLookTunic::kComparePiece);
}

TEST_CASE("look tunic: your Link's textures are found and drawn over, the game's memory and a puppet's copy left alone") {
    FakeTextures m(kBase, 0x10000);
    const auto green = Colour({{"Tile_A", TexelsOf(1)}, {"Vest", TexelsOf(2)}});
    const auto red = Colour({{"Tile_A", TexelsOf(9)}, {"Vest", TexelsOf(8)}});
    PutFile(m, kBase + 0x1000, "Tile_A", TexelsOf(1));
    PutFile(m, kBase + 0x3000, "Vest", TexelsOf(2));
    PutFile(m, kBase + 0x5000, "Tile_A_Red", Marked(TexelsOf(1), 1));   // a puppet's copy: marked
    m.at(kBase + 0x7000)[0] = 1;
    m.Make(kBase + 0x7000, kTexels);   // another texture of that size, other texels

    const auto found = CoopLookTunic::Find(m, {green, red});
    REQUIRE(found.places.size() == 2);
    CHECK(found.heads == 1);
    auto place = found.places[0];
    CHECK(place.address == kBase + 0x1000 + kOffset);
    CHECK((place.held == green));
    CHECK((place.drawn == green));
    REQUIRE(CoopLookTunic::Draw(m, place, red));
    CHECK((place.drawn == red));
    CHECK(place.overridden);
    CHECK(Drawn(m, place.address, 9));
    CHECK(Holding(m, place.address, 1));   // the game's memory: as it was
    CHECK(m.Drawn(kBase + 0x5000 + kOffset, kTexels) == Marked(TexelsOf(1), 1));   // the puppet's copy: as it was
    // Back to the game's own: the override taken away.
    REQUIRE(CoopLookTunic::Draw(m, place, green));
    CHECK_FALSE(place.overridden);
    CHECK(m.overrides() == 0);
    CHECK(Drawn(m, place.address, 1));
    // An override outside a texture the game has is refused.
    m.Finalize(place.address);
    CHECK_FALSE(CoopLookTunic::Draw(m, place, red));
    CHECK(m.overrides() == 0);
    // Another texture made over the same storage after the place was found (a late Draw): refused too.
    m.Make(place.address, kTexels);
    CHECK_FALSE(CoopLookTunic::Draw(m, place, red));
    CHECK(m.overrides() == 0);
}

TEST_CASE("look tunic (0.11.9 lane crash, a178e8bd): a Host with a part missing never throws out of the worker") {
    // The puppets' tunics' Host was copied from one already moved from: no file, no log. The worker's first Step
    // called the empty log (std::bad_function_call out of its thread: the game aborted, 0xc0000409, ~25 s in).
    FakeTextures m(kBase, 0x10000);
    PutFile(m, kBase + 0x1000, "Tile_A", TexelsOf(1));
    CoopLookTunic::Wardrobe::Host moved_from;   // (what a moved-from Host holds: no file, no log)
    moved_from.textures = &m;
    moved_from.base = "ptunics";
    CoopLookTunic::Wardrobe w(moved_from);
    w.Wear("ptunics|red=FF3030");   // (the lane's last line: "the puppets' tunics are ptunics|red=FF3030 now")
    w.Kick();
    CHECK_NOTHROW(w.Step(0));
    CHECK_NOTHROW(w.Step(1000));
    CHECK(Drawn(m, kBase + 0x1000 + kOffset, 1));   // (no file: nothing drawn, the game's own stays)
    CoopLookTunic::Wardrobe none(CoopLookTunic::Wardrobe::Host{});   // (no textures at all)
    none.Wear("red");
    CHECK_NOTHROW(none.Step(0));
}

namespace {
// The game's textures as FakeTextures has them, with the PC out of memory when asked (every new throws
// std::bad_alloc), and the largest single read noted.
class ShortOfMemory final : public CoopLookTunic::Textures {
public:
    explicit ShortOfMemory(FakeTextures& m) : m_(m) {}
    std::vector<CoopLookTunic::Live> List(std::uint64_t lo, std::uint64_t hi, std::uint64_t* generation) const override {
        if (out_of_memory) throw std::bad_alloc();
        return m_.List(lo, hi, generation);
    }
    bool Read(std::uint64_t a, void* out, std::size_t n) const override {
        largest = std::max(largest, n);
        if (out_of_memory && n > CoopLookTunic::kHead) throw std::bad_alloc();   // (the head read went through)
        return m_.Read(a, out, n);
    }
    bool Override(std::uint64_t a, std::uint64_t serial, const void* in, std::size_t n) override {
        return m_.Override(a, serial, in, n);
    }
    bool out_of_memory = false;
    mutable std::size_t largest = 0;

private:
    FakeTextures& m_;
};
}  // namespace

TEST_CASE("look tunic (lane 2026-11-23 crash): a texture is compared in small reads, none of it held on the heap") {
    // The compare made a buffer of up to 4 MiB on the heap for every texture it read, every step. With the PC's
    // memory gone (two games starting) that new threw std::bad_alloc out of the look worker and ended the game.
    const std::size_t big = 3 * CoopLookTunic::kComparePiece + 5;
    std::vector<std::uint8_t> texels(big);
    for (std::size_t i = 0; i < big; ++i) texels[i] = static_cast<std::uint8_t>(i * 13 + i / 251);
    FakeTextures m(kBase, 4 * CoopLookTunic::kComparePiece + 0x1000);
    std::memcpy(m.at(kBase + 0x1000), texels.data(), big);
    m.Make(kBase + 0x1000, big);
    std::vector<std::uint8_t> other = texels;
    other[big - 1] ^= 1;   // the same but for its last byte (a copy's mark)
    const auto green = Colour({{"Tile_A", texels}});
    const auto marked = Colour({{"Tile_A", other}});
    ShortOfMemory t(m);
    const auto found = CoopLookTunic::Find(t, {green});
    REQUIRE(found.places.size() == 1);
    CHECK(found.places[0].size == big);
    CHECK(t.largest <= CoopLookTunic::kComparePiece);
    t.largest = 0;
    const auto missed = CoopLookTunic::Find(t, {marked});
    CHECK(missed.places.empty());
    CHECK(missed.heads == 1);   // (read to its last byte, in pieces)
    CHECK(t.largest <= CoopLookTunic::kComparePiece);
}

TEST_CASE("look tunic (lane 2026-11-23 crash): a step that throws is said and tried again, never out of the worker") {
    FakeTextures m(kBase, 0x10000);
    PutFile(m, kBase + 0x1000, "Tile_A", TexelsOf(1));
    const std::map<std::string, std::vector<std::uint8_t>> pack = {
        {"green", LookFile({{"Tile_A", TexelsOf(1)}})},
        {"red", LookFile({{"Tile_A", TexelsOf(9)}})},
    };
    std::vector<std::string> log;
    ShortOfMemory t(m);
    CoopLookTunic::Wardrobe::Host host;
    host.textures = &t;
    host.file = [&](const std::string& c) -> std::optional<std::vector<std::uint8_t>> {
        const auto it = pack.find(c);
        return it == pack.end() ? std::nullopt : std::optional(it->second);
    };
    host.log = [&](const std::string& l) { log.push_back(l); };
    CoopLookTunic::Wardrobe w(host);
    const std::uint64_t at = kBase + 0x1000 + kOffset;
    const auto failed = [&] {
        return std::count_if(log.begin(), log.end(), [](const std::string& l) {
            return l.rfind("coop: look: the tunic wardrobe's step failed (", 0) == 0;
        });
    };

    w.Wear("red");
    t.out_of_memory = true;
    CHECK_NOTHROW(w.Step(0));
    CHECK(failed() == 1);
    CHECK(Drawn(m, at, 1));   // (the game's colour until a step works)
    // Said at most kFailedSaid times however long it lasts.
    for (int i = 1; i < 3 * CoopLookTunic::kFailedSaid; ++i) {
        CHECK_NOTHROW(w.Step(static_cast<std::uint64_t>(i)));
    }
    CHECK(failed() == CoopLookTunic::kFailedSaid);
    // Memory back: the next step finds the texture and draws it.
    t.out_of_memory = false;
    CHECK_NOTHROW(w.Step(5000));
    CHECK(Drawn(m, at, 9));
    // Out of memory halfway through a later step (a texture made again, read whole): it looks again after.
    m.Make(at, kTexels);
    t.out_of_memory = true;
    CHECK_NOTHROW(w.Step(6000));
    t.out_of_memory = false;
    CHECK_NOTHROW(w.Step(6001));
    CHECK(Drawn(m, at, 9));
}

TEST_CASE("look tunic: the wardrobe keeps your Link in the colour worn") {
    FakeTextures m(kBase, 0x10000);
    PutFile(m, kBase + 0x1000, "Tile_A", TexelsOf(1));
    const std::map<std::string, std::vector<std::uint8_t>> pack = {
        {"green", LookFile({{"Tile_A", TexelsOf(1)}})},
        {"red", LookFile({{"Tile_A", TexelsOf(9)}})},
    };
    std::vector<std::string> log;
    CoopLookTunic::Wardrobe::Host host;
    host.textures = &m;
    host.file = [&](const std::string& c) -> std::optional<std::vector<std::uint8_t>> {
        const auto it = pack.find(c);
        if (it == pack.end()) {
            return std::nullopt;
        }
        return it->second;
    };
    host.log = [&](const std::string& l) { log.push_back(l); };
    CoopLookTunic::Wardrobe w(host);
    const std::uint64_t at = kBase + 0x1000 + kOffset;

    w.Wear("green");
    CHECK_FALSE(w.Busy());   // the game's own: nothing to do
    w.Wear("red");
    CHECK(w.Busy());
    w.Step(0);
    CHECK(Drawn(m, at, 9));
    CHECK(Holding(m, at, 1));
    // Nothing changed: nothing set again.
    const int set = m.overridden;
    w.Step(1000);
    CHECK(m.overridden == set);
    // The game makes the texture again (a scene change; its override went with the old one): red again.
    m.Make(at, kTexels);
    CHECK(Drawn(m, at, 1));
    w.Step(2000);
    CHECK(Drawn(m, at, 9));
    // A colour the pack does not have: the one worn stays, said once.
    w.Wear("teal");
    w.Step(3000);
    w.Step(4000);
    CHECK(Drawn(m, at, 9));
    CHECK(std::count_if(log.begin(), log.end(), [](const std::string& l) { return l.find("teal") != std::string::npos; }) == 1);
    // Back to green: the override taken away, then nothing more to do.
    w.Wear("green");
    w.Step(5000);
    CHECK(Drawn(m, at, 1));
    CHECK(m.overrides() == 0);
    CHECK_FALSE(w.Busy());
    // The module stops while red is worn: its override goes.
    w.Wear("red");
    w.Step(6000);
    CHECK(m.overrides() == 1);
    w.Clear();
    CHECK(m.overrides() == 0);
    CHECK(Drawn(m, at, 1));
    // A later start wears red again.
    w.Step(7000);
    CHECK(Drawn(m, at, 9));
}

TEST_CASE("look tunic (fix-donor-tunic-flash-0142): a texture the game makes again wears the colour from its first frame") {
    // 0.14.0 guest log: the game made the host's donor's tunic textures again 1025 times; each time the pack's colour
    // (blue) showed until the wardrobe's next step. With Longshot's paintings it never does.
    FakeTextures m(kBase, 0x10000);
    m.paints_on = true;
    PutFile(m, kBase + 0x1000, "Tile_A", TexelsOf(1));
    const std::map<std::string, std::vector<std::uint8_t>> pack = {
        {"green", LookFile({{"Tile_A", TexelsOf(1)}})},
        {"red", LookFile({{"Tile_A", TexelsOf(9)}})},
        {"blue", LookFile({{"Tile_A", TexelsOf(5)}})},
    };
    CoopLookTunic::Wardrobe::Host host;
    host.textures = &m;
    host.file = [&](const std::string& c) -> std::optional<std::vector<std::uint8_t>> {
        const auto it = pack.find(c);
        return it == pack.end() ? std::nullopt : std::optional(it->second);
    };
    host.log = [](const std::string&) {};
    CoopLookTunic::Wardrobe w(host);
    const std::uint64_t at = kBase + 0x1000 + kOffset;
    w.Wear("red");
    w.Step(0);
    CHECK(Drawn(m, at, 9));
    CHECK(m.paints() == 1);
    // Made again: red at once, no step in between; the game's memory still the pack's.
    m.Make(at, kTexels);
    CHECK(Drawn(m, at, 9));
    CHECK(Holding(m, at, 1));
    // A copy made anew elsewhere (a fresh donor): red from its first frame too.
    const std::uint64_t fresh = kBase + 0x5000 + kOffset;
    std::memcpy(m.at(fresh), TexelsOf(1).data(), kTexels);
    m.Make(fresh, kTexels);
    CHECK(Drawn(m, fresh, 9));
    // Memory that holds something else is never painted.
    const std::uint64_t other = kBase + 0x7000 + kOffset;
    m.Make(other, kTexels);
    CHECK_FALSE(Drawn(m, other, 9));
    // Another colour: the painting follows it, what it lies on included.
    w.Wear("blue");
    w.Step(1000);
    CHECK(Drawn(m, at, 5));
    m.Make(at, kTexels);
    CHECK(Drawn(m, at, 5));
    CHECK(m.paints() == 1);
    // Back to the game's own: no painting left, a texture made again is the game's.
    w.Wear("green");
    w.Step(2000);
    CHECK(m.paints() == 0);
    m.Make(at, kTexels);
    CHECK(Drawn(m, at, 1));
    // The module stops while red is worn: the painting goes with its overrides.
    w.Wear("red");
    w.Step(3000);
    CHECK(m.paints() == 1);
    w.Clear();
    CHECK(m.paints() == 0);
    m.Make(at, kTexels);
    CHECK(Drawn(m, at, 1));
    CHECK(Drawn(m, fresh, 1));
    // A later start paints again.
    w.Step(4000);
    CHECK(m.paints() == 1);
    m.Make(fresh, kTexels);
    CHECK(Drawn(m, fresh, 9));
}

TEST_CASE("look tunic: a texture the game makes again is drawn at the next step, the others not read again") {
    // 0.11.0 players: the game made Link's textures again (scene changes, cutscenes, its streaming)
    // and each time the game's colours showed until the next round, a second later: flicker.
    FakeTextures m(kBase, 0x10000);
    PutFile(m, kBase + 0x1000, "Tile_A", TexelsOf(1));
    const std::uint64_t other = kBase + 0x3000 + kOffset;   // a texture of the size that is not Link's
    m.Make(other, kTexels);
    const std::map<std::string, std::vector<std::uint8_t>> pack = {
        {"green", LookFile({{"Tile_A", TexelsOf(1)}})},
        {"red", LookFile({{"Tile_A", TexelsOf(9)}})},
    };
    CoopLookTunic::Wardrobe::Host host;
    host.textures = &m;
    host.file = [&](const std::string& c) -> std::optional<std::vector<std::uint8_t>> {
        const auto it = pack.find(c);
        return it == pack.end() ? std::nullopt : std::optional(it->second);
    };
    host.log = [](const std::string&) {};
    CoopLookTunic::Wardrobe w(host);
    const std::uint64_t at = kBase + 0x1000 + kOffset;
    w.Wear("red");
    w.Step(0);
    CHECK(Drawn(m, at, 9));
    CHECK(m.reads[other] > 0);
    // (the other texture, no colour in it, is read again while it is young: kLateTexelsMs)
    m.Make(at, kTexels);
    w.Step(1100);
    CHECK(Drawn(m, at, 9));
    const int other_reads = m.reads[other];
    // Made again 20 ms later: red at the next step; the other texture (no colour) is not read again.
    m.Make(at, kTexels);
    CHECK(Drawn(m, at, 1));
    w.Step(1120);
    CHECK(Drawn(m, at, 9));
    CHECK(m.reads[other] == other_reads);
    // A new texture of Link's made since: found by the quick step too.
    const std::uint64_t second = kBase + 0x5000 + kOffset;
    std::memcpy(m.at(second), TexelsOf(1).data(), kTexels);
    m.Make(second, kTexels);
    w.Step(1140);
    CHECK(Drawn(m, second, 9));
    CHECK(m.reads[other] == other_reads);
    // Its texels came after it was made (a quick step missed it): read again at the next step, nothing
    // made since (player report #78: before, only the full search a second on found it).
    const std::uint64_t late = kBase + 0x7000 + kOffset;
    m.Make(late, kTexels);
    w.Step(1160);
    CHECK_FALSE(Drawn(m, late, 9));
    std::memcpy(m.at(late), TexelsOf(1).data(), kTexels);
    w.Step(1180);
    CHECK(Drawn(m, late, 9));
    CHECK(m.reads[other] == other_reads);
    // The same with something made in between (the generation moves).
    const std::uint64_t later = kBase + 0x9000 + kOffset;
    m.Make(later, kTexels);
    w.Step(1200);
    std::memcpy(m.at(later), TexelsOf(1).data(), kTexels);
    m.Make(other, kTexels);
    w.Step(1220);
    CHECK(Drawn(m, later, 9));
    CHECK(m.reads[other] > other_reads);
}

TEST_CASE("look tunic: texels that come in late are drawn within a step or two, each texture drawn once") {
    // Player report #78 (0.11.1): your own customised sword showed the game's colours for up to a second
    // after each cutscene or scene, then snapped back. The game makes the texture first, its texels after.
    FakeTextures m(kBase, 0x10000);
    PutFile(m, kBase + 0x1000, "Tile_A", TexelsOf(1));
    const std::map<std::string, std::vector<std::uint8_t>> pack = {
        {"green", LookFile({{"Tile_A", TexelsOf(1)}})},
        {"red", LookFile({{"Tile_A", TexelsOf(9)}})},
    };
    std::vector<std::string> said;
    CoopLookTunic::Wardrobe::Host host;
    host.textures = &m;
    host.file = [&](const std::string& c) -> std::optional<std::vector<std::uint8_t>> {
        const auto it = pack.find(c);
        return it == pack.end() ? std::nullopt : std::optional(it->second);
    };
    host.log = [&](const std::string& s) { said.push_back(s); };
    CoopLookTunic::Wardrobe w(host);
    const auto repaints = [&] {
        return std::count_if(said.begin(), said.end(), [](const std::string& s) { return s.find(" now (") != std::string::npos; });
    };
    w.Wear("red");
    w.Step(0);
    REQUIRE(Drawn(m, kBase + 0x1000 + kOffset, 9));
    REQUIRE(repaints() == 1);
    // Made again with nothing in it; its first bytes come in, then the rest, steps apart.
    const std::uint64_t at = kBase + 0x4000 + kOffset;
    m.Make(at, kTexels);
    w.Step(20);
    std::memcpy(m.at(at), TexelsOf(1).data(), kTexels / 2);
    w.Step(40);
    CHECK_FALSE(Drawn(m, at, 9));
    std::memcpy(m.at(at), TexelsOf(1).data(), kTexels);
    w.Step(60);
    CHECK(Drawn(m, at, 9));
    CHECK(repaints() == 2);
    // Drawn once: later steps (made or not made anything) draw nothing again.
    const int overridden = m.overridden;
    for (std::uint64_t t = 80; t <= 2000; t += 20) {
        if (t % 400 == 0) {
            m.Make(kBase + 0xa000 + kOffset, kTexels);   // (something else made now and then)
        }
        w.Step(t);
    }
    CHECK(m.overridden == overridden);
    CHECK(repaints() == 2);
    CHECK(Drawn(m, at, 9));
}

TEST_CASE("look tunic: a scene's many new textures are read again at most kLateChecks a step, for kLateTexelsMs") {
    FakeTextures m(kBase, 0x40000);
    PutFile(m, kBase + 0x1000, "Tile_A", TexelsOf(1));
    const std::map<std::string, std::vector<std::uint8_t>> pack = {
        {"green", LookFile({{"Tile_A", TexelsOf(1)}})},
        {"red", LookFile({{"Tile_A", TexelsOf(9)}})},
    };
    CoopLookTunic::Wardrobe::Host host;
    host.textures = &m;
    host.file = [&](const std::string& c) -> std::optional<std::vector<std::uint8_t>> {
        const auto it = pack.find(c);
        return it == pack.end() ? std::nullopt : std::optional(it->second);
    };
    host.log = [](const std::string&) {};
    CoopLookTunic::Wardrobe w(host);
    w.Wear("red");
    w.Step(0);
    // 200 textures of the size with no colour in them (the scene's), and one of Link's late.
    std::vector<std::uint64_t> made;
    for (std::uint64_t i = 0; i < 200; ++i) {
        made.push_back(kBase + 0x2000 + i * 0x120);
        m.Make(made.back(), kTexels);
    }
    const std::uint64_t late = made[150];
    w.Step(20);   // (the generation moved: every new one read once)
    const auto reads = [&] {
        int n = 0;
        for (const std::uint64_t a : made) {
            n += m.reads[a];
        }
        return n;
    };
    CHECK(reads() == 200);
    // The textures one step reads (a texture whose first bytes are a colour's is read twice: head, then whole).
    const auto step = [&](std::uint64_t at_ms) {
        const std::map<std::uint64_t, int> was = m.reads;
        w.Step(at_ms);
        std::size_t n = 0;
        for (const std::uint64_t a : made) {
            n += m.reads[a] != (was.count(a) ? was.at(a) : 0) ? 1 : 0;
        }
        return n;
    };
    std::memcpy(m.at(late), TexelsOf(1).data(), kTexels);
    std::size_t n = step(40);
    CHECK(n <= CoopLookTunic::kLateChecks);
    CHECK(n > 0);
    // Every one is read again in turn: Link's is drawn within a few steps.
    std::uint64_t t = 40;
    while (!Drawn(m, late, 9) && t < 200) {
        t += 20;
        CHECK(step(t) <= CoopLookTunic::kLateChecks);
    }
    CHECK(Drawn(m, late, 9));
    CHECK(t <= 20 + 20 * (200 / CoopLookTunic::kLateChecks + 1));
    // Once they are older than kLateTexelsMs, a step with nothing made reads none of them.
    w.Step(20 + CoopLookTunic::kLateTexelsMs + 20);
    CHECK(step(20 + CoopLookTunic::kLateTexelsMs + 40) == 0);
}

TEST_CASE("look tunic: while the game makes textures every step, the young ones are still read at most kLateChecks a step") {
    // review-sword-blink: a scene load makes textures over many steps; each such step reads the new
    // ones and at most kLateChecks of the young misses, not all of them again.
    FakeTextures m(kBase, 0x40000);
    PutFile(m, kBase + 0x1000, "Tile_A", TexelsOf(1));
    const std::map<std::string, std::vector<std::uint8_t>> pack = {
        {"green", LookFile({{"Tile_A", TexelsOf(1)}})},
        {"red", LookFile({{"Tile_A", TexelsOf(9)}})},
    };
    CoopLookTunic::Wardrobe::Host host;
    host.textures = &m;
    host.file = [&](const std::string& c) -> std::optional<std::vector<std::uint8_t>> {
        const auto it = pack.find(c);
        return it == pack.end() ? std::nullopt : std::optional(it->second);
    };
    host.log = [](const std::string&) {};
    CoopLookTunic::Wardrobe w(host);
    w.Wear("red");
    w.Step(0);
    std::vector<std::uint64_t> made;
    for (std::uint64_t i = 0; i < 200; ++i) {
        made.push_back(kBase + 0x2000 + i * 0x120);
        m.Make(made.back(), kTexels);
    }
    const std::uint64_t late = made[150];
    w.Step(20);
    std::memcpy(m.at(late), TexelsOf(1).data(), kTexels);
    // One new texture made before each step (none of Link's): the 200 are read <= kLateChecks a step.
    std::uint64_t t = 20;
    std::uint64_t fresh = kBase + 0x20000;
    while (!Drawn(m, late, 9) && t < 200) {
        t += 20;
        m.Make(fresh, kTexels);
        fresh += 0x120;
        const std::map<std::uint64_t, int> was = m.reads;
        w.Step(t);
        std::size_t n = 0;
        for (const std::uint64_t a : made) {
            n += m.reads[a] != (was.count(a) ? was.at(a) : 0) ? 1 : 0;
        }
        CHECK(n <= CoopLookTunic::kLateChecks);
        CHECK(m.reads[fresh - 0x120] > 0);   // (the new one is read at once)
    }
    CHECK(Drawn(m, late, 9));
    CHECK(t <= 20 + 20 * (200 / CoopLookTunic::kLateChecks + 1));
}

TEST_CASE("look tunic: an override goes when the game's memory there holds something else, its texture not finalized") {
    // 0.11.0 players (tracker #32): effects' textures gone. The game gave the memory of Link's
    // texture to another texture without finalizing it; the override stayed, drawn over the new one.
    FakeTextures m(kBase, 0x10000);
    PutFile(m, kBase + 0x1000, "Tile_A", TexelsOf(1));
    const std::map<std::string, std::vector<std::uint8_t>> pack = {
        {"green", LookFile({{"Tile_A", TexelsOf(1)}})},
        {"red", LookFile({{"Tile_A", TexelsOf(9)}})},
    };
    std::vector<std::string> said;
    CoopLookTunic::Wardrobe::Host host;
    host.textures = &m;
    host.file = [&](const std::string& c) -> std::optional<std::vector<std::uint8_t>> {
        const auto it = pack.find(c);
        return it == pack.end() ? std::nullopt : std::optional(it->second);
    };
    host.log = [&](const std::string& s) { said.push_back(s); };
    CoopLookTunic::Wardrobe w(host);
    const std::uint64_t at = kBase + 0x1000 + kOffset;
    w.Wear("red");
    w.Step(0);
    REQUIRE(Drawn(m, at, 9));
    // Another texture's texels over that memory, made a little before it (no finalize of Link's).
    const std::vector<std::uint8_t> effect = TexelsOf(50);
    std::memcpy(m.at(at), effect.data(), kTexels);
    m.Make(at - 0x40, kTexels + 0x40);
    w.Step(20);
    CHECK(m.overrides() == 0);
    CHECK(m.Drawn(at, kTexels) == effect);
    CHECK(w.places().empty());
    CHECK(std::any_of(said.begin(), said.end(), [](const std::string& s) {
        return s.find("taken away") != std::string::npos;
    }));
    // A texture of Link's kept since keeps its override (nothing taken away).
    std::memcpy(m.at(at), TexelsOf(1).data(), kTexels);
    m.Make(at, kTexels);
    w.Step(40);
    CHECK(Drawn(m, at, 9));
    const std::size_t lines = said.size();
    m.Make(kBase + 0x9000, kTexels);   // (something else made: the generation moves)
    w.Step(60);
    CHECK(Drawn(m, at, 9));
    CHECK(std::none_of(said.begin() + static_cast<std::ptrdiff_t>(lines), said.end(), [](const std::string& s) {
        return s.find("taken away") != std::string::npos;
    }));
}

// ---------------------------------------------------------------------------
// The gear (coop_look_parts.h)

namespace {

// BC1 texels of kTexels bytes: blocks of a blue end pair and of a grey one in turn.
std::vector<std::uint8_t> Shield() {
    std::vector<std::uint8_t> t;
    for (std::size_t b = 0; b < kTexels / 8; ++b) {
        const std::uint16_t c0 = b % 2 == 0 ? 0x3a54 : 0xb5b6;   // (60,72,160) blue / (180,180,180) grey
        const std::uint16_t c1 = b % 2 == 0 ? 0x1909 : 0x5aeb;
        const std::uint8_t block[8] = {static_cast<std::uint8_t>(c0), static_cast<std::uint8_t>(c0 >> 8),
                                       static_cast<std::uint8_t>(c1), static_cast<std::uint8_t>(c1 >> 8),
                                       0x1b, 0x1b, 0x1b, 0x1b};
        t.insert(t.end(), block, block + 8);
    }
    return t;
}

const char* const kHylian = "Mt_Weapon_Shield_Hylian_Alb";

}  // namespace

TEST_CASE("look parts: a look file packed is read back the same") {
    const auto texels = Colour({{"A", TexelsOf(1)}, {"B_Alb", TexelsOf(2)}});
    const auto back = CoopLookTunic::Parse(CoopLookTunic::Pack(*texels));
    REQUIRE(back);
    CHECK(back->size() == 2);
    CHECK(CoopLookTunic::SameLayout(*back, *texels));
    CHECK((*back)[1].texels == TexelsOf(2));
    CHECK(CoopLookTunic::Pack(*texels) == LookFile({{"A", TexelsOf(1)}, {"B_Alb", TexelsOf(2)}}));
}

TEST_CASE("look parts: every gear part has a texture, every texture once") {
    std::set<std::string> names;
    std::set<Part> parts;
    for (const auto& g : CoopLookParts::Gear()) {
        CHECK(names.insert(g.name).second);
        CHECK_FALSE(g.rules.empty());
        for (const auto& r : g.rules) {
            CHECK(r.part != Part::tunic);   // the tunic has the pack's colours (coop_look_tunic.h)
            CHECK(r.part != Part::cap_trim);   // the Cap trim is painted with the tunic (TunicPainted)
            CHECK(r.part != Part::cap_trim_hoods);   // (C4-4: a switch; the hoods take cap_trim's colour, HoodTrim)
            CHECK(r.part != Part::eyes);       // the eyes are the model's parameter (CoopCharColours), no texture
            if (r.part == Part::hair) {   // hair-link: Link's hair, painted whole (HairRecolour), no tones
                CHECK(std::string(g.name) == CoopLookParts::kHairTexture);
                CHECK(g.format == CoopLookPaint::Format::bc7);
                CHECK(CoopLookParts::OwnerOf(g.name) == Part::hair);
            } else if (CoopLook::IsNaviPart(r.part)) {   // row 316: Navi's textures, painted whole (NaviPainted)
                CHECK(r.tones == 0);
                CHECK(g.rules.size() == 1);
            } else {
                CHECK(r.tones != 0);
            }
            parts.insert(r.part);
        }
    }
    CHECK(parts.size() == CoopLook::kParts - 17);   // (row 316: Navi body + wings have texture rows; row 354: the glow is her halo, none)   // (and a character's six: CoopCharColours, no texture of ours; Cap trim on hoods: a switch;
                                                    //  look-link-cs: Link's vest (tunic textures: vest-link) and equipment (a switch); leather-link: the leather has its own)
                                                    //  hair-link: the hair has its texture row, Mt_Hairs_Player_Adult_Alb;
                                                    //  both in: vest + equipment are the 2 new parts with no row of ours, -13 + 1)
}

TEST_CASE("look parts: the gear painted in a look, a painting's name says its colours") {
    Look look;
    CHECK_FALSE(CoopLookParts::AnyGear(look));
    CHECK(CoopLookParts::Name(look) == "gear");
    look[Part::tunic] = 0xFF0000u;
    CHECK(CoopLookParts::Name(look) == "gear");   // the tunic is not gear
    look[Part::hylian_face] = 0x20A040u;
    CHECK(CoopLookParts::AnyGear(look));
    const std::string name = CoopLookParts::Name(look);
    CHECK(name.find("20A040") != std::string::npos);
    look[Part::hylian_face] = 0x20A041u;
    CHECK(CoopLookParts::Name(look) != name);
    look[Part::hylian_face] = 0x20A040u;

    const auto gear = Colour({{kHylian, Shield()}, {"Something_Else_Alb", Shield()}});
    const auto painted = CoopLookParts::Painted(*gear, look);
    REQUIRE(painted.size() == 2);
    CHECK(painted[1].texels == Shield());   // not a gear texture: as it is
    const auto& p = painted[0].texels;
    CHECK(p != Shield());
    // the blue blocks are green now, the grey ones as they were
    CHECK(std::memcmp(p.data() + 8, Shield().data() + 8, 8) == 0);
    const auto ends = CoopLookPaint::Ends(CoopLookPaint::Format::bc1, std::span<const std::uint8_t>(p.data(), 8));
    CHECK(CoopLookPaint::ToneOf(ends[0]) == CoopLookPaint::kGreen);
    // nothing set for this texture's parts: as it is
    Look boots;
    boots[Part::boots] = 0x000080u;
    CHECK(CoopLookParts::Painted(*gear, boots)[0].texels == Shield());
}

namespace {
// metal.bin's bytes (tools/puppet_pack/look_metal.py pack).
struct MetalEntry {
    std::string name;
    std::uint32_t part;
    std::vector<std::uint32_t> offsets;
};
std::vector<std::uint8_t> MetalFile(const std::vector<MetalEntry>& entries) {
    std::vector<std::uint8_t> out = {'C', 'O', 'O', 'P', 'M', 'T', 'L', '1'};
    const auto put = [&](std::uint32_t v) {
        for (int k = 0; k < 4; ++k) {
            out.push_back(static_cast<std::uint8_t>(v >> (8 * k)));
        }
    };
    put(static_cast<std::uint32_t>(entries.size()));
    for (const MetalEntry& e : entries) {
        std::string n = e.name;
        n.resize(64, '\0');
        out.insert(out.end(), n.begin(), n.end());
        put(e.part);
        put(static_cast<std::uint32_t>(e.offsets.size()));
        for (const std::uint32_t o : e.offsets) {
            put(o);
        }
    }
    return out;
}
const char* const kHylianMetal = "Mt_Weapon_Shield_Hylian_Mtl";
// Eight BC4 blocks (a look file's texture holds 64 bytes or more), every one metal (ends 200 and 120).
std::vector<std::uint8_t> MetalTexels() {
    std::vector<std::uint8_t> t;
    for (int b = 0; b < 8; ++b) {
        const std::uint8_t block[8] = {200, 120, 0x49, 0x92, 0x24, 0x49, 0x92, 0x24};
        t.insert(t.end(), block, block + 8);
    }
    return t;
}
}  // namespace

TEST_CASE("look parts: metal.bin is read whole or not at all") {
    const auto file = MetalFile({{kHylianMetal, 3, {0, 16}}, {kHylianMetal, 4, {8}}});
    const auto metal = CoopLookParts::ParseMetal(file);
    REQUIRE(metal);
    REQUIRE(metal->size() == 2);
    CHECK((*metal)[0].texture == kHylianMetal);
    CHECK((*metal)[0].part == Part::hylian_frame);
    CHECK((*metal)[0].offsets == std::vector<std::uint32_t>{0, 16});
    CHECK((*metal)[1].part == Part::hylian_face);
    std::string why;
    auto cut = file;
    cut.pop_back();
    CHECK_FALSE(CoopLookParts::ParseMetal(cut, &why));
    CHECK(why == "the metal file is cut short");
    auto magic = file;
    magic[7] = '2';
    CHECK_FALSE(CoopLookParts::ParseMetal(magic, &why));
    CHECK(why == "not a metal file");
    CHECK_FALSE(CoopLookParts::ParseMetal(MetalFile({{kHylianMetal, CoopLook::kParts, {0}}}), &why));
    CHECK(why == "a metal entry names no part");
    CHECK(CoopLookParts::ParseMetal(MetalFile({}))->empty());
}

TEST_CASE("look parts: a painted metal part loses its metal, the other blocks and an unpainted part keep it (#202)") {
    const CoopLookParts::Metal metal = *CoopLookParts::ParseMetal(
        MetalFile({{kHylianMetal, 3, {0, 16, 64}}, {kHylianMetal, 4, {8}}, {"Other_Mtl", 3, {24}}}));
    Look look;
    std::vector<std::uint8_t> t = MetalTexels();
    // nothing painted: the game's own metal
    CHECK(CoopLookParts::PaintMetal(metal, kHylianMetal, t, look) == 0);
    CHECK(t == MetalTexels());
    // the frame painted: its blocks 0 and 2 are 0 (offset 64 is past the texels: left alone)
    look[Part::hylian_frame] = 0xE0C030u;
    CHECK(CoopLookParts::PaintMetal(metal, kHylianMetal, t, look) == 2);
    CHECK(std::all_of(t.begin(), t.begin() + 8, [](std::uint8_t b) { return b == 0; }));
    CHECK(std::equal(t.begin() + 8, t.begin() + 16, MetalTexels().begin() + 8));   // the face's: kept
    CHECK(std::all_of(t.begin() + 16, t.begin() + 24, [](std::uint8_t b) { return b == 0; }));
    CHECK(std::equal(t.begin() + 24, t.end(), MetalTexels().begin() + 24));   // Other_Mtl's entry
    // a misaligned offset is never written
    const CoopLookParts::Metal odd = *CoopLookParts::ParseMetal(MetalFile({{kHylianMetal, 3, {4}}}));
    std::vector<std::uint8_t> u = MetalTexels();
    CHECK(CoopLookParts::PaintMetal(odd, kHylianMetal, u, look) == 0);
    CHECK(u == MetalTexels());

    // Painted uses the table it is given (UseMetal); without one, metal stays.
    const auto gear = Colour({{kHylian, Shield()}, {kHylianMetal, MetalTexels()}});
    CHECK(CoopLookParts::Painted(*gear, look)[1].texels == MetalTexels());
    CoopLookParts::UseMetal(std::make_shared<const CoopLookParts::Metal>(metal));
    const auto painted = CoopLookParts::Painted(*gear, look);
    CHECK(painted[1].texels == t);
    CHECK(painted[0].texels != Shield());   // (the frame's colour as before)
    Look plain;
    CHECK(CoopLookParts::Painted(*gear, plain)[1].texels == MetalTexels());
    // a puppet's copy: renamed, its metal painted down, then marked
    const auto copy = CoopLookParts::CopyTexels(*gear, 2, look);
    REQUIRE(copy.size() == 2);
    CHECK(copy[1].name == "C2_Weapon_Shield_Hylian_Mtl");
    auto marked = t;
    CoopLookParts::Mark(marked, 2);
    CHECK(copy[1].texels == marked);
    CoopLookParts::UseMetal(nullptr);
    CHECK(CoopLookParts::Painted(*gear, look)[1].texels == MetalTexels());
}

TEST_CASE("look parts: a painted part takes its whole region, from region.bin (row 185 reopened)") {
    // region.bin: metal.bin's layout under its own magic.
    auto file = MetalFile({{kHylian, 3, {0, 16}}, {kHylian, 4, {8}}, {"Other_Alb", 3, {0}}});
    std::memcpy(file.data(), "COOPRGN1", 8);
    std::string why;
    CHECK_FALSE(CoopLookParts::ParseMetal(file, &why));   // never taken for a metal file
    CHECK_FALSE(CoopLookParts::ParseRegion(MetalFile({}), &why));
    CHECK(why == "not a region file");
    const auto region = CoopLookParts::ParseRegion(file);
    REQUIRE(region);
    REQUIRE(region->size() == 3);

    // Per block, the index of the painted rule's part; the face is not painted: its block stays -1.
    const std::vector<Part> frame_only{Part::hylian_frame};
    CHECK(CoopLookParts::RegionRules(*region, kHylian, 4, 8, frame_only) == std::vector<std::int8_t>{0, -1, 0, -1});
    const std::vector<Part> both{Part::hylian_face, Part::hylian_frame};
    CHECK(CoopLookParts::RegionRules(*region, kHylian, 4, 8, both) == std::vector<std::int8_t>{1, 0, 1, -1});
    CHECK(CoopLookParts::RegionRules(*region, kHylian, 4, 8, {Part::hylian_emblem}).empty());
    CHECK(CoopLookParts::RegionRules(*region, "Nothing_Alb", 4, 8, both).empty());
    CHECK(CoopLookParts::RegionRules(*region, kHylian, 2, 8, frame_only) == std::vector<std::int8_t>{0, -1});   // (16: past the end)

    // Painted: the frame's most common block in the game (a pale green end, (165, 199, 148), beside a pale
    // purple-grey one) is painted at both ends inside the region, at one end without region.bin.
    std::vector<std::uint8_t> frame;
    for (std::size_t b = 0; b < kTexels / 8; ++b) {
        const std::uint8_t block[8] = {0x32, 0xa6, 0x73, 0xa4, 0xe4, 0xe4, 0xe4, 0xe4};
        frame.insert(frame.end(), block, block + 8);
    }
    const auto gear = Colour({{kHylian, frame}});
    Look look;
    look[Part::hylian_frame] = 0x2060E0u;
    const auto green_ends = [](const std::vector<std::uint8_t>& t, std::size_t block) {
        int n = 0;
        for (const auto& e : CoopLookPaint::Ends(CoopLookPaint::Format::bc1, std::span<const std::uint8_t>(t.data() + 8 * block, 8))) {
            n += CoopLookPaint::ToneOf(e) == CoopLookPaint::kGreen ? 1 : 0;
        }
        return n;
    };
    CHECK(green_ends(CoopLookParts::Painted(*gear, look)[0].texels, 0) == 1);   // no region: the old specks
    CoopLookParts::UseRegion(std::make_shared<const CoopLookParts::Region>(*region));
    const auto painted = CoopLookParts::Painted(*gear, look)[0].texels;
    CHECK(green_ends(painted, 0) == 0);   // block 0 (offset 0): in the frame's region
    CHECK(green_ends(painted, 1) == 1);   // block 1 (offset 8): the face's region, the face not painted
    CHECK(green_ends(painted, 2) == 0);   // block 2 (offset 16)
    CHECK(green_ends(painted, 3) == 1);   // block 3: in no region
    CoopLookParts::UseRegion(nullptr);
    CHECK(green_ends(CoopLookParts::Painted(*gear, look)[0].texels, 0) == 1);
}

TEST_CASE("look parts: the adult's Goron and Zora tunics are painted in all their cloth") {
    // The adult's tunic models name more cloth than the vest and hat (the dump: Armor_Adult_Goron's inner,
    // Armor_Adult_Zora's parts and feather): each is in the table under its tunic.
    const auto has = [](const char* name, Part part) {
        for (const CoopLookParts::GearTexture& g : CoopLookParts::Gear()) {
            if (std::string_view(g.name) == name) {
                return std::any_of(g.rules.begin(), g.rules.end(), [&](const auto& r) { return r.part == part; });
            }
        }
        return false;
    };
    CHECK(has("Mt_Inner_Armor_Adult_Goron_Alb", Part::goron_tunic));
    CHECK(has("Mt_Parts_Armor_Adult_Zora_Alb", Part::zora_tunic));
    CHECK(has("Mt_Feather_Armor_Adult_Zora_Alb", Part::zora_tunic));
    // The Zora feather (BC1, blue ends as Shield's face): painted in the Zora tunic's colour, not the Goron's.
    const auto gear = Colour({{"Mt_Feather_Armor_Adult_Zora_Alb", Shield()}});
    Look goron;
    goron[Part::goron_tunic] = 0x20A040u;
    CHECK(CoopLookParts::Painted(*gear, goron)[0].texels == Shield());
    Look zora;
    zora[Part::zora_tunic] = 0x20A040u;
    const auto p = CoopLookParts::Painted(*gear, zora)[0].texels;
    const auto ends = CoopLookPaint::Ends(CoopLookPaint::Format::bc1, std::span<const std::uint8_t>(p.data(), 8));
    CHECK(CoopLookPaint::ToneOf(ends[0]) == CoopLookPaint::kGreen);
}

TEST_CASE("look parts: the gear wardrobe paints your shield, and one the game makes later") {
    FakeTextures m(kBase, 0x10000);
    PutFile(m, kBase + 0x1000, kHylian, Shield());
    Look look;
    look[Part::hylian_frame] = 0xE0C030u;
    const auto base = LookFile({{kHylian, Shield()}});
    CoopLookTunic::Wardrobe::Host host;
    host.textures = &m;
    host.file = [&](const std::string& c) -> std::optional<std::vector<std::uint8_t>> {
        if (c == CoopLookParts::kBase) {
            return base;
        }
        return CoopLookTunic::Pack(CoopLookParts::Painted(*CoopLookTunic::Parse(base), look));
    };
    std::vector<std::string> log;
    host.log = [&](const std::string& l) { log.push_back(l); };
    host.base = CoopLookParts::kBase;
    host.what = "gear";
    CoopLookTunic::Wardrobe w(host);
    w.Wear(CoopLookParts::Name(look));
    w.Step(0);
    const auto want = CoopLookParts::Painted(*CoopLookTunic::Parse(base), look)[0].texels;
    CHECK(m.Drawn(kBase + 0x1000 + kOffset, want.size()) == want);
    CHECK(std::memcmp(m.at(kBase + 0x1000 + kOffset), Shield().data(), kTexels) == 0);   // the game's memory: its own
    CHECK(std::any_of(log.begin(), log.end(), [](const std::string& l) { return l.find("your Link's gear is") != std::string::npos; }));
    // A second shield's texture is made (the game's own texels): painted at the next round.
    PutFile(m, kBase + 0x4000, kHylian, Shield());
    w.Step(1000);
    CHECK(m.Drawn(kBase + 0x4000 + kOffset, want.size()) == want);
    // Back to the game's own colours.
    w.Wear(CoopLookParts::kBase);
    w.Step(2000);
    CHECK(m.Drawn(kBase + 0x1000 + kOffset, kTexels) == Shield());
    CHECK(m.overrides() == 0);
    CHECK_FALSE(w.Busy());
}

TEST_CASE("look: an unpause with the look unchanged is told too") {
    int applied = 0, unpaused = 0;
    CoopLook::Init(Look{}, [&](const Look&) { ++applied; }, [&] { ++unpaused; });
    CoopLook::ApplyOnUnpause();
    CoopLook::Frame();
    CHECK(applied == 0);
    CHECK(unpaused == 1);
    Look l;
    l[Part::boots] = 1u;
    CoopLook::SetPending(l);
    CoopLook::ApplyOnUnpause();
    CoopLook::Frame();
    CHECK(applied == 1);
    CHECK(unpaused == 1);
    CoopLook::Frame();   // no unpause: nothing
    CHECK(unpaused == 1);
    CoopLook::Init(Look{}, nullptr);
}

TEST_CASE("look tunic: the colour chosen before is worn at start, once the game loads your Link's tunic") {
    // A player's report (0.10.1, before look-live): "Chosen color doesn't apply for self, but does for others".
    // StartModule wears the settings' colour (coop.ini / coop-options.ini through LICHII_COOP_COLOR) before the
    // game has loaded Link: the texture comes later (the title, then the save's scene), and is drawn blue then.
    FakeTextures m(kBase, 0x10000);
    const std::map<std::string, std::vector<std::uint8_t>> pack = {
        {"green", LookFile({{"Tile_A", TexelsOf(1)}})},
        {"blue", LookFile({{"Tile_A", TexelsOf(7)}})},
    };
    std::vector<std::string> log;
    CoopLookTunic::Wardrobe::Host host;
    host.textures = &m;
    host.file = [&](const std::string& c) -> std::optional<std::vector<std::uint8_t>> {
        const auto it = pack.find(c);
        if (it == pack.end()) {
            return std::nullopt;
        }
        return it->second;
    };
    host.log = [&](const std::string& l) { log.push_back(l); };
    CoopLookTunic::Wardrobe w(host);
    w.Wear(CoopLook::TunicName(0x2050E0));   // a hex colour near blue: the pack's nearest tunic
    CHECK(w.Busy());
    w.Step(0);   // nothing of Link loaded yet
    const std::uint64_t at = kBase + 0x2000 + kOffset;
    PutFile(m, kBase + 0x2000, "Tile_A", TexelsOf(1));   // the game loads the tunic (green, as the game has it)
    w.Step(1000);   // the next round
    CHECK(Drawn(m, at, 7));     // blue, with no pause-menu change and no restart
    CHECK(Holding(m, at, 1));   // (through the texture override: the game's memory keeps its own)
    CHECK(std::any_of(log.begin(), log.end(), [](const std::string& l) { return l.find("is blue now") != std::string::npos; }));
}

TEST_CASE("look parts: a puppet copy's textures are named per copy and painted in its look") {
    CHECK(CoopLookParts::SlotName(kHylian, 2) == "C2_Weapon_Shield_Hylian_Alb");
    CHECK(CoopLookParts::SlotName("Mt_Weapon_Sword_Biggoron_Alb.00", 1) == "C1_Weapon_Sword_Biggoron_Alb.00");
    CHECK(CoopLookParts::SlotName("Angin_Tile_A_Alb", 1).empty());
    CHECK(CoopLookParts::SlotName(kHylian, 0).empty());
    // G5 (0.13.0): the pool's 15 copies and the neutral 16th, one character each (look_items.COPY_CHARS).
    CHECK(CoopLookParts::SlotName(kHylian, 9) == "C9_Weapon_Shield_Hylian_Alb");
    CHECK(CoopLookParts::SlotName(kHylian, 10) == "Ca_Weapon_Shield_Hylian_Alb");
    CHECK(CoopLookParts::SlotName(kHylian, 15) == "Cf_Weapon_Shield_Hylian_Alb");
    CHECK(CoopLookParts::SlotName(kHylian, 16) == "Cg_Weapon_Shield_Hylian_Alb");
    CHECK(CoopLookParts::SlotName("Npc_Navi_Body_Alb", 12) == "Ccn_Navi_Body_Alb");
    CHECK(CoopLookParts::SlotName(kHylian, 17).empty());
    for (const auto& g : CoopLookParts::Gear()) {
        for (std::size_t k = 1; k <= 16; ++k) {
            CHECK(CoopLookParts::SlotName(g.name, k).size() == std::strlen(g.name));   // as long (look_items.py)
        }
    }
    Look red;
    red[Part::hylian_face] = 0xFF0000u;
    const auto gear = Colour({{kHylian, Shield()}, {"Something_Else_Alb", Shield()}});
    const auto plain = CoopLookParts::CopyTexels(*gear, 3, std::nullopt);
    REQUIRE(plain.size() == 1);   // not a gear texture: no copy of it
    CHECK(plain[0].name == "C3_Weapon_Shield_Hylian_Alb");
    CHECK(plain[0].texels == Marked(Shield(), 3));   // marked as the pack's copy file (look_live.py mark)
    CHECK(plain[0].offset == kOffset);
    const auto painted = CoopLookParts::CopyTexels(*gear, 3, red);
    REQUIRE(painted.size() == 1);
    CHECK(painted[0].texels == Marked(CoopLookParts::Painted(*gear, red)[0].texels, 3));
    CHECK(CoopLookTunic::SameLayout(plain, painted));

    CoopLookParts::CopyLooks looks(4);
    CHECK(CoopLookParts::CopiesName(looks) == CoopLookParts::kCopiesBase);
    looks[2] = Look{};   // a look with no gear part: as the game's own
    CHECK(CoopLookParts::CopiesName(looks) == CoopLookParts::kCopiesBase);
    looks[2] = red;
    const std::string name = CoopLookParts::CopiesName(looks);
    CHECK(name != CoopLookParts::kCopiesBase);
    looks[1] = red;
    CHECK(CoopLookParts::CopiesName(looks) != name);   // which copy is painted counts
}

TEST_CASE("look parts: the puppets' wardrobe draws a copy the game makes, and leaves your own shield alone") {
    FakeTextures m(kBase, 0x10000);
    PutFile(m, kBase + 0x1000, kHylian, Shield());   // your own
    const auto gear = *CoopLookTunic::Parse(LookFile({{kHylian, Shield()}}));
    Look red;
    red[Part::hylian_face] = 0xFF0000u;
    CoopLookParts::CopyLooks looks(2);
    looks[1] = red;
    const auto all = [&](const CoopLookParts::CopyLooks& l) {
        CoopLookTunic::Texels out;
        for (std::size_t k = 1; k <= l.size(); ++k) {
            const auto t = CoopLookParts::CopyTexels(gear, k, l[k - 1]);
            out.insert(out.end(), t.begin(), t.end());
        }
        return CoopLookTunic::Pack(out);
    };
    CoopLookTunic::Wardrobe::Host host;
    host.textures = &m;
    host.file = [&](const std::string& c) -> std::optional<std::vector<std::uint8_t>> {
        return all(c == CoopLookParts::kCopiesBase ? CoopLookParts::CopyLooks(2) : looks);
    };
    host.log = [](const std::string&) {};
    host.base = CoopLookParts::kCopiesBase;
    host.what = "puppets' gear";
    CoopLookTunic::Wardrobe w(host);
    w.Wear(CoopLookParts::CopiesName(looks));
    w.Step(0);   // no puppet wears a copy yet: nothing drawn
    CHECK(m.overrides() == 0);
    // The game makes copy 2's shield for a puppet (its file, the game's own texels, under the copy's name)...
    PutFile(m, kBase + 0x3000, "C2_Weapon_Shield_Hylian_Alb", Marked(Shield(), 2));
    PutFile(m, kBase + 0x5000, "C1_Weapon_Shield_Hylian_Alb", Marked(Shield(), 1));
    w.Step(1000);
    // ...and it is drawn in that player's look, the game's memory as it was.
    const auto want = Marked(CoopLookParts::Painted(gear, red)[0].texels, 2);
    CHECK(m.Drawn(kBase + 0x3000 + kOffset, want.size()) == want);
    CHECK(std::memcmp(m.at(kBase + 0x3000 + kOffset), Marked(Shield(), 2).data(), kTexels) == 0);
    CHECK(m.Drawn(kBase + 0x5000 + kOffset, kTexels) == Marked(Shield(), 1));   // copy 1: the game's own colours
    CHECK(m.Drawn(kBase + 0x1000 + kOffset, kTexels) == Shield());   // your own: not the puppets'
    w.Clear();
    CHECK(m.overrides() == 0);
}

TEST_CASE("look parts: a copy's texture name never names another folder") {
    CHECK(CoopLookParts::SlotName("Mt_../../x", 1).empty());
    CHECK(CoopLookParts::SlotName("Mt_a/b", 1).empty());
    CHECK(CoopLookParts::SlotName("Mt_a\\b", 1).empty());
    CHECK(CoopLookParts::SlotName("Mt_C:x", 1).empty());
    CHECK(CoopLookParts::SlotName("Mt_Weapon_Sword_Biggoron_Alb.01", 2) == "C2_Weapon_Sword_Biggoron_Alb.01");
    CHECK(CoopLookParts::SlotName("Npc_../x", 1).empty());
    CHECK(CoopLookParts::SlotName("Npc_a/b", 1).empty());
    CHECK(CoopLookParts::SlotName("Other_Navi_Alb", 1).empty());
}

TEST_CASE("look parts (row 358): your own Navi's self-lit body is painted dimmed in linear light, nothing else") {
    // The own model's body textures only: not the wings, not the puppets' fairy body, not a copy's name.
    CHECK(CoopLookParts::IsNaviSelfLit("Npc_Navi_Body_Alb.00"));
    CHECK(CoopLookParts::IsNaviSelfLit("Npc_Navi_Body_Alb.01"));
    CHECK(CoopLookParts::IsNaviSelfLit("Mt_Body_Npc_Navi2_Alb"));
    CHECK_FALSE(CoopLookParts::IsNaviSelfLit("Npc_Navi_Wings_Alb.00"));
    CHECK_FALSE(CoopLookParts::IsNaviSelfLit("Mt_Hair_Dm_Npc_Navi_Alb"));
    CHECK_FALSE(CoopLookParts::IsNaviSelfLit("C1_Hair_Dm_Npc_Navi_Alb"));
    // The Dark body 2A1050 at a tenth of its light: 080216 (sRGB 0x2A -> linear 0.0232 -> 0.00232 -> 0x08 ...).
    const std::uint32_t d = CoopLookParts::NaviSelfLit(CoopLook::kDarkNaviBody);
    CHECK(d == 0x080216u);
    const auto ch = [](std::uint32_t c, int shift) { return static_cast<int>(c >> shift & 0xFF); };
    CHECK(ch(d, 0) > ch(d, 16));   // still violet: blue over red over green, never 0 (never black)
    CHECK(ch(d, 16) > ch(d, 8));
    CHECK(ch(d, 0) > 0);
    CHECK(CoopLookParts::NaviSelfLit(0xFFFFFFu) == 0x595959u);   // white -> a tenth of its light, still grey
    CHECK(CoopLookParts::NaviSelfLit(0x000000u) == 0x000000u);
}

TEST_CASE("look parts: row 316, your Navi painted whole, her copies named Npc_ -> C<k>n_, her name last") {
    // The table: every Navi texture after the hair (gear.bin keeps every older texture's place), one part each.
    const auto& gear_table = CoopLookParts::Gear();
    std::size_t hair = gear_table.size();
    std::set<Part> navi;
    for (std::size_t i = 0; i < gear_table.size(); ++i) {
        if (std::string(gear_table[i].name) == CoopLookParts::kHairTexture) hair = i;
        for (const auto& r : gear_table[i].rules) {
            if (CoopLook::IsNaviPart(r.part)) {
                CHECK(i > hair);
                navi.insert(r.part);
            }
        }
    }
    // Row 354: body and wings only; the wings' emission is the wings' (painted in the glow it made the Dark preset's
    // wings pink on your own Navi). The glow is her halo (coop_navi_glow.h), on no texture.
    CHECK(navi == std::set<Part>{Part::navi_body, Part::navi_wings});
    for (const auto& t : gear_table) {
        if (std::string(t.name).rfind("Npc_Navi_Wings_Emc", 0) == 0) {
            REQUIRE(t.rules.size() == 1);
            CHECK(t.rules[0].part == Part::navi_wings);
        }
    }
    CHECK(CoopLookParts::SlotName("Npc_Navi_Wings_Alb.00", 3) == "C3n_Navi_Wings_Alb.00");
    CHECK(CoopLookParts::SlotName("Mt_Hair_Dm_Npc_Navi_Alb", 2) == "C2_Hair_Dm_Npc_Navi_Alb");

    // The name: Navi last, only when set, so a look without her keeps its name.
    Look look;
    look[Part::hylian_face] = 0x20A040u;
    const std::string before = CoopLookParts::Name(look);
    CHECK(before.find(".navi") == std::string::npos);
    look[Part::navi_body] = CoopLook::kDarkNaviBody;
    CHECK(CoopLookParts::Name(look) == before + ".navi-2A1050.-.-");
    Look only_navi;
    only_navi[Part::navi_wings] = CoopLook::kDarkNaviWings;
    CHECK(CoopLookParts::AnyGear(only_navi));
    CHECK(CoopLookParts::Name(only_navi).ends_with(".navi--.-.B8C4D8"));

    // The paint: the wings' texture whole in her colour; unset, as the game's; other textures as they are.
    const auto gear = Colour({{"Npc_Navi_Wings_Alb.00", Shield()}, {kHylian, Shield()}});
    CHECK(CoopLookParts::Painted(*gear, Look{})[0].texels == Shield());
    const auto painted = CoopLookParts::Painted(*gear, only_navi);
    REQUIRE(painted.size() == 2);
    CHECK(painted[1].texels == Shield());   // the shield: none of its parts set
    CHECK(painted[0].texels != Shield());
    CHECK(painted[0].texels.size() == Shield().size());
    for (std::size_t at = 0; at + 8 <= painted[0].texels.size(); at += 8) {
        for (const auto& e : CoopLookPaint::Ends(CoopLookPaint::Format::bc1,
                                                 std::span<const std::uint8_t>(painted[0].texels.data() + at, 8))) {
            CHECK(e[2] >= e[0]);   // every end of every block takes the pale blue-grey (blue at least red)
        }
    }
    Look body;
    body[Part::navi_body] = CoopLook::kDarkNaviBody;
    CHECK(CoopLookParts::Painted(*gear, body)[0].texels == Shield());   // the body's colour is not the wings'

    // The fairy's copy: her player's look under the copy's names, marked; the neutral copy the game's, marked.
    const auto copy = CoopLookParts::CopyTexels(*gear, 2, only_navi);
    REQUIRE(copy.size() == 2);
    CHECK(copy[0].name == "C2n_Navi_Wings_Alb.00");
    CHECK(copy[0].texels == Marked(painted[0].texels, 2));
    const auto neutral = CoopLookParts::CopyTexels(*gear, 9, std::nullopt);
    REQUIRE(neutral.size() == 2);
    CHECK(neutral[0].name == "C9n_Navi_Wings_Alb.00");
    CHECK(neutral[0].texels == Marked(Shield(), 9));
    // A name for the copies' painting says her colours too.
    CoopLookParts::CopyLooks looks(4);
    looks[0] = only_navi;
    CHECK(CoopLookParts::CopiesName(looks) != CoopLookParts::kCopiesBase);
}

TEST_CASE("look parts: the boots in Link's own model get a copy per tunic colour, painted for its wearer") {
    const std::string kChild = "Mt_Leather_Player_Child_Alb", kAdult = "Mt_Boots_Player_Adult_Alb";
    for (const std::string& b : CoopLookParts::BodyBoots()) {   // gear textures too: your own Link's are painted
        CHECK(std::any_of(CoopLookParts::Gear().begin(), CoopLookParts::Gear().end(),
                          [&](const auto& g) { return b == g.name; }));
        CHECK(CoopLookParts::BootsName(b, 'M').size() == b.size());   // as long (look_items.py boots_name)
    }
    CHECK(CoopLookParts::BootsName(kChild, 'M') == "PM_Leather_Player_Child_Alb");
    CHECK(CoopLookParts::BootsName(kHylian, 'M').empty());
    CHECK(CoopLookParts::LetterOf("pink") == 'M');
    CHECK(CoopLookParts::LetterOf("green") == 'G');
    CHECK_FALSE(CoopLookParts::LetterOf("Pink").has_value());   // CoopLook::TunicName's lower case

    // your own Link first, then the others in order; a colour already worn stays with its first wearer
    CoopLookParts::Wearer own{'M', 0xFFFF00u};
    const auto w = CoopLookParts::Assign(own, {{'M', 0x0000FFu}, {'R', 0x00FF00u}, {'R', 0xFF0000u}, {'B', {}},
                                               {std::nullopt, 0x123456u}});
    CHECK(w == CoopLookParts::Wearers{{'M', {0xFFFF00u}}, {'R', {0x00FF00u}}});
    CHECK(CoopLookParts::Assign({'B', {}}, {{'B', 0xFF0000u}}).empty());   // your own Link keeps the game's
    CHECK(CoopLookParts::BootsPaintingName({}) == CoopLookParts::kBootsBase);
    CHECK(CoopLookParts::BootsPaintingName(w) == "boots.MFFFF00.R00FF00");

    const auto gear = Colour({{kHylian, Shield()}, {kChild, Shield()}, {kAdult, TexelsOf(3)}});
    const auto plain = CoopLookParts::BootsTexels(*gear, {});
    REQUIRE(plain.size() == 20);   // ten colours, two boots each, no shield
    CHECK(plain[0].name == "PR_Leather_Player_Child_Alb");
    CHECK(plain[0].texels == Marked(Shield(), 'R'));   // marked as the pack's copy (look_items.py boots_mark)
    CHECK(plain[1].name == "PR_Boots_Player_Adult_Alb");
    const auto painted = CoopLookParts::BootsTexels(*gear, w);
    CHECK(CoopLookTunic::SameLayout(plain, painted));
    Look yellow;
    yellow[Part::boots] = 0xFFFF00u;
    const auto want = CoopLookParts::Painted(*gear, yellow);
    for (const auto& t : painted) {
        if (t.name == "PM_Leather_Player_Child_Alb") {
            CHECK(t.texels == Marked(want[1].texels, 'M'));
        } else if (t.name == "PB_Leather_Player_Child_Alb") {
            CHECK(t.texels == Marked(Shield(), 'B'));   // no wearer with boots: the game's colour
        }
    }
}

TEST_CASE("look parts: Link's hair is painted whole on your own Link and on each colour's puppet copies") {
    const std::string kHair = CoopLookParts::kHairTexture, kChild = "Mt_Leather_Player_Child_Alb";
    // the names: a hair colour adds one piece, last, and only when set (a 0.11.12 look keeps its name)
    Look look;
    look[Part::hylian_face] = 0x20A040u;
    const std::string before = CoopLookParts::Name(look);
    look[Part::hair] = 0xDD4527u;
    CHECK(CoopLookParts::Name(look) == before + ".hair-DD4527");
    Look hair_only;
    hair_only[Part::hair] = 0xDD4527u;
    CHECK(CoopLookParts::AnyGear(hair_only));
    const std::string hair_name = CoopLookParts::Name(hair_only);
    CHECK(hair_name != CoopLookParts::kBase);
    CHECK(hair_name.size() > 12);
    CHECK(hair_name.substr(hair_name.size() - 12) == ".hair-DD4527");
    // the item copies never name or paint the hair (no item draws it)
    CHECK(CoopLookParts::CopiesName(CoopLookParts::CopyLooks{hair_only}) == CoopLookParts::kCopiesBase);

    // your own Link: the gear painting paints the hair by Character Select's rule, from the game's texels
    const auto gear = Colour({{kChild, Shield()}, {kHair, TexelsOf(5)}});
    const auto painted = CoopLookParts::Painted(*gear, hair_only);
    std::vector<std::uint8_t> want(TexelsOf(5).size());
    CoopLookPaint::HairRecolour(CoopLookPaint::Format::bc7, TexelsOf(5), want, 0xDD4527u);
    CHECK(painted[0].texels == Shield());   // the boots: no colour asked
    CHECK(painted[1].texels == want);
    CHECK(CoopLookParts::Painted(*gear, Look{})[1].texels == TexelsOf(5));   // unset: the game's

    // the puppets: each colour's adult copy and the child's, both painted for the colour's wearer, own marks
    CHECK(CoopLookParts::BootsName(kHair, 'M') == "PM_Hairs_Player_Adult_Alb");
    CHECK(CoopLookParts::ChildHairName('M') == "Coop_M_Child_Hairs_Alb");
    CHECK(CoopLookParts::ChildHairName('M').size() == std::string("Player_Child_Hairs_Alb").size());
    // (Wearer = {letter, boots, leather, hair}: leather-link's leather comes before hair-link's hair)
    const std::vector<CoopLookParts::Wearer> others{{'M', {}, {}, 0xDD4527u}, {'M', {}, {}, 0x123456u},
                                                    {'R', 0x00FF00u, {}, {}}};
    const auto hair = CoopLookParts::AssignHair({}, others);
    CHECK(hair == CoopLookParts::HairWearers{{'M', 0xDD4527u}});
    CHECK(CoopLookParts::Assign({}, others) == CoopLookParts::Wearers{{'R', {0x00FF00u}}});
    CHECK(CoopLookParts::BootsPaintingName(CoopLookParts::Assign({}, others), hair) == "boots.R00FF00.M-hair-DD4527");
    CHECK(CoopLookParts::BootsPaintingName({}, {}) == CoopLookParts::kBootsBase);
    const auto plain = CoopLookParts::BootsTexels(*gear, {});
    REQUIRE(plain.size() == 30);   // ten colours: the child's boots, the adult's hair and the child's hair
    CHECK(plain[0].name == "PR_Leather_Player_Child_Alb");
    CHECK(plain[1].name == "PR_Hairs_Player_Adult_Alb");
    CHECK(plain[1].texels == Marked(TexelsOf(5), 'R'));
    CHECK(plain[2].name == "Coop_R_Child_Hairs_Alb");
    CHECK(plain[2].texels == Marked(TexelsOf(5), 'r'));   // (look_items.py child_hair_mark: the letter in lower case)
    const auto worn = CoopLookParts::BootsTexels(*gear, {}, hair);
    CHECK(CoopLookTunic::SameLayout(plain, worn));
    for (const auto& t : worn) {
        if (t.name == "PM_Hairs_Player_Adult_Alb") {
            CHECK(t.texels == Marked(want, 'M'));
        } else if (t.name == "Coop_M_Child_Hairs_Alb") {
            CHECK(t.texels == Marked(want, 'm'));
        } else if (t.name == "PB_Hairs_Player_Adult_Alb") {
            CHECK(t.texels == Marked(TexelsOf(5), 'B'));   // no wearer with a hair colour: the game's
        }
    }
}

TEST_CASE("look parts: two other players in the same tunic colour each keep their own hair (row 293)") {
    // hair-link-13 listed 'two others in the SAME tunic colour show the first one's hair' as a known limit. With the
    // pack's tunic copies (g_ptunics) each other player gets a copy of his own (AssignTunicCopies: one exact copy
    // each, up to nine, painted in his real tunic colour), and the hair follows the COPY's letter, not the tunic
    // colour: coop_look_live.cpp FollowBoots, w.letter = LetterOf(TunicName(TunicColour(given->second.suffix))).
    // The same steps here, for two red players with different hair colours.
    const auto copies = CoopColors::AssignTunicCopies({{2, 0xFF3030u}, {3, 0xFF3030u}});
    REQUIRE(copies.size() == 2);
    REQUIRE(copies.at(2).exact);
    REQUIRE(copies.at(3).exact);
    CHECK(copies.at(2).suffix != copies.at(3).suffix);
    const auto letter = [](const CoopColors::TunicCopy& c) {
        return CoopLookParts::LetterOf(CoopLook::TunicName(CoopColors::TunicColour(c.suffix)));
    };
    const auto l2 = letter(copies.at(2)), l3 = letter(copies.at(3));
    REQUIRE(l2);
    REQUIRE(l3);
    CHECK(*l2 != *l3);
    const std::vector<CoopLookParts::Wearer> others{{l2, {}, {}, 0xDD4527u}, {l3, {}, {}, 0x123456u}};
    CHECK(CoopLookParts::AssignHair({}, others) == CoopLookParts::HairWearers{{*l2, 0xDD4527u}, {*l3, 0x123456u}});
    // (beyond nine others no exact copy is left: the nearest copy is shared, its tunic and hair with it)
}

TEST_CASE("look parts: the boots wardrobe draws a colour's copy, and leaves your own boots alone") {
    const std::string kChild = "Mt_Leather_Player_Child_Alb";
    FakeTextures m(kBase, 0x10000);
    PutFile(m, kBase + 0x1000, kChild, Shield());   // your own Link's (the game's model)
    PutFile(m, kBase + 0x3000, "PM_Leather_Player_Child_Alb", Marked(Shield(), 'M'));   // a pink puppet's
    const auto gear = *CoopLookTunic::Parse(LookFile({{kChild, Shield()}}));
    const CoopLookParts::Wearers wearers{{'M', {0x2020FFu}}};
    CoopLookTunic::Wardrobe::Host host;
    host.textures = &m;
    host.file = [&](const std::string& c) -> std::optional<std::vector<std::uint8_t>> {
        return CoopLookTunic::Pack(
            CoopLookParts::BootsTexels(gear, c == CoopLookParts::kBootsBase ? CoopLookParts::Wearers{} : wearers));
    };
    host.log = [](const std::string&) {};
    host.base = CoopLookParts::kBootsBase;
    host.what = "puppets' boots";
    CoopLookTunic::Wardrobe w(host);
    w.Wear(CoopLookParts::BootsPaintingName(wearers));
    w.Step(0);
    Look blue;
    blue[Part::boots] = 0x2020FFu;
    const auto want = Marked(CoopLookParts::Painted(gear, blue)[0].texels, 'M');
    CHECK(m.Drawn(kBase + 0x3000 + kOffset, want.size()) == want);
    CHECK(m.Drawn(kBase + 0x1000 + kOffset, kTexels) == Shield());   // your own: not the puppets'
    w.Clear();
    CHECK(m.overrides() == 0);
}

namespace {
// leather-link: synthetic leather texels (nothing of the game): ASTC one-colour (void extent) blocks of browns.
std::vector<std::uint8_t> LeatherTexels() {
    std::vector<std::uint8_t> texels;
    for (int k = 0; k < 8; ++k) {
        std::uint8_t block[16] = {0xFC, 0xFD, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};   // void extent, LDR
        const int c[4] = {110 + 2 * k, 75 + k, 40, 255};                                 // (orange hue, dark: brown)
        for (int i = 0; i < 4; ++i) {
            block[8 + 2 * i] = static_cast<std::uint8_t>(c[i]);
            block[9 + 2 * i] = static_cast<std::uint8_t>(c[i]);
        }
        texels.insert(texels.end(), block, block + 16);
    }
    return texels;
}

const CoopLookTunic::Texture& TexOf(const CoopLookTunic::Texels& t, const std::string& name) {
    for (const auto& x : t) {
        if (x.name == name) return x;
    }
    FAIL("no texture " << name);
    return t.front();
}

// Every end colour of an ASTC texture reddish (red well over green and blue).
bool AllRed(const std::vector<std::uint8_t>& texels) {
    const auto ends = CoopLookPaint::Ends(CoopLookPaint::Format::astc, texels);
    return !ends.empty() && std::all_of(ends.begin(), ends.end(), [](const auto& c) {
        return c[0] > c[1] + 20 && c[0] > c[2] + 20;
    });
}
}  // namespace

TEST_CASE("look parts (leather-link): Clothing Color 3 on Link, one owner per texture, unset as 0.11.12") {
    const std::string kChild = "Mt_Leather_Player_Child_Alb", kAdult = "Mt_Boots_Player_Adult_Alb",
                      kGlove = "Mt_Glove_Player_Adult_Alb", kUpper = "Mt_Leater_Upper_Player_Adult_Alb",
                      kHover = "Mt_Boots_Armor_Adult_HoverBoot_Alb";
    for (const std::string& n : {kChild, kAdult, kGlove, kUpper}) {
        CHECK(CoopLookParts::OwnerOf(n) == Part::link_leather);
        CHECK(std::any_of(CoopLookParts::Gear().begin(), CoopLookParts::Gear().end(),
                          [&](const auto& g) { return n == g.name; }));   // a gear texture: gear.bin holds it
        CHECK(std::find(CoopLookParts::BodyBoots().begin(), CoopLookParts::BodyBoots().end(), n) !=
              CoopLookParts::BodyBoots().end());   // a copy per colour on the puppets
    }
    CHECK_FALSE(CoopLookParts::OwnerOf(kHover).has_value());   // the Hover Boots are the boots part's only
    CHECK(CoopLookParts::OwnerOf("Mt_Vest_Player_Child_Alb") == Part::link_vest);   // (vest-link's, untouched)

    const auto gear = Colour({{kChild, LeatherTexels()}, {kAdult, LeatherTexels()}, {kGlove, LeatherTexels()},
                              {kUpper, LeatherTexels()}, {kHover, LeatherTexels()}});
    Look gold;   // a 0.11.12 look: boots only
    gold[Part::boots] = 0xFFD700u;
    Look red = gold;   // + the Leather colour
    red[Part::link_leather] = 0xC00000u;
    Look red_only;
    red_only[Part::link_leather] = 0xC00000u;
    Look boots_red;
    boots_red[Part::boots] = 0xC00000u;
    const auto g = CoopLookParts::Painted(*gear, gold);
    const auto r = CoopLookParts::Painted(*gear, red);
    const auto ro = CoopLookParts::Painted(*gear, red_only);
    const auto br = CoopLookParts::Painted(*gear, boots_red);
    // unset: the boots part paints the two boots textures, the gloves and upper leather keep the game's
    CHECK(TexOf(g, kChild).texels != LeatherTexels());
    CHECK(TexOf(g, kGlove).texels == LeatherTexels());
    CHECK(TexOf(g, kUpper).texels == LeatherTexels());
    // set: the Leather colour owns every leather texture (the boots colour does not reach them)
    for (const std::string& n : {kChild, kAdult}) {
        CHECK(TexOf(r, n).texels == TexOf(br, n).texels);   // as the boots part would paint them in red
        CHECK(TexOf(ro, n).texels == TexOf(br, n).texels);
        CHECK(AllRed(TexOf(r, n).texels));
    }
    for (const std::string& n : {kGlove, kUpper}) {
        CHECK(AllRed(TexOf(r, n).texels));
        CHECK(TexOf(r, n).texels == TexOf(ro, n).texels);
    }
    // the Hover Boots stay the boots part's: gold with or without the Leather colour, the game's with Leather alone
    CHECK(TexOf(r, kHover).texels == TexOf(g, kHover).texels);
    CHECK(TexOf(ro, kHover).texels == LeatherTexels());

    // the gear painting's name: 0.11.12's with no Leather colour, the leather last when set
    CHECK(CoopLookParts::Name(gold).find("leather") == std::string::npos);
    CHECK(CoopLookParts::Name(red) == CoopLookParts::Name(gold) + ".leather-C00000");
    CHECK(CoopLookParts::AnyGear(red_only));

    // the puppets: each colour's copies painted in its wearer's boots and Leather colours
    CoopLookParts::Wearer pink{'M', 0xFFD700u, 0xC00000u}, blue{'B', std::nullopt, 0xC00000u}, red_t{'R', 0xFFD700u};
    const auto w = CoopLookParts::Assign({}, {pink, blue, red_t});
    CHECK(w.at('M') == CoopLookParts::BootsPaint{0xFFD700u, 0xC00000u});
    CHECK(w.at('B') == CoopLookParts::BootsPaint{std::nullopt, 0xC00000u});
    CHECK(CoopLookParts::BootsPaintingName(w) == "boots.BLC00000.MFFD700LC00000.RFFD700");
    CHECK(CoopLookParts::BootsPaintingName(CoopLookParts::Assign({}, {red_t})) == "boots.RFFD700");   // (0.11.12's)
    const auto copies = CoopLookParts::BootsTexels(*gear, w);
    REQUIRE(copies.size() == 40);   // ten colours, four body leather textures each (the Hover Boots are an item)
    CHECK(TexOf(copies, "PM_Glove_Player_Adult_Alb").texels == Marked(TexOf(r, kGlove).texels, 'M'));
    CHECK(TexOf(copies, "PM_Leather_Player_Child_Alb").texels == Marked(TexOf(r, kChild).texels, 'M'));
    CHECK(TexOf(copies, "PB_Leater_Upper_Player_Adult_Alb").texels == Marked(TexOf(ro, kUpper).texels, 'B'));
    CHECK(TexOf(copies, "PR_Glove_Player_Adult_Alb").texels == Marked(LeatherTexels(), 'R'));   // no Leather: game's
    CHECK(TexOf(copies, "PR_Leather_Player_Child_Alb").texels == Marked(TexOf(g, kChild).texels, 'R'));
}

TEST_CASE("look: a look chosen with the menu open is shown on your own Link at once, applied on unpause") {
    std::vector<Look> applied, previewed;
    CoopLook::Init(Look{}, [&](const Look& l) { applied.push_back(l); }, {},
                   [&](const Look& l) { previewed.push_back(l); });
    Look red;
    red[Part::hylian_frame] = 0xFF0000u;
    CoopLook::SetPending(red);
    CoopLook::Frame();   // the menu still open: shown, not applied
    REQUIRE(previewed.size() == 1);
    CHECK(previewed[0] == red);
    CHECK(applied.empty());
    CoopLook::Frame();   // nothing new: shown once
    CHECK(previewed.size() == 1);
    Look blue = red;
    blue[Part::master_blade] = 0x0000FFu;
    CoopLook::SetPending(red);
    CoopLook::SetPending(blue);   // two choices in one frame: the last is shown
    CoopLook::Frame();
    REQUIRE(previewed.size() == 2);
    CHECK(previewed[1] == blue);
    CoopLook::SetPending(red);
    CoopLook::ApplyOnUnpause();   // chosen and unpaused in one frame: applied, not shown first
    CoopLook::Frame();
    CHECK(previewed.size() == 2);
    REQUIRE(applied.size() == 1);
    CHECK(applied[0] == red);
    CHECK(CoopLook::Worn() == red);
    CoopLook::Init(Look{}, nullptr);
}

TEST_CASE("look: your own Link wears your slot colour when you chose none") {
    // None chosen ("by player number"): the slot colour the others see you in, once the number is known.
    CHECK(CoopLook::OwnTunic(std::nullopt, 0) == std::nullopt);   // before the welcome, or co-op off: the game's own
    CHECK(CoopLook::OwnTunic(std::nullopt, 1) == coop::protocol::slot_color(1));
    CHECK(CoopLook::OwnTunic(std::nullopt, 2) == coop::protocol::slot_color(2));   // a rejoin with another number
    CHECK(CoopLook::TunicName(CoopLook::OwnTunic(std::nullopt, 1)) == "blue");
    CHECK(CoopLook::TunicName(CoopLook::OwnTunic(std::nullopt, 2)) == "red");
    // A chosen colour wins over the number.
    CHECK(CoopLook::OwnTunic(0x123456u, 2) == 0x123456u);
    CHECK(CoopLook::OwnTunic(0x123456u, 0) == 0x123456u);
}

TEST_CASE("look tunic: a storage shorter than the pack's texels is not taken (a copy's mark is the image's last byte)") {
    // The pack holds each image at its own size, as the game's storage; a storage that is shorter would
    // leave the mark uncompared, so a puppet's copy could be taken for your own.
    FakeTextures m(kBase, 0x10000);
    const auto green = Colour({{"Tile_A", TexelsOf(1)}});
    PutFile(m, kBase + 0x1000, "Tile_A", Marked(TexelsOf(1), 3));   // copy 3, marked in its last byte
    m.Make(kBase + 0x1000 + kOffset, kTexels - 1);                   // seen as one byte shorter: the mark cut off
    CHECK(CoopLookTunic::Find(m, {green}).places.empty());
}

TEST_CASE("look tunic: the puppets' file of every copy's gear is read (more than 64 textures)") {
    Named many;
    for (int i = 0; i < 136; ++i) {   // 8 copies of 17 gear textures
        many.push_back({"C" + std::to_string(i) + "_Gear", TexelsOf(static_cast<std::uint8_t>(i))});
    }
    std::string why;
    const auto t = CoopLookTunic::Parse(LookFile(many), &why);
    REQUIRE(t);
    CHECK(t->size() == 136);
    const auto again = CoopLookTunic::Parse(CoopLookTunic::Pack(*t));
    REQUIRE(again);
    CHECK(again->size() == 136);
    CHECK((*again)[135].texels == TexelsOf(135));
}

// ini-reject: the module's own coop.ini (the launcher's lines, Customize's
// colour and parts, Join's last invite and host, the title's client id),
// written as the module writes it, then read back as the next start reads
// it: co-op stays on, nothing is refused.
TEST_CASE("look: coop.ini as Customize and Join write it keeps co-op on") {
    std::string coop = "server = 127.0.0.1\r\nport = 27510\r\nname = AlexA\r\n";
    Look look;
    look[Part::tunic] = CoopColors::Parse("black");
    look[Part::hylian_frame] = 0xE0C030u;
    look[Part::hylian_emblem] = CoopColors::Parse("red");
    CHECK(CoopLook::WriteSettings(look, coop, nullptr));
    coop = CoopTitleMenu::IniSet(coop, "last_invite", "ABCDE-FGHJK", true);
    coop = CoopTitleMenu::IniSet(coop, "last_host", "26.1.2.3:27510", true);
    coop = CoopTitleMenu::IniSet(coop, "client_id", "0123456789abcdef0123456789abcdef", true);
    // An unset part is commented out, as Customize leaves it.
    look[Part::hylian_emblem].reset();
    CHECK(CoopLook::WriteSettings(look, coop, nullptr));

    const auto ini = ModTestDir("coop_tests_module").replace_extension(".ini");
    {
        std::ofstream out(ini, std::ios::binary | std::ios::trunc);
        out << coop;
    }
    std::vector<std::string> errors;
    const CoopHook::Settings s = CoopHook::LoadSettings(ini, errors);
    std::filesystem::remove(ini);
    for (const auto& e : errors) {
        MESSAGE(e);
    }
    const auto env_set = [](const char* name) {
#ifdef _MSC_VER
        char* v = nullptr;
        std::size_t n = 0;
        const bool set = _dupenv_s(&v, &n, name) == 0 && v != nullptr;
        std::free(v);
        return set;
#else
        return std::getenv(name) != nullptr;
#endif
    };
    if (!env_set("LICHII_COOP_SERVER") && !env_set("LICHII_COOP_NAME") && !env_set("LICHII_COOP_COLOR") &&
        !env_set("LICHII_COOP_PORT") && !env_set("LICHII_COOP_PASSWORD")) {
        CHECK(errors.empty());
        CHECK(s.enabled());
        CHECK(s.server == "127.0.0.1");
        CHECK(s.name == "AlexA");
        CHECK(s.color == CoopColors::Parse("black"));
    }
    const Look back = CoopLook::ReadParts(coop);
    CHECK(back[Part::hylian_frame] == 0xE0C030u);
    CHECK_FALSE(back[Part::hylian_emblem]);
}

TEST_CASE("look: a Nucleus game's coop.ini is known by the handler's first line (row 194)") {
    const std::string marker = "# Written by the Nucleus Co-op handler (tools/nucleus/OoTCoop.js) at each start.";
    CHECK(CoopLook::NucleusWrote(marker + "\r\nserver = 127.0.0.1\r\ncolor = red\r\n"));
    CHECK(CoopLook::NucleusWrote("\xef\xbb\xbf" + marker + "\n"));
    CHECK(CoopLook::NucleusWrote(marker));
    CHECK_FALSE(CoopLook::NucleusWrote(""));
    CHECK_FALSE(CoopLook::NucleusWrote("# Written by"));
    CHECK_FALSE(CoopLook::NucleusWrote("name = Saria\r\ncolor = red\r\n"));   // (a kit's or a player's own)
    CHECK_FALSE(CoopLook::NucleusWrote("name = Saria\r\n" + marker + "\r\n"));   // (only the first line counts)
}

TEST_CASE("look: your own Link starts in the colour of the pack's tunic files, not the switch's") {
    const std::map<std::string, std::vector<std::uint8_t>> self{{"black", {1, 2}}, {"pink", {3, 4}}, {"white", {5}}};
    const CoopLook::FileFn file = [&](const std::string& c) -> std::optional<std::vector<std::uint8_t>> {
        const auto it = self.find(c);
        return it == self.end() ? std::nullopt : std::optional(it->second);
    };
    // No tile in the pack: the game's own green, whatever the switch says.
    CHECK(CoopLook::PackStartTunic(std::nullopt, file, "") == "green");
    CHECK(CoopLook::PackStartTunic(std::nullopt, file, "pink") == "green");
    // The owner's lane1 run: black files left in the pack, pink chosen (sent), no switch.
    CHECK(CoopLook::PackStartTunic(std::vector<std::uint8_t>{1, 2}, file, "") == "black");
    CHECK(CoopLook::PackStartTunic(std::vector<std::uint8_t>{1, 2}, file, "pink") == "black");
    CHECK(CoopLook::PackStartTunic(std::vector<std::uint8_t>{3, 4}, file, "pink") == "pink");
    // A tile that is no colour's file (an older pack): the switch, else green.
    CHECK(CoopLook::PackStartTunic(std::vector<std::uint8_t>{9}, file, "white") == "white");
    CHECK(CoopLook::PackStartTunic(std::vector<std::uint8_t>{9}, file, "") == "green");
    CHECK(CoopLook::PackStartTunic(std::vector<std::uint8_t>{9}, nullptr, "") == "green");
}

TEST_CASE("look: green's own tunic files are known too (npc-colour)") {
    // Your own Link wears its own copies in green as well: the game's tunic
    // textures are on Mido's and Saria's models (every Kokiri).
    const std::map<std::string, std::vector<std::uint8_t>> self{{"red", {1}}, {"green", {7}}};
    const CoopLook::FileFn file = [&](const std::string& c) -> std::optional<std::vector<std::uint8_t>> {
        const auto it = self.find(c);
        return it == self.end() ? std::nullopt : std::optional(it->second);
    };
    CHECK(CoopLook::PackStartTunic(std::vector<std::uint8_t>{7}, file, "red") == "green");
    CHECK(CoopLook::PackStartTunic(std::vector<std::uint8_t>{7}, file, "") == "green");
    CHECK(CoopLook::PackStartTunic(std::vector<std::uint8_t>{1}, file, "green") == "red");
}

namespace {
// A green.bin of synthetic texels (nothing of the game): every tunic texture
// in its format, eight blocks of greens each (ASTC: one-colour blocks).
CoopLookTunic::Texels GreenTunic() {
    using CoopLookPaint::Format;
    const auto rgb565 = [](int r, int g, int b) {
        return static_cast<std::uint16_t>(((r * 31 + 127) / 255) << 11 | ((g * 63 + 127) / 255) << 5 | ((b * 31 + 127) / 255));
    };
    CoopLookTunic::Texels out;
    for (const auto& t : CoopLookParts::TunicTextures()) {
        std::vector<std::uint8_t> texels;
        for (int k = 0; k < 8; ++k) {
            if (t.format == Format::astc) {
                std::uint8_t block[16] = {0xFC, 0xFD, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};   // void extent, LDR
                const int c[4] = {60 + 3 * k, 130 + 2 * k, 50, 255};
                for (int i = 0; i < 4; ++i) {
                    block[8 + 2 * i] = static_cast<std::uint8_t>(c[i]);
                    block[9 + 2 * i] = static_cast<std::uint8_t>(c[i]);
                }
                texels.insert(texels.end(), block, block + 16);
                continue;
            }
            if (t.format == Format::bc3) {
                const std::uint8_t alpha[8] = {0xFF, 0xFF};
                texels.insert(texels.end(), alpha, alpha + 8);
            }
            const std::uint16_t c0 = rgb565(70 + 4 * k, 150, 50), c1 = rgb565(30, 90, 20);
            const std::uint8_t colour[8] = {static_cast<std::uint8_t>(c0), static_cast<std::uint8_t>(c0 >> 8),
                                            static_cast<std::uint8_t>(c1), static_cast<std::uint8_t>(c1 >> 8),
                                            0x1B, 0xE4, 0x1B, 0xE4};
            texels.insert(texels.end(), colour, colour + 8);
        }
        out.push_back({t.name, kOffset, std::move(texels)});
    }
    return out;
}
}  // namespace

TEST_CASE("look parts: your own tunic is painted in the exact colour, every texture of both ages") {
    // Names: the game's own green when none, else the exact colour; read back.
    CHECK(CoopLookParts::TunicPainting(std::nullopt) == "green");
    CHECK(CoopLookParts::TunicPainting(0x30D040u) == "green");   // (the preset green: the game's own)
    CHECK(CoopLookParts::TunicPainting(0x38D040u) == "tunic-38D040");
    CHECK(CoopLookParts::TunicColour("tunic-30D040") == 0x30D040u);
    CHECK(CoopLookParts::TunicColour(CoopLookParts::TunicPainting(0x0A0B0Cu)) == 0x0A0B0Cu);
    CHECK_FALSE(CoopLookParts::TunicColour("green").has_value());
    CHECK_FALSE(CoopLookParts::TunicColour("red").has_value());
    CHECK_FALSE(CoopLookParts::TunicColour("tunic-30D04").has_value());
    CHECK_FALSE(CoopLookParts::TunicColour("tunic-30D04G").has_value());
    // Two near colours: the same preset for the puppets, two paintings of your own Link.
    CHECK(CoopLook::TunicName(0x30D040u) == CoopLook::TunicName(0x38D040u));
    CHECK(CoopLookParts::TunicPainting(0x30D040u) != CoopLookParts::TunicPainting(0x38D040u));

    const auto green = GreenTunic();
    REQUIRE(green.size() == 7);
    CHECK(green[0].name == CoopLookParts::kTunicTile);
    const auto a = CoopLookParts::TunicPainted(green, 0x30D040u);
    const auto b = CoopLookParts::TunicPainted(green, 0x38D040u);
    REQUIRE(a.size() == green.size());
    CHECK(CoopLookTunic::SameLayout(a, green));
    for (std::size_t i = 0; i < green.size(); ++i) {
        CAPTURE(green[i].name);
        CHECK(a[i].texels.size() == green[i].texels.size());   // what Draw needs: the size held
        CHECK(a[i].offset == green[i].offset);
        CHECK(a[i].texels != green[i].texels);                 // every texture painted
        CHECK(a[i].texels != b[i].texels);                     // and each colour its own
    }
    // The tile's average becomes the colour (tunic.py); a colour far off is far off.
    using CoopLookPaint::AverageLuma;
    using CoopLookPaint::Format;
    CHECK(AverageLuma(Format::bc3, a[0].texels) == doctest::Approx(CoopLookPaint::Luma({0x30, 0xD0, 0x40})).epsilon(0.05));
    const auto red = CoopLookParts::TunicPainted(green, 0xD02020u);
    const auto ends = CoopLookPaint::Ends(Format::bc3, red[0].texels);
    CHECK(CoopLookPaint::ToneOf(ends[0]) == CoopLookPaint::kRed);
    // A texture that is not the tunic's: as it is.
    auto more = green;
    more.push_back({"Something_Else_Alb", kOffset, green[2].texels});
    CHECK(CoopLookParts::TunicPainted(more, 0xD02020u).back().texels == green[2].texels);
}

TEST_CASE("look tunic: your own Link wears the exact colour picked, not the pack's nearest tunic") {
    // The colour editor's Red, Green and Blue rows on the Kokiri tunic: a step of 8 is drawn, and the game's
    // own green comes back with no colour. The wardrobe paints green.bin's texels (the module's TunicFile).
    FakeTextures m(kBase, 0x10000);
    const auto green = GreenTunic();
    std::vector<std::string> log, asked;
    CoopLookTunic::Wardrobe::Host host;
    host.textures = &m;
    host.file = [&](const std::string& name) -> std::optional<std::vector<std::uint8_t>> {
        asked.push_back(name);
        if (name == "green") {
            return CoopLookTunic::Pack(green);
        }
        if (const auto c = CoopLookParts::TunicColour(name)) {
            return CoopLookTunic::Pack(CoopLookParts::TunicPainted(green, *c));
        }
        return std::nullopt;   // (no preset file is asked for)
    };
    host.log = [&](const std::string& l) { log.push_back(l); };
    CoopLookTunic::Wardrobe w(host);
    // The game has your own Link's tile and the adult's lower tunic (green: the files the kit put in).
    const std::uint64_t tile = kBase + 0x2000, vest = kBase + 0x4000;
    PutFile(m, tile, green[0].name, green[0].texels);
    PutFile(m, vest, green[2].name, green[2].texels);
    const auto drawn = [&](std::uint64_t at, const std::vector<std::uint8_t>& t) {
        return m.Drawn(at + kOffset, t.size()) == t;
    };
    w.Wear(CoopLookParts::TunicPainting(0x3070FFu));
    w.Step(0);
    const auto a = CoopLookParts::TunicPainted(green, 0x3070FFu);
    CHECK(drawn(tile, a[0].texels));
    CHECK(drawn(vest, a[2].texels));
    w.Wear(CoopLookParts::TunicPainting(0x3870FFu));   // one step of 8 on Red
    w.Step(20);
    const auto b = CoopLookParts::TunicPainted(green, 0x3870FFu);
    CHECK(drawn(tile, b[0].texels));
    CHECK(drawn(vest, b[2].texels));
    CHECK_FALSE(drawn(tile, a[0].texels));
    CHECK(std::any_of(log.begin(), log.end(), [](const std::string& l) { return l.find("is tunic-3870FF now") != std::string::npos; }));
    w.Wear(CoopLookParts::TunicPainting(std::nullopt));   // the game's own
    w.Step(40);
    CHECK(drawn(tile, green[0].texels));
    CHECK(m.overrides() == 0);
    CHECK(std::none_of(asked.begin(), asked.end(), [](const std::string& n) { return n == "red" || n == "blue"; }));
}

// ---- the Cap trim (CoopLook::Part::cap_trim) ----

TEST_CASE("look: the Cap trim is a part of its own: its number, key, row, settings and wire form") {
    const CoopLook::PartInfo& info = CoopLook::InfoOf(Part::cap_trim);
    CHECK(info.part == Part::cap_trim);
    CHECK(std::string(info.key) == "cap_trim");
    CHECK(std::string(info.item) == "Tunic");
    CHECK(std::string(info.name) == "Cap trim");
    CHECK(CoopLook::PartOf(17) == Part::cap_trim);
    // On the menu: the Tunic heading's, after the tunics.
    const auto& parts = CoopLook::Parts();
    CHECK(parts[3].part == Part::cap_trim);
    CHECK(parts[2].part == Part::zora_tunic);
    // Saved under look_cap_trim and read back; unset again: commented out.
    Look look;
    look[Part::cap_trim] = 0xC02020u;
    std::string coop = "server = 1.2.3.4\n";
    CHECK(CoopLook::WriteSettings(look, coop, nullptr));
    CHECK(coop.find("look_cap_trim = #C02020\n") != std::string::npos);
    CHECK(CoopLook::ReadParts(coop)[Part::cap_trim] == 0xC02020u);
    std::string options = "color = red\n";
    CHECK(CoopLook::WriteSettings(look, coop, &options));   // a kit: coop-options.ini
    CHECK(CoopLook::ReadParts(options)[Part::cap_trim] == 0xC02020u);
    look[Part::cap_trim].reset();
    CHECK(CoopLook::WriteSettings(look, coop, nullptr));
    CHECK_FALSE(CoopTitleMenu::IniGet(coop, "look_cap_trim").has_value());
    CHECK_FALSE(CoopLook::ReadParts(coop)[Part::cap_trim]);
    // On the wire as part 17, read back; a build that knows 17 parts passes it over (as FromWire does past kParts).
    look[Part::cap_trim] = 0x3070FFu;
    look[Part::boots] = 0x112233u;
    const auto wire = CoopLook::Wire(look);
    REQUIRE(wire.size() == 2);
    CHECK(wire[1] == std::pair<std::uint8_t, std::uint32_t>{17, 0x3070FFu});
    CHECK(CoopLook::FromWire(wire) == look);
    coop::protocol::PlayerLook m{coop::protocol::kPlayerSelf, {{15, 0x112233u}, {17, 0x3070FFu}}};
    std::vector<std::uint8_t> bytes;
    REQUIRE(coop::protocol::encode(coop::protocol::Message{m}, bytes) == coop::protocol::Error::none);
    coop::protocol::Message back;
    REQUIRE(coop::protocol::decode(bytes, back) == coop::protocol::Error::none);
    CHECK(std::get<coop::protocol::PlayerLook>(back) == m);
    // C4-4 (owner: a 0.11.12 look shows as in 0.11.12): a Cap trim alone is no gear look, and the trim leaves the
    // gear painting's name as 0.11.12 had it (its pieces are the gear parts only).
    Look cap;
    cap[Part::cap_trim] = 0x3070FFu;
    CHECK_FALSE(CoopLookParts::AnyGear(cap));
    CHECK(CoopLookParts::Name(cap) == "gear");
    CHECK_FALSE(CoopLookParts::HoodTrim(cap));
    const auto without = [&](const Look& from) {
        Look l = from;
        l[Part::cap_trim].reset();
        return l;
    };
    CHECK(CoopLookParts::Name(look) == CoopLookParts::Name(without(look)));
    CHECK(CoopLookParts::Name(look) == "gear.-.-.-.-.-.-.-.-.-.-.-.-.-.-.112233.-");   // (0.11.12's name: 16 gear pieces)
    // Row 278 when asked (cap_trim_hoods on): the Goron and Zora tunics' hood trims are gear textures, so the trim
    // is its own painting of the gear and of the puppets' copies. On with no trim colour: nothing to paint.
    cap[Part::cap_trim_hoods] = CoopLook::kOn;
    CHECK(CoopLookParts::AnyGear(cap));
    CHECK(CoopLookParts::HoodTrim(cap) == 0x3070FFu);
    CHECK(CoopLookParts::Name(cap) == "gear.-.-.-.-.-.-.-.-.-.-.-.-.-.-.-.-.hood-3070FF");
    Look on_only;
    on_only[Part::cap_trim_hoods] = CoopLook::kOn;
    CHECK_FALSE(CoopLookParts::AnyGear(on_only));
    CHECK(CoopLookParts::Name(on_only) == "gear");
    Look both = look;
    both[Part::cap_trim_hoods] = CoopLook::kOn;
    CHECK(CoopLookParts::Name(both) != CoopLookParts::Name(without(both)));
    // The switch on the wire as part 26 (a colour of 1); a build before it (26 parts) passes it over, so an old
    // peer shows the hoods as 0.11.12 does.
    const auto wire_on = CoopLook::Wire(cap);
    REQUIRE(wire_on.size() == 2);
    CHECK(wire_on[1] == std::pair<std::uint8_t, std::uint32_t>{26, CoopLook::kOn});
    CHECK(CoopLook::FromWire(wire_on) == cap);
    coop::protocol::PlayerLook on_msg{coop::protocol::kPlayerSelf, {{17, 0x3070FFu}, {26, CoopLook::kOn}}};
    bytes.clear();
    REQUIRE(coop::protocol::encode(coop::protocol::Message{on_msg}, bytes) == coop::protocol::Error::none);
    REQUIRE(coop::protocol::decode(bytes, back) == coop::protocol::Error::none);
    CHECK(std::get<coop::protocol::PlayerLook>(back) == on_msg);
    // Saved as look_cap_trim_hoods = on; off comments it out; anything else is said.
    std::string ini;
    CHECK(CoopLook::WriteSettings(cap, ini, nullptr));
    CHECK(ini.find("look_cap_trim_hoods = on") != std::string::npos);
    CHECK(CoopLook::ReadParts(ini)[Part::cap_trim_hoods] == CoopLook::kOn);
    std::vector<std::string> errors;
    CHECK_FALSE(CoopLook::ReadParts("look_cap_trim_hoods = off\n", &errors)[Part::cap_trim_hoods]);
    CHECK(errors.empty());
    CHECK_FALSE(CoopLook::ReadParts("look_cap_trim_hoods = red\n", &errors)[Part::cap_trim_hoods]);
    CHECK(errors.size() == 1);
    cap[Part::cap_trim_hoods].reset();
    CHECK(CoopLook::WriteSettings(cap, ini, nullptr));
    CHECK_FALSE(CoopTitleMenu::IniGet(ini, "look_cap_trim_hoods").has_value());
}

TEST_CASE("look parts: a tunic painting's name says the tunic's colour and the Cap trim's") {
    using CoopLookParts::TunicPaint;
    using CoopLookParts::TunicPaintOf;
    using CoopLookParts::TunicPainting;
    // No cap colour: the names as before (the cap follows the tunic).
    CHECK(TunicPainting(std::nullopt, std::nullopt) == "green");
    CHECK(TunicPainting(0x38D040u, std::nullopt) == "tunic-38D040");
    // With one: both, the game's own green said as "green".
    CHECK(TunicPainting(0x38D040u, 0xC02020u) == "tunic-38D040-cap-C02020");
    CHECK(TunicPainting(std::nullopt, 0xC02020u) == "tunic-green-cap-C02020");
    CHECK(TunicPainting(0x30D040u, 0xC02020u) == "tunic-green-cap-C02020");   // (the preset green: the game's own)
    // Read back.
    CHECK(TunicPaintOf("tunic-38D040-cap-C02020") == TunicPaint{0x38D040u, 0xC02020u});
    CHECK(TunicPaintOf("tunic-green-cap-C02020") == TunicPaint{std::nullopt, 0xC02020u});
    CHECK(TunicPaintOf("tunic-38D040") == TunicPaint{0x38D040u, std::nullopt});
    CHECK(TunicPaintOf(TunicPainting(0x0A0B0Cu, 0x010203u)) == TunicPaint{0x0A0B0Cu, 0x010203u});
    CHECK_FALSE(TunicPaintOf("green"));
    CHECK_FALSE(TunicPaintOf("red"));
    CHECK_FALSE(TunicPaintOf("tunic-green"));
    CHECK_FALSE(TunicPaintOf("tunic-38D040-cap-"));
    CHECK_FALSE(TunicPaintOf("tunic-38D040-cap-C0202G"));
    CHECK_FALSE(TunicPaintOf("tunic-38d040-cap-C02020"));
    // The old reader takes the tunic-only names only.
    CHECK_FALSE(CoopLookParts::TunicColour("tunic-38D040-cap-C02020").has_value());
    // Each cap colour its own painting.
    CHECK(TunicPainting(0x38D040u, 0xC02020u) != TunicPainting(0x38D040u, 0xC02028u));
}

namespace {
// cap.bin's bytes (tools/puppet_pack/look_cap.py pack).
struct CapEntry {
    std::string name;
    std::uint32_t block;
    std::vector<std::uint32_t> offsets;
};
std::vector<std::uint8_t> CapFile(const std::vector<CapEntry>& entries) {
    std::vector<std::uint8_t> out = {'C', 'O', 'O', 'P', 'C', 'A', 'P', '1'};
    const auto put = [&](std::uint32_t v) {
        for (int k = 0; k < 4; ++k) {
            out.push_back(static_cast<std::uint8_t>(v >> (8 * k)));
        }
    };
    put(static_cast<std::uint32_t>(entries.size()));
    for (const CapEntry& e : entries) {
        std::string n = e.name;
        n.resize(64, '\0');
        out.insert(out.end(), n.begin(), n.end());
        put(e.block);
        put(static_cast<std::uint32_t>(e.offsets.size()));
        for (const std::uint32_t o : e.offsets) {
            put(o);
        }
    }
    return out;
}
const char* const kChildParts = "Mt_Cloth_Parts_Player_Child_Alb";   // ASTC: 16-byte blocks
const char* const kAdultAcs = "Mt_Angin_Acs_Player_Adult_Alb";      // BC1: 8-byte blocks

// The blocks (of `step` bytes) where two texels differ.
std::vector<std::size_t> Changed(const std::vector<std::uint8_t>& a, const std::vector<std::uint8_t>& b,
                                 std::size_t step) {
    std::vector<std::size_t> out;
    for (std::size_t at = 0; at + step <= std::min(a.size(), b.size()); at += step) {
        if (std::memcmp(a.data() + at, b.data() + at, step) != 0) {
            out.push_back(at);
        }
    }
    return out;
}

const CoopLookTunic::Texture& TextureOf(const CoopLookTunic::Texels& t, const std::string& name) {
    for (const auto& x : t) {
        if (x.name == name) {
            return x;
        }
    }
    return t.front();
}
}  // namespace

TEST_CASE("look parts: cap.bin is read whole or not at all") {
    const auto file = CapFile({{kChildParts, 16, {0, 48}}, {kAdultAcs, 8, {8}}});
    const auto cap = CoopLookParts::ParseCap(file);
    REQUIRE(cap);
    REQUIRE(cap->size() == 2);
    CHECK((*cap)[0].texture == kChildParts);
    CHECK((*cap)[0].block == 16);
    CHECK((*cap)[0].offsets == std::vector<std::uint32_t>{0, 48});
    CHECK((*cap)[1].offsets == std::vector<std::uint32_t>{8});
    std::string why;
    auto cut = file;
    cut.pop_back();
    CHECK_FALSE(CoopLookParts::ParseCap(cut, &why));
    CHECK(why == "the cap file is cut short");
    auto magic = file;
    magic[4] = 'M';
    CHECK_FALSE(CoopLookParts::ParseCap(magic, &why));
    CHECK(why == "not a cap file");
    CHECK_FALSE(CoopLookParts::ParseCap(CapFile({{kChildParts, 4, {0}}}), &why));
    CHECK(why == "a cap entry has no block size");
    CHECK(CoopLookParts::ParseCap(CapFile({}))->empty());
}

TEST_CASE("look parts: the Cap trim paints only the cap's blocks, over the tunic's colour") {
    using CoopLookParts::TunicPaint;
    const auto green = GreenTunic();
    // The child's headband: blocks 1 and 3; the adult's hood trim: block 0. An offset off a block, one past the
    // texels and an entry of another block size are passed over.
    const auto cap = *CoopLookParts::ParseCap(CapFile(
        {{kChildParts, 16, {16, 48, 20, 4096}}, {kAdultAcs, 8, {0}}, {"Mt_Vest_Player_Adult_Alb", 8, {0}}}));
    const auto tunic = CoopLookParts::TunicPainted(green, TunicPaint{0x3070FFu, std::nullopt}, &cap);
    CHECK(tunic.size() == green.size());
    // No cap colour: the cap follows the tunic (the painting of the tunic alone, the same bytes).
    const auto alone = CoopLookParts::TunicPainted(green, 0x3070FFu);
    for (std::size_t i = 0; i < green.size(); ++i) {
        CHECK(tunic[i].texels == alone[i].texels);
    }
    // A cap colour: the cap's blocks differ from the tunic's painting, every other byte is the same.
    const auto both = CoopLookParts::TunicPainted(green, TunicPaint{0x3070FFu, 0xC02020u}, &cap);
    REQUIRE(both.size() == green.size());
    CHECK(CoopLookTunic::SameLayout(both, green));
    for (std::size_t i = 0; i < green.size(); ++i) {
        CAPTURE(green[i].name);
        CHECK(both[i].texels.size() == green[i].texels.size());
        if (green[i].name == kChildParts) {
            CHECK(Changed(both[i].texels, alone[i].texels, 16) == std::vector<std::size_t>{16, 48});
        } else if (green[i].name == kAdultAcs) {
            CHECK(Changed(both[i].texels, alone[i].texels, 8) == std::vector<std::size_t>{0});
        } else {
            CHECK(both[i].texels == alone[i].texels);   // (the adult's vest: its entry's block size is wrong)
        }
    }
    // The cap's blocks are red now, from green's own texels; the tunic's blue around them.
    using CoopLookPaint::Format;
    const auto& acs = TextureOf(both, kAdultAcs).texels;
    const auto cap_ends = CoopLookPaint::Ends(Format::bc1, std::span<const std::uint8_t>(acs.data(), 8));
    CHECK(CoopLookPaint::ToneOf(cap_ends[0]) == CoopLookPaint::kRed);
    const auto rest = CoopLookPaint::Ends(Format::bc1, std::span<const std::uint8_t>(acs.data() + 8, 8));
    CHECK(CoopLookPaint::ToneOf(rest[0]) == CoopLookPaint::kBlue);
    // On the game's own green: only the cap's blocks change.
    const auto own = CoopLookParts::TunicPainted(green, TunicPaint{std::nullopt, 0xC02020u}, &cap);
    for (std::size_t i = 0; i < green.size(); ++i) {
        CAPTURE(green[i].name);
        if (green[i].name == kChildParts) {
            CHECK(Changed(own[i].texels, green[i].texels, 16) == std::vector<std::size_t>{16, 48});
        } else if (green[i].name == kAdultAcs) {
            CHECK(Changed(own[i].texels, green[i].texels, 8) == std::vector<std::size_t>{0});
        } else {
            CHECK(own[i].texels == green[i].texels);
        }
    }
    // The cap painted from green's texels: the same blocks whatever the tunic's colour.
    const auto other = CoopLookParts::TunicPainted(green, TunicPaint{0xD0D020u, 0xC02020u}, &cap);
    const auto& a = TextureOf(both, kChildParts).texels;
    const auto& b = TextureOf(other, kChildParts).texels;
    CHECK(std::equal(a.begin() + 16, a.begin() + 32, b.begin() + 16));
    CHECK(std::equal(a.begin() + 48, a.begin() + 64, b.begin() + 48));
    // No cap.bin (an older pack): a cap colour changes nothing.
    const auto none = CoopLookParts::TunicPainted(green, TunicPaint{0x3070FFu, 0xC02020u}, nullptr);
    for (std::size_t i = 0; i < green.size(); ++i) {
        CHECK(none[i].texels == alone[i].texels);
    }
    // PaintCap alone: the blocks it changed, the rest of the bytes left.
    std::vector<std::uint8_t> t = TextureOf(green, kChildParts).texels;
    CHECK(CoopLookParts::PaintCap(cap, kChildParts, Format::astc, TextureOf(green, kChildParts).texels, t, 0xC02020u,
                                  0.2) == 2);
    CHECK(Changed(t, TextureOf(green, kChildParts).texels, 16) == std::vector<std::size_t>{16, 48});
    CHECK(CoopLookParts::PaintCap(cap, "Something_Else_Alb", Format::astc, TextureOf(green, kChildParts).texels, t,
                                  0xC02020u, 0.2) == 0);
}

TEST_CASE("look parts (vest-link): one owner per texture, the vest's textures") {
    using CoopLookParts::OwnerOf;
    CHECK(OwnerOf("Mt_Vest_Player_Adult_Alb") == Part::link_vest);
    CHECK(OwnerOf("Mt_Vest_Player_Child_Alb") == Part::link_vest);
    CHECK_FALSE(OwnerOf(CoopLookParts::kTunicTile));
    CHECK_FALSE(OwnerOf("Mt_Vest_Armor_Adult_Goron_Alb"));   // (the Goron tunic's own model: its tunic's colour)
    // Every texture is named once, and every vest texture is a tunic texture (the tunic wardrobe paints it).
    std::set<std::string> seen;
    for (const auto& o : CoopLookParts::Owners()) {
        CHECK(seen.insert(o.texture).second);
        if (o.part != Part::link_vest) continue;
        const auto& tunics = CoopLookParts::TunicTextures();
        CHECK(std::any_of(tunics.begin(), tunics.end(), [&](const auto& t) { return std::string(t.name) == o.texture; }));
    }
    // The vest is the tunic wardrobe's, not the gear's: a look with only a vest makes no gear painting.
    CoopLook::Look look;
    look[Part::link_vest] = 0xC02020u;
    CHECK_FALSE(CoopLookParts::AnyGear(look));
    CHECK(CoopLookParts::Name(look) == CoopLookParts::Name(CoopLook::Look{}));
}

TEST_CASE("look parts (vest-link): a painting's name says the vest, none is 0.11.12's name") {
    using CoopLookParts::TunicPaint;
    using CoopLookParts::TunicPaintOf;
    using CoopLookParts::TunicPainting;
    // No vest: every name as before.
    CHECK(TunicPainting(std::nullopt, std::nullopt, std::nullopt) == "green");
    CHECK(TunicPainting(0x38D040u, std::nullopt, std::nullopt) == "tunic-38D040");
    CHECK(TunicPainting(0x38D040u, 0xC02020u, std::nullopt) == "tunic-38D040-cap-C02020");
    // With one: after the tunic's, before the cap's; the game's own green said as "green".
    CHECK(TunicPainting(std::nullopt, std::nullopt, 0x2040FFu) == "tunic-green-vest-2040FF");
    CHECK(TunicPainting(0x30D040u, std::nullopt, 0x2040FFu) == "tunic-green-vest-2040FF");
    CHECK(TunicPainting(0x38D040u, std::nullopt, 0x2040FFu) == "tunic-38D040-vest-2040FF");
    CHECK(TunicPainting(0x38D040u, 0xC02020u, 0x2040FFu) == "tunic-38D040-vest-2040FF-cap-C02020");
    // Read back.
    CHECK(TunicPaintOf("tunic-green-vest-2040FF") == TunicPaint{std::nullopt, std::nullopt, 0x2040FFu});
    CHECK(TunicPaintOf("tunic-38D040-vest-2040FF") == TunicPaint{0x38D040u, std::nullopt, 0x2040FFu});
    CHECK(TunicPaintOf("tunic-38D040-vest-2040FF-cap-C02020") == TunicPaint{0x38D040u, 0xC02020u, 0x2040FFu});
    CHECK(TunicPaintOf("tunic-green-vest-2040FF-cap-C02020") == TunicPaint{std::nullopt, 0xC02020u, 0x2040FFu});
    CHECK(TunicPaintOf("tunic-38D040-cap-C02020") == TunicPaint{0x38D040u, 0xC02020u, std::nullopt});
    CHECK_FALSE(TunicPaintOf("tunic-38D040-vest-"));
    CHECK_FALSE(TunicPaintOf("tunic-38D040-vest-2040FG"));
    CHECK_FALSE(TunicPaintOf("tunic-38D040-cap-C02020-vest-2040FF"));   // (the cap's is last)
    CHECK_FALSE(CoopLookParts::TunicColour("tunic-38D040-vest-2040FF").has_value());
    CHECK(TunicPainting(0x38D040u, std::nullopt, 0x2040FFu) != TunicPainting(0x38D040u, std::nullopt, 0x2040F8u));
}

TEST_CASE("look parts (vest-link): the vest paints only the vest's textures, unset 0.11.12 byte for byte") {
    using CoopLookParts::TunicPaint;
    using CoopLookPaint::Format;
    using Colour = std::optional<std::uint32_t>;
    const auto green = GreenTunic();
    const char* const kAdultVest = "Mt_Vest_Player_Adult_Alb";   // ASTC: 16-byte blocks
    // The adult's hood trim in the vest's texture (block 16), the child's headband (Mt_Cloth_Parts) block 16.
    const auto cap = *CoopLookParts::ParseCap(CapFile({{kChildParts, 16, {16}}, {kAdultVest, 16, {16}}}));
    for (const Colour tunic : {Colour{}, Colour{0xD02020u}}) {
        CAPTURE(tunic.value_or(0));
        // Unset: the painting of 0.11.12, every byte (with and without cap.bin, with and without a cap colour).
        for (const CoopLookParts::Cap* c : {static_cast<const CoopLookParts::Cap*>(nullptr), &cap}) {
            for (const Colour trim : {Colour{}, Colour{0xE0E020u}}) {
                const auto now = CoopLookParts::TunicPainted(green, TunicPaint{tunic, trim, std::nullopt}, c);
                const auto before = CoopLookParts::TunicPainted(green, TunicPaint{tunic, trim}, c);
                REQUIRE(now.size() == before.size());
                for (std::size_t i = 0; i < now.size(); ++i) CHECK(now[i].texels == before[i].texels);
            }
        }
        const auto alone = CoopLookParts::TunicPainted(green, TunicPaint{tunic, std::nullopt}, &cap);
        const auto all_blue = CoopLookParts::TunicPainted(green, 0x2040FFu);
        const auto vest = CoopLookParts::TunicPainted(green, TunicPaint{tunic, std::nullopt, 0x2040FFu}, &cap);
        REQUIRE(vest.size() == green.size());
        CHECK(CoopLookTunic::SameLayout(vest, green));
        for (std::size_t i = 0; i < green.size(); ++i) {
            CAPTURE(green[i].name);
            if (CoopLookParts::OwnerOf(green[i].name) != Part::link_vest) {
                CHECK(vest[i].texels == alone[i].texels);   // (the tile, the cap's parts, the straps: the tunic's)
                continue;
            }
            if (green[i].name == std::string(kAdultVest)) {
                // The hood trim's block follows the tunic (no Cap trim colour), the rest of it is the vest's.
                CHECK(Changed(vest[i].texels, all_blue[i].texels, 16) == std::vector<std::size_t>{16});
                CHECK(std::equal(vest[i].texels.begin() + 16, vest[i].texels.begin() + 32, alone[i].texels.begin() + 16));
            } else {
                CHECK(vest[i].texels == all_blue[i].texels);
            }
            CHECK(vest[i].texels != green[i].texels);
        }
        // With a Cap trim colour the hood trim's block is the cap's, over the vest.
        const auto trimmed = CoopLookParts::TunicPainted(green, TunicPaint{tunic, 0xE0E020u, 0x2040FFu}, &cap);
        const auto& t = TextureOf(trimmed, kAdultVest).texels;
        const auto cap_only = CoopLookParts::TunicPainted(green, TunicPaint{tunic, 0xE0E020u}, &cap);
        CHECK(std::equal(t.begin() + 16, t.begin() + 32, TextureOf(cap_only, kAdultVest).texels.begin() + 16));
        CHECK(std::equal(t.begin(), t.begin() + 16, TextureOf(all_blue, kAdultVest).texels.begin()));
        // No cap.bin (an older pack): the whole vest texture is the vest's.
        const auto bare = CoopLookParts::TunicPainted(green, TunicPaint{tunic, std::nullopt, 0x2040FFu}, nullptr);
        CHECK(TextureOf(bare, kAdultVest).texels == TextureOf(all_blue, kAdultVest).texels);
    }
}

// A texture painted from green as a puppet's copy holds it (row 198): its last byte marked as the copy's, not green's.
// (Defined before its first use: the vest-link case below.)
std::vector<std::uint8_t> CopyMarked(std::vector<std::uint8_t> texels) {
    if (!texels.empty()) texels.back() ^= CoopLookParts::kSelfMark ^ CoopLookParts::kTunicMark;
    return texels;
}

TEST_CASE("look parts (vest-link): the puppets' tunic copies take their player's vest") {
    using Paint = CoopLookParts::TunicPaint;
    const auto green = GreenTunic();
    auto blue = green;
    for (auto& t : blue) t.texels.front() ^= 0x11;
    const std::vector<std::pair<std::string, CoopLookTunic::Texels>> copies = {{"blue", blue}};
    CHECK(CoopLookParts::PuppetTunicsName({{"blue", Paint{0x123456u, std::nullopt, 0xC02020u}}}) ==
          "ptunics|blue=123456+vestC02020");
    CHECK(CoopLookParts::PuppetTunicsName({{"blue", Paint{0x123456u, 0x2040FFu, 0xC02020u}}}) ==
          "ptunics|blue=123456+cap2040FF+vestC02020");
    CHECK(CoopLookParts::PuppetTunicsName({{"blue", Paint{0x123456u, std::nullopt}}}) == "ptunics|blue=123456");
    // A player's tunic and vest: the copy is green painted in both (TunicPainted), marked as the copy's.
    const auto painted = CoopLookParts::PuppetTunicsTexels(copies, green, {{"blue", Paint{0x123456u, std::nullopt, 0xC02020u}}});
    const auto want = CoopLookParts::TunicPainted(green, Paint{0x123456u, std::nullopt, 0xC02020u}, nullptr);
    REQUIRE(painted.size() == blue.size());
    for (std::size_t i = 0; i < blue.size(); ++i) {
        CAPTURE(blue[i].name);
        CHECK(painted[i].texels == CopyMarked(want[i].texels));
    }
    // The game's own green with a vest: only the vest's textures painted; the tile the game's own.
    const auto own = CoopLookParts::PuppetTunicsTexels(copies, green, {{"blue", Paint{std::nullopt, std::nullopt, 0xC02020u}}});
    REQUIRE(own.size() == blue.size());
    CHECK(own[0].texels == CopyMarked(green[0].texels));
    for (std::size_t i = 0; i < blue.size(); ++i) {
        if (CoopLookParts::OwnerOf(green[i].name) == Part::link_vest) CHECK(own[i].texels != CopyMarked(green[i].texels));
    }
}

TEST_CASE("look parts (row 278, C4-4): with Cap trim on hoods, the Goron and Zora hood trims take the Cap trim") {
    using CoopLookPaint::Format;
    // (the Zora feather: a zora_tunic gear texture in BC1, Shield()'s blue ends in every even block)
    const char* const kZora = "Mt_Feather_Armor_Adult_Zora_Alb";
    const auto gear = Colour({{kZora, Shield()}, {kHylian, Shield()}});
    const auto cap = std::make_shared<const CoopLookParts::Cap>(
        *CoopLookParts::ParseCap(CapFile({{kZora, 8, {0, 32}}, {kChildParts, 16, {16}}})));
    CHECK(CoopLookParts::GearCapTextures(*cap) == 1);   // the child's parts are the tunic painting's
    // A pack made before row 278 lists the Kokiri tunic's only.
    CHECK(CoopLookParts::GearCapTextures(*CoopLookParts::ParseCap(CapFile({{kChildParts, 16, {16}}}))) == 0);
    Look trim;
    trim[Part::cap_trim] = 0xC02020u;
    // C4-4: a 0.11.12 look (a trim, the switch off): no gear byte changes, own Link and the puppets' copies alike.
    CoopLookParts::UseCap(cap);
    for (const auto& t : CoopLookParts::Painted(*gear, trim)) {
        CHECK(t.texels == Shield());
    }
    {
        const auto painted_copy = CoopLookParts::CopyTexels(*gear, 2, trim);
        const auto plain_copy = CoopLookParts::CopyTexels(*gear, 2, std::nullopt);
        REQUIRE(painted_copy.size() == plain_copy.size());
        for (std::size_t i = 0; i < plain_copy.size(); ++i) {
            CHECK(painted_copy[i].texels == plain_copy[i].texels);
        }
    }
    CoopLookParts::CopyLooks old_looks(2);
    old_looks[1] = trim;
    CHECK(CoopLookParts::CopiesName(old_looks) == CoopLookParts::kCopiesBase);
    trim[Part::cap_trim_hoods] = CoopLook::kOn;   // (asked for: row 278 from here on)
    // No cap.bin: the trim changes no gear byte.
    CoopLookParts::UseCap(nullptr);
    for (const auto& t : CoopLookParts::Painted(*gear, trim)) {
        CHECK(t.texels == Shield());
    }
    CoopLookParts::UseCap(cap);
    // The game's own Zora tunic: only its trim's blocks change, to red; the shield (no cap blocks) stays.
    const auto own = CoopLookParts::Painted(*gear, trim);
    REQUIRE(own.size() == 2);
    CHECK(Changed(own[0].texels, Shield(), 8) == std::vector<std::size_t>{0, 32});
    CHECK(own[1].texels == Shield());
    const auto ends_of = [](const std::vector<std::uint8_t>& t, std::size_t at) {
        return CoopLookPaint::Ends(Format::bc1, std::span<const std::uint8_t>(t.data() + at, 8));
    };
    CHECK(CoopLookPaint::ToneOf(ends_of(own[0].texels, 0)[0]) == CoopLookPaint::kRed);
    CHECK(CoopLookPaint::ToneOf(ends_of(own[0].texels, 16)[0]) == CoopLookPaint::kBlue);   // not the cap's
    // Over a painted Zora tunic: the trim's blocks differ from the tunic's painting, every other byte the same.
    Look tunic;
    tunic[Part::zora_tunic] = 0x20A040u;
    tunic[Part::cap_trim_hoods] = CoopLook::kOn;   // (no trim colour: nothing to paint, the tunic's painting alone)
    Look both = tunic;
    both[Part::cap_trim] = 0xC02020u;
    const auto alone = CoopLookParts::Painted(*gear, tunic);
    const auto painted = CoopLookParts::Painted(*gear, both);
    CHECK(Changed(painted[0].texels, alone[0].texels, 8) == std::vector<std::size_t>{0, 32});
    CHECK(CoopLookPaint::ToneOf(ends_of(painted[0].texels, 16)[0]) == CoopLookPaint::kGreen);   // the tunic's
    // Painted from the game's own texels: the trim's blocks are the same whatever the tunic's colour.
    CHECK(std::equal(own[0].texels.begin(), own[0].texels.begin() + 8, painted[0].texels.begin()));
    CHECK(std::equal(own[0].texels.begin() + 32, own[0].texels.begin() + 40, painted[0].texels.begin() + 32));
    // A trim in the tunic's own colour is the tunic's painting byte for byte (the same shading).
    Look same = tunic;
    same[Part::cap_trim] = 0x20A040u;
    CHECK(CoopLookParts::Painted(*gear, same)[0].texels == alone[0].texels);
    // The Goron tunic's colour leaves the Zora tunic alone; the trim still paints it.
    Look goron = trim;
    goron[Part::goron_tunic] = 0x2020C0u;
    CHECK(CoopLookParts::Painted(*gear, goron)[0].texels == own[0].texels);
    // The puppets: a copy painted in a look with a trim has the trim too (CopyTexels: Painted, then marked).
    const auto copy = CoopLookParts::CopyTexels(*gear, 2, trim);
    REQUIRE(copy.size() == 2);
    CHECK(copy[0].name == "C2_Feather_Armor_Adult_Zora_Alb");
    CHECK(copy[0].texels == Marked(own[0].texels, 2));
    CoopLookParts::CopyLooks looks(2);
    looks[1] = trim;
    CHECK(CoopLookParts::CopiesName(looks) != CoopLookParts::kCopiesBase);
    CoopLookParts::UseCap(nullptr);
}

TEST_CASE("look parts (row 185 in the cap): a cap block takes the encoder's grey end beside the hood's red") {
    using CoopLookPaint::Format;
    // BC1 blocks as the Goron hood's trim has them (offline, the game's own texture: 753 of its 14367 cap blocks
    // had a grey or dark end beside the red, painted at the red end only). 565 ends, every texel index used.
    const auto block = [](std::uint16_t c0, std::uint16_t c1) {
        std::vector<std::uint8_t> b{static_cast<std::uint8_t>(c0), static_cast<std::uint8_t>(c0 >> 8),
                                    static_cast<std::uint8_t>(c1), static_cast<std::uint8_t>(c1 >> 8),
                                    0xE4, 0xE4, 0xE4, 0xE4};
        return b;
    };
    const std::uint16_t red = 0xC945, grey = 0x8C71, gold = 0xDDA5;   // (206, 40, 41), (140, 142, 140), (222, 182, 41)
    std::vector<std::uint8_t> original;
    for (const auto& b : {block(red, grey), block(gold, red), block(grey, 0x8C70), block(red, grey)}) {
        original.insert(original.end(), b.begin(), b.end());
    }
    const char* const kGoron = "Mt_Vest_Armor_Adult_Goron_Alb";
    const auto cap = *CoopLookParts::ParseCap(CapFile({{kGoron, 8, {0, 8, 16}}}));   // block 3 is not the cap's
    std::vector<std::uint8_t> t = original;
    const CoopLookPaint::Rule rule{CoopLookPaint::kRed, 0x2040C0u, CoopLookPaint::Takes::tones, 0.2};
    CHECK(CoopLookParts::PaintCap(cap, kGoron, Format::bc1, original, t, rule, CoopLookPaint::kRed) == 3);
    const auto tones_at = [&](std::size_t at) {
        std::uint32_t tones = 0;
        for (const auto& e : CoopLookPaint::Ends(Format::bc1, std::span<const std::uint8_t>(t.data() + at, 8))) {
            tones |= CoopLookPaint::ToneOf(e);
        }
        return tones;
    };
    CHECK(tones_at(0) == CoopLookPaint::kBlue);                             // both ends: no grey speck left
    CHECK(tones_at(8) == (CoopLookPaint::kBlue | CoopLookPaint::kGold));    // a coloured end (gold) is kept
    CHECK(tones_at(16) == CoopLookPaint::kBlue);                            // a grey cap block: the trim's
    CHECK(std::equal(t.begin() + 24, t.end(), original.begin() + 24));     // not a cap block: untouched
}

TEST_CASE("look tunic: the wardrobe draws the tunic and the Cap trim as one painting") {
    using CoopLookParts::TunicPaint;
    FakeTextures m(kBase, 0x10000);
    // (GreenTunic's ASTC textures hold the same texels; the wardrobe finds a texture by its texels, so the
    // child's parts get one block of their own)
    auto green = GreenTunic();
    for (auto& t : green) {
        if (t.name == kChildParts) {
            t.texels[7 * 16 + 8] ^= 0x10;
        }
    }
    const auto cap = *CoopLookParts::ParseCap(CapFile({{kChildParts, 16, {16}}}));
    CoopLookTunic::Wardrobe::Host host;
    host.textures = &m;
    host.file = [&](const std::string& name) -> std::optional<std::vector<std::uint8_t>> {   // (the module's TunicFile)
        if (name == "green") {
            return CoopLookTunic::Pack(green);
        }
        if (const auto paint = CoopLookParts::TunicPaintOf(name)) {
            return CoopLookTunic::Pack(CoopLookParts::TunicPainted(green, *paint, &cap));
        }
        return std::nullopt;
    };
    host.log = [](const std::string&) {};
    CoopLookTunic::Wardrobe w(host);
    const auto parts = TextureOf(green, kChildParts);   // (a copy: gcc -Werror=dangling-reference)
    const std::uint64_t at = kBase + 0x2000;
    PutFile(m, at, parts.name, parts.texels);
    const auto drawn = [&](const std::vector<std::uint8_t>& t) { return m.Drawn(at + kOffset, t.size()) == t; };
    w.Wear(CoopLookParts::TunicPainting(0x3070FFu, 0xC02020u));
    w.Step(0);
    const auto both = CoopLookParts::TunicPainted(green, TunicPaint{0x3070FFu, 0xC02020u}, &cap);
    CHECK(drawn(TextureOf(both, kChildParts).texels));
    // The cap colour taken away: the cap follows the tunic again.
    w.Wear(CoopLookParts::TunicPainting(0x3070FFu, std::nullopt));
    w.Step(20);
    CHECK(drawn(TextureOf(CoopLookParts::TunicPainted(green, 0x3070FFu), kChildParts).texels));
    // The game's own green with a cap colour: only the cap's block drawn over.
    w.Wear(CoopLookParts::TunicPainting(std::nullopt, 0xC02020u));
    w.Step(40);
    const auto own = CoopLookParts::TunicPainted(green, TunicPaint{std::nullopt, 0xC02020u}, &cap);
    CHECK(drawn(TextureOf(own, kChildParts).texels));
    CHECK(Changed(TextureOf(own, kChildParts).texels, parts.texels, 16) == std::vector<std::size_t>{16});
}

TEST_CASE("look (row 198 guard): a texture of your Link found more than once is named") {
    using CoopLookTunic::Place;
    std::vector<Place> places(4);
    places[0].texture = 0, places[1].texture = 2, places[2].texture = 2, places[3].texture = 5;
    const auto twice = CoopLookTunic::Repeated(places);
    REQUIRE(twice.size() == 1);
    CHECK(twice[0] == std::pair<std::size_t, std::size_t>{2, 2});
    places.pop_back();
    places[2].texture = 3;
    CHECK(CoopLookTunic::Repeated(places).empty());
}

TEST_CASE("look (row 198): where the places lie, and two wardrobes over one texture") {
    using CoopLookTunic::Place;
    CoopLookTunic::Texels names(2);
    names[0].name = "Mt_Weapon_Shield_Hylian_Alb";
    names[1].name = "Mt_Weapon_Shield_Hylian_Mtl";
    std::vector<Place> own(2);
    own[0] = {0, 0x1000, 7, 0x100, nullptr, nullptr, false};
    own[1] = {1, 0x3000, 8, 0x10, nullptr, nullptr, false};
    CHECK(CoopLookTunic::PlacesLine(own, &names) ==
          "Mt_Weapon_Shield_Hylian_Alb@0x1000/7+256 Mt_Weapon_Shield_Hylian_Mtl@0x3000/8+16");
    CHECK(CoopLookTunic::PlacesLine(own, nullptr) == "#0@0x1000/7+256 #1@0x3000/8+16");
    std::vector<Place> theirs(2);
    theirs[0] = {4, 0x1100, 9, 0x100, nullptr, nullptr, false};   // starts after own[0]'s end: apart
    theirs[1] = {5, 0x2ff8, 10, 0x10, nullptr, nullptr, false};   // its last 8 bytes on own[1]'s first
    const auto both = CoopLookTunic::Overlaps(own, theirs);
    REQUIRE(both.size() == 1);
    CHECK(both[0] == std::pair<std::size_t, std::size_t>{1, 1});
    theirs[1].address = 0x3010;   // right after own[1]: apart
    CHECK(CoopLookTunic::Overlaps(own, theirs).empty());
}

TEST_CASE("look (0.11.9): the puppets' tunic copies, each repainted in the exact colour of the player given it") {
    const auto green = GreenTunic();
    // Two copies as the pack wrote them (here: green's texels shifted, so they differ from the painting).
    auto red = green, blue = green;
    for (auto& t : red) t.texels.back() ^= 0xA5;
    for (auto& t : blue) t.texels.front() ^= 0x11;
    blue.back().texels.push_back(0);   // (a texture of another size: kept as written)
    const std::vector<std::pair<std::string, CoopLookTunic::Texels>> copies = {{"red", red}, {"blue", blue}};
    CHECK(CoopLookParts::PuppetTunicsName({}) == "ptunics");
    using Paint = CoopLookParts::TunicPaint;
    CHECK(CoopLookParts::PuppetTunicsName({{"red", Paint{0xFF6820u, std::nullopt}}, {"blue", Paint{0x123456u, std::nullopt}}}) ==
          "ptunics|blue=123456|red=FF6820");
    CHECK(CoopLookParts::PuppetTunicsName({{"red", Paint{0xFF6820u, 0x2040FFu}}}) == "ptunics|red=FF6820+cap2040FF");   // (the trim too)
    // None painted: the base, every copy as written.
    auto base = CoopLookParts::PuppetTunicsTexels(copies, green, {});
    REQUIRE(base.size() == red.size() + blue.size());
    CHECK(CoopLookTunic::SameLayout(base, base));
    for (std::size_t i = 0; i < red.size(); ++i) CHECK(base[i].texels == red[i].texels);
    // Blue given to a player in #123456: its textures from green in that colour, red's as written.
    const auto painted = CoopLookParts::PuppetTunicsTexels(copies, green, {{"blue", Paint{0x123456u, std::nullopt}}});
    REQUIRE(painted.size() == base.size());
    CHECK(CoopLookTunic::SameLayout(painted, base));   // (the wardrobe draws a painting over the base, texture by texture)
    const auto want = CoopLookParts::TunicPainted(green, 0x123456u);
    for (std::size_t i = 0; i < red.size(); ++i) CHECK(painted[i].texels == red[i].texels);
    for (std::size_t i = 0; i + 1 < blue.size(); ++i) {
        CHECK(painted[red.size() + i].texels == CopyMarked(want[i].texels));
        CHECK(painted[red.size() + i].name == blue[i].name);
    }
    CHECK(painted.back().texels == blue.back().texels);   // (another size: as written)

    // The dark tile (review round 2): in the copies it is the main tile darker (BC3, the main tile's size); green's is
    // another size (ASTC): painted from green's main tile in the colour scaled by kDarkScale.
    REQUIRE(green.size() >= 2);
    auto green2 = green;   // (its dark tile another size than the tile, as the game's ASTC one is)
    const std::vector<std::uint8_t> block(green2[1].texels.begin(), green2[1].texels.begin() + 16);
    green2[1].texels.insert(green2[1].texels.end(), block.begin(), block.end());
    auto red2 = green2;
    red2[1].name = "Angin_Tile_R_Dark_Alb";
    red2[1].texels = red2[0].texels;   // (as long as the main tile)
    REQUIRE(red2[1].texels.size() != green2[1].texels.size());
    const auto dark = CoopLookParts::PuppetTunicsTexels({{"red", red2}}, green2, {{"red", Paint{0xC86432u, std::nullopt}}});
    const auto darker = CoopLookParts::TunicPainted(green2, 0x804020u);   // (0xC8, 0x64, 0x32 times 0.64, rounded)
    CHECK(dark[1].texels == CopyMarked(darker[0].texels));
    CHECK(dark[0].texels == CopyMarked(CoopLookParts::TunicPainted(green2, 0xC86432u)[0].texels));

    // Row 243: no colour, or the preset green 30D040 (slot 3's), is the game's own green on a puppet too, as for the
    // player's own Link (TunicPainting): the copy's textures are green's as they are, not painted lime.
    for (const std::optional<std::uint32_t> own : {std::optional<std::uint32_t>{}, std::optional<std::uint32_t>{0x30D040u}}) {
        const auto game = CoopLookParts::PuppetTunicsTexels(copies, green, {{"blue", Paint{own, std::nullopt}}});
        REQUIRE(game.size() == base.size());
        // (the main tile: the game's own, unchanged but for the copy's mark: never your own Link's texels, row 198)
        CHECK(game[red.size()].texels == CopyMarked(green[0].texels));
        CHECK(game[red.size()].texels != green[0].texels);
        CHECK(game[red.size()].texels != CoopLookParts::TunicPainted(green, 0x30D040u)[0].texels);   // (not the lime)
        CHECK(game[0].texels == red[0].texels);   // (the others' copies as written)
    }
    // The child's dark tile for the game's own green (review nit): its colour is the game's OWN dark tile's (green2[1],
    // read as it is), not the preset's lime scaled by kDarkScale; the main tile stays the game's own.
    {
        bool game_green = false;
        for (const auto& c : CoopLookPaint::Ends(CoopLookPaint::Format::astc, green2[1].texels)) {
            game_green = game_green || CoopLookPaint::IsGreen(c);
        }
        const auto own_dark = CoopLookParts::PuppetTunicsTexels({{"red", red2}}, green2, {{"red", Paint{std::nullopt, std::nullopt}}});
        REQUIRE(own_dark.size() == red2.size());
        CHECK(own_dark[0].texels == CopyMarked(green2[0].texels));   // (the main tile: the game's own, the copy's mark)
        CHECK(own_dark[1].texels.size() == red2[1].texels.size());   // (the copy's dark tile's size)
        const auto lime_dark = CoopLookParts::TunicPainted(green2, 0x1F8529u);   // (30D040 times 0.64, rounded: the old result)
        if (game_green) {
            CHECK(own_dark[1].texels != lime_dark[0].texels);
            CHECK(own_dark[1].texels != own_dark[0].texels);   // (darker than the main tile)
        } else {
            CHECK(own_dark[1].texels == CopyMarked(lime_dark[0].texels));   // (no game colour readable in this fixture: the preset's)
        }
    }
    // Another colour is painted as before.
    CHECK(CoopLookParts::PuppetTunicsTexels(copies, green, {{"blue", Paint{0x30D041u, std::nullopt}}})[red.size()].texels ==
          CopyMarked(CoopLookParts::TunicPainted(green, 0x30D041u)[0].texels));
}

TEST_CASE("look (kokiri-band-c124): a puppet's tunic copy holds your own Link's texels for the same look, Cap trim too") {
    // The run cap-trim-c44: P1 (3070FF, Cap trim FFC020) showed a yellow hood band on their own Link and a blue one on
    // their puppet. Same look: same texels (but for the copy's mark); the difference was the distance (cap.bin's
    // smaller mip levels, tools/puppet_pack/look_cap.py smaller_level), not the copy.
    const auto green = GreenTunic();
    auto blue = green;
    for (auto& t : blue) t.texels.back() ^= CoopLookParts::kSelfMark ^ CoopLookParts::kTunicMark;   // (as the pack marks)
    const std::vector<std::pair<std::string, CoopLookTunic::Texels>> copies = {{"blue", blue}};
    const auto cap = *CoopLookParts::ParseCap(
        CapFile({{kChildParts, 16, {16, 48}}, {kAdultAcs, 8, {0, 8}}, {"Mt_Vest_Player_Adult_Alb", 16, {0, 16}}}));
    using Paint = CoopLookParts::TunicPaint;
    for (const std::optional<std::uint32_t> tunic : {std::optional<std::uint32_t>{0x3070FFu}, std::optional<std::uint32_t>{},
                                                     std::optional<std::uint32_t>{0x202020u}}) {
        for (const std::optional<std::uint32_t> trim : {std::optional<std::uint32_t>{0xFFC020u}, std::optional<std::uint32_t>{}}) {
            // Your own Link: the painting's name (TunicPainting) read back (TunicPaintOf), as the wardrobe's file is made.
            const auto name = CoopLookParts::TunicPainting(tunic, trim);
            const auto paint = CoopLookParts::TunicPaintOf(name);
            const auto own = paint ? CoopLookParts::TunicPainted(green, *paint, &cap) : green;   // (no paint: the game's own)
            const auto puppet = CoopLookParts::PuppetTunicsTexels(copies, green, {{"blue", Paint{tunic, trim}}}, &cap);
            REQUIRE(puppet.size() == own.size());
            for (std::size_t i = 0; i < own.size(); ++i) {
                if (own[i].name == "Angin_Tile_A_Dark_Alb") continue;   // (the copies' dark tile: BC3, another size)
                CAPTURE(name);
                CAPTURE(own[i].name);
                CHECK(puppet[i].texels == CopyMarked(own[i].texels));
            }
        }
    }
}

TEST_CASE("look (row 198): no puppet's tunic copy is drawn in your own Link's texels, and its wardrobe never takes yours") {
    const auto green = GreenTunic();   // (your own Link's: green.bin, the game's own texels marked kSelfMark)
    auto cyan = green;
    for (auto& t : cyan) t.texels.back() ^= CoopLookParts::kSelfMark ^ CoopLookParts::kTunicMark;   // (as the pack marks)
    const std::vector<std::pair<std::string, CoopLookTunic::Texels>> copies = {{"cyan", cyan}};
    using Paint = CoopLookParts::TunicPaint;
    // 0.11.10 host log: a green player given the cyan copy had it drawn in green.bin as it is = your own Link's texels.
    for (const std::optional<std::uint32_t> colour :
         {std::optional<std::uint32_t>{}, std::optional<std::uint32_t>{0x30D040u}, std::optional<std::uint32_t>{0xFF6820u}}) {
        const auto drawn = CoopLookParts::PuppetTunicsTexels(copies, green, {{"cyan", Paint{colour, std::nullopt}}});
        const auto yours = colour ? CoopLookParts::TunicPainted(green, *colour) : green;   // (your Link in that colour)
        for (const auto& t : drawn) {
            for (const auto& g : green) CHECK(t.texels != g.texels);
            for (const auto& y : yours) CHECK(t.texels != y.texels);
        }
    }

    // A puppets' wardrobe looks only for the copies as the pack wrote them (its base), never for its painting: the
    // game's memory holds your own Link's texture in the painting's texels (9) and the copy's (1).
    FakeTextures m(kBase, 0x10000);
    PutFile(m, kBase + 0x1000, "Tile_A", TexelsOf(9));   // your own Link's
    PutFile(m, kBase + 0x4000, "Tile_A", TexelsOf(1));   // the puppet's copy
    const std::map<std::string, std::vector<std::uint8_t>> pack = {
        {"base", LookFile({{"Tile_A", TexelsOf(1)}})},
        {"painted", LookFile({{"Tile_A", TexelsOf(9)}})},
    };
    for (const bool in_memory : {true, false}) {
        CoopLookTunic::Wardrobe::Host host;
        host.textures = &m;
        host.base = "base";
        host.what = "puppets' tunics";
        host.target_in_memory = in_memory;
        host.file = [&](const std::string& c) -> std::optional<std::vector<std::uint8_t>> {
            const auto it = pack.find(c);
            return it == pack.end() ? std::nullopt : std::optional(it->second);
        };
        CoopLookTunic::Wardrobe w(host);
        w.Wear("painted");
        w.Step(0);
        CHECK(Drawn(m, kBase + 0x4000 + kOffset, 9));   // (the copy in its painting)
        // (your Link's texture: taken by the old search, left alone now)
        CHECK(w.places().size() == (in_memory ? 2u : 1u));
        if (!in_memory) CHECK(w.places()[0].address == kBase + 0x4000 + kOffset);
        w.Clear();
    }
}
