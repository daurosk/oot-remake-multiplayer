#include "coop_colors.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>

#include "coop_puppet.h"

namespace CoopColors {
namespace {

struct Named {
    const char* name;
    std::uint32_t rgb;
};
// Also in tools/release/kit/scripts/coop-ini.ps1 (Test-CoopColor) and
// docs/play-online.md: keep the three the same.
constexpr Named kNamed[] = {
    {"red", 0xFF3030},    {"orange", 0xFF8020}, {"yellow", 0xFFC020}, {"green", 0x30D040},
    {"cyan", 0x20D0E0},   {"blue", 0x3070FF},   {"purple", 0xA040FF}, {"pink", 0xFF60C0},
    {"white", 0xFFFFFF},  {"black", 0x202020},  {"brown", 0x8B5A2B},  {"gray", 0xA0A0A0},
    {"grey", 0xA0A0A0},
};

struct Tunic {
    std::uint32_t rgb;     // the kNamed colour it stands for
    std::string_view suffix;
};
// The puppet pack's tunic presets (tools/puppet_pack/tunic.py COLORS; keep the
// two the same), each at the colour of its name above. Green is the game's own.
constexpr Tunic kTunics[] = {
    {0xFF3030, "Red"},  {0xFF8020, "Orange"}, {0xFFC020, "Yellow"}, {0x30D040, ""},
    {0x20D0E0, "Cyan"}, {0x3070FF, "Blue"},   {0xA040FF, "Purple"}, {0xFF60C0, "Pink"},
    {0xFFFFFF, "White"}, {0x202020, "Black"},
};

char Lower(char c) {
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

int HexDigit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    c = Lower(c);
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

}  // namespace

std::optional<std::uint32_t> Parse(std::string_view text) {
    const auto trim = [&text] {
        while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) text.remove_prefix(1);
        while (!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r')) {
            text.remove_suffix(1);
        }
    };
    trim();
    // Quotes around it ("#FF8020", as players type them in an ini).
    if (text.size() >= 2 && (text.front() == '"' || text.front() == '\'') && text.back() == text.front()) {
        text = text.substr(1, text.size() - 2);
        trim();
    }
    for (const Named& n : kNamed) {
        const std::string_view name(n.name);
        if (name.size() == text.size() &&
            std::equal(name.begin(), name.end(), text.begin(),
                       [](char a, char b) { return a == Lower(b); })) {
            return n.rgb;
        }
    }
    // rgb(255, 128, 32) / rgba(...), as colour pickers copy it.
    if (text.size() > 5 && (text.substr(0, 4) == "rgb(" || text.substr(0, 5) == "rgba(") && text.back() == ')') {
        std::string_view inside = text.substr(text.find('(') + 1);
        inside.remove_suffix(1);
        std::uint32_t rgb = 0;
        for (int part = 0; part < 3; ++part) {
            while (!inside.empty() && inside.front() == ' ') inside.remove_prefix(1);
            int value = 0, digits = 0;
            while (!inside.empty() && inside.front() >= '0' && inside.front() <= '9' && digits < 4) {
                value = value * 10 + (inside.front() - '0');
                inside.remove_prefix(1);
                ++digits;
            }
            while (!inside.empty() && inside.front() == ' ') inside.remove_prefix(1);
            if (digits == 0 || value > 255) return std::nullopt;
            if (part < 2) {
                if (inside.empty() || inside.front() != ',') return std::nullopt;
                inside.remove_prefix(1);
            }
            rgb = (rgb << 8) | static_cast<std::uint32_t>(value);
        }
        return rgb;
    }
    if (!text.empty() && text.front() == '#') {
        text.remove_prefix(1);
    } else if ((text.size() == 8 || text.size() == 10) && text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) {
        text.remove_prefix(2);   // 0xRRGGBB
    }
    if (text.size() == 8) text.remove_suffix(2);   // RRGGBBAA, as colour pickers copy it: the alpha dropped
    if (text.size() == 3) {   // #RGB: each digit twice
        std::uint32_t rgb = 0;
        for (const char c : text) {
            const int d = HexDigit(c);
            if (d < 0) return std::nullopt;
            rgb = (rgb << 8) | static_cast<std::uint32_t>(d * 17);
        }
        return rgb;
    }
    if (text.size() != 6) return std::nullopt;
    std::uint32_t rgb = 0;
    for (const char c : text) {
        const int d = HexDigit(c);
        if (d < 0) return std::nullopt;
        rgb = (rgb << 4) | static_cast<std::uint32_t>(d);
    }
    return rgb;
}

const char* Names() {
    return "red, orange, yellow, green, cyan, blue, purple, pink, white, black, brown, gray";
}

std::string Text(std::uint32_t rgb) {
    char out[8];
    std::snprintf(out, sizeof(out), "#%06X", static_cast<unsigned>(rgb & 0xFFFFFF));
    return out;
}

Rgba TintOf(std::uint32_t rgb, float strength) {
    if (!std::isfinite(strength)) strength = 0.0f;
    strength = std::clamp(strength, 0.0f, 1.0f);
    if (strength == 0.0f) return {0.0f, 0.0f, 0.0f, 0.0f};
    return {static_cast<float>((rgb >> 16) & 0xFF) / 255.0f,
            static_cast<float>((rgb >> 8) & 0xFF) / 255.0f,
            static_cast<float>(rgb & 0xFF) / 255.0f, strength};
}

float StrengthFrom(const char* text) {
    if (text == nullptr || *text == '\0') return kDefaultStrength;
    const std::string_view t(text);
    if (t == "off" || t == "OFF" || t == "Off") return 0.0f;
    char* end = nullptr;
    const float f = std::strtof(text, &end);
    if (end == text || *end != '\0' || !std::isfinite(f) || f < 0.0f || f > 1.0f) {
        return kDefaultStrength;
    }
    return f;
}

std::uint64_t ModelOf(CoopPuppet::Guest& guest, std::uint64_t actor) {
    if (actor == 0) return 0;
    std::uint64_t parts = 0;
    if (!guest.Read(actor + addr::kActorParts, &parts, sizeof(parts)) || parts == 0) return 0;
    std::uint64_t model = 0;
    if (!guest.Read(parts + addr::kPartsModel, &model, sizeof(model))) return 0;
    return model;
}

Applied Apply(CoopPuppet::Guest& guest, std::uint64_t actor, const Rgba& tint) {
    const std::uint64_t model = ModelOf(guest, actor);
    if (model == 0) return Applied::no_model;
    Rgba now{};
    if (!guest.Read(model + addr::kModelColor, now.data(), sizeof(now))) return Applied::no_model;
    if (now == tint) return Applied::same;
    std::uint32_t dirty = 0;
    if (!guest.Read(model + addr::kModelDirty, &dirty, sizeof(dirty))) return Applied::no_model;
    guest.Write(model + addr::kModelColor, tint.data(), sizeof(tint));
    dirty |= addr::kDirtyColor;
    guest.Write(model + addr::kModelDirty, &dirty, sizeof(dirty));
    return Applied::written;
}

std::optional<Stun> ReadStun(CoopPuppet::Guest& guest, std::uint64_t actor) {
    const std::uint64_t model = ModelOf(guest, actor);
    if (model == 0) return std::nullopt;
    Stun s;
    if (!guest.Read(model + addr::kModelStun, &s.ratio, sizeof(s.ratio)) ||
        !guest.Read(model + addr::kModelStunShown, &s.shown, sizeof(s.shown))) {
        return std::nullopt;
    }
    if (!std::isfinite(s.ratio) || !std::isfinite(s.shown)) return std::nullopt;
    return s;
}

Applied ApplyStun(CoopPuppet::Guest& guest, std::uint64_t actor, const Stun& stun) {
    const std::uint64_t model = ModelOf(guest, actor);
    if (model == 0) return Applied::no_model;
    const auto now = ReadStun(guest, actor);
    if (now && *now == stun) return Applied::same;
    std::uint32_t dirty = 0;
    if (!guest.Read(model + addr::kModelDirty, &dirty, sizeof(dirty))) return Applied::no_model;
    guest.Write(model + addr::kModelStun, &stun.ratio, sizeof(stun.ratio));
    guest.Write(model + addr::kModelStunShown, &stun.shown, sizeof(stun.shown));
    dirty |= addr::kDirtyStun;
    guest.Write(model + addr::kModelDirty, &dirty, sizeof(dirty));
    return Applied::written;
}

std::optional<Hurt> ReadHurt(CoopPuppet::Guest& guest, std::uint64_t actor) {
    const std::uint64_t model = ModelOf(guest, actor);
    if (model == 0) return std::nullopt;
    Hurt h;
    if (!guest.Read(model + addr::kModelColor, h.colour.data(), sizeof(h.colour)) ||
        !guest.Read(model + addr::kModelDamage, &h.damage, sizeof(h.damage)) ||
        !guest.Read(model + addr::kModelDamageShown, &h.damage_shown, sizeof(h.damage_shown))) {
        return std::nullopt;
    }
    for (const float v : {h.colour[0], h.colour[1], h.colour[2], h.colour[3], h.damage, h.damage_shown}) {
        if (!std::isfinite(v)) return std::nullopt;
    }
    return h;
}

Applied ApplyHurt(CoopPuppet::Guest& guest, std::uint64_t actor, const Hurt& hurt) {
    const std::uint64_t model = ModelOf(guest, actor);
    if (model == 0) return Applied::no_model;
    const auto now = ReadHurt(guest, actor);
    if (now && *now == hurt) return Applied::same;
    std::uint32_t dirty = 0;
    if (!guest.Read(model + addr::kModelDirty, &dirty, sizeof(dirty))) return Applied::no_model;
    if (!now || now->colour != hurt.colour) {
        guest.Write(model + addr::kModelColor, hurt.colour.data(), sizeof(hurt.colour));
        dirty |= addr::kDirtyColor;
    }
    if (!now || now->damage != hurt.damage || now->damage_shown != hurt.damage_shown) {
        guest.Write(model + addr::kModelDamage, &hurt.damage, sizeof(hurt.damage));
        guest.Write(model + addr::kModelDamageShown, &hurt.damage_shown, sizeof(hurt.damage_shown));
        dirty |= addr::kDirtyDamage;
    }
    guest.Write(model + addr::kModelDirty, &dirty, sizeof(dirty));
    return Applied::written;
}

namespace {
Applied ApplyLook(CoopPuppet::Guest& guest, std::uint64_t actor, const Stun& look) {
    return ApplyStun(guest, actor, look);
}
Applied ApplyLook(CoopPuppet::Guest& guest, std::uint64_t actor, const Hurt& look) {
    return ApplyHurt(guest, actor, look);
}
}  // namespace

template <class T>
std::size_t ModelLooks<T>::Show(CoopPuppet::Guest& guest, const std::vector<Want>& wants,
                                const std::function<bool(std::uint64_t)>& alive) {
    std::size_t writes = 0;
    std::map<std::uint64_t, T> kept;
    for (const Want& w : wants) {
        if (alive && !alive(w.actor)) continue;
        const auto had = written_.find(w.actor);
        const T want = w.look.value_or(T{});
        if (want == T{}) {
            // Its owner's look is over (or it is no copy of another player's now): the 0 only where ours was.
            if (had != written_.end() && ApplyLook(guest, w.actor, T{}) == Applied::written) ++writes;
            continue;
        }
        const Applied a = ApplyLook(guest, w.actor, want);
        if (a == Applied::written) {
            ++writes;
            put_ = std::make_pair(w.actor, want);  // design-enemy-sync phase 4: Say
            ++puts_;
        }
        if (a != Applied::no_model) kept[w.actor] = want;
    }
    written_ = std::move(kept);
    return writes;
}

template <class T>
std::size_t ModelLooks<T>::EndAll(CoopPuppet::Guest& guest, const std::function<bool(std::uint64_t)>& alive) {
    std::vector<Want> ends;
    for (const auto& [actor, look] : written_) ends.push_back({actor, std::nullopt});
    return Show(guest, ends, alive);
}

template <class T>
std::optional<std::string> ModelLooks<T>::Say(std::uint64_t now_us) {
    if (!put_ || (said_at_ && now_us >= *said_at_ && now_us - *said_at_ < kSayEveryUs)) {
        return std::nullopt;
    }
    char actor[24];
    std::snprintf(actor, sizeof actor, "%#llx", static_cast<unsigned long long>(put_->first));
    std::string line = Describe(put_->second) + " put on copy " + actor + " (its owner's, " +
                       std::to_string(puts_) + (puts_ == 1 ? " write" : " writes") + " since the last line)";
    put_.reset();
    puts_ = 0;
    said_at_ = now_us;
    return line;
}

std::string Describe(const Stun& look) {
    char text[48];
    std::snprintf(text, sizeof text, "stun look %.2f", static_cast<double>(look.ratio));
    return text;
}

std::string Describe(const Hurt& look) {
    char text[64];
    std::snprintf(text, sizeof text, "hurt look: flash %.2f, damage %.2f", static_cast<double>(look.colour[3]),
                  static_cast<double>(look.damage));
    return text;
}

template class ModelLooks<Stun>;
template class ModelLooks<Hurt>;

std::optional<std::uint32_t> TunicColour(std::string_view suffix) {
    for (const auto& t : kTunics) {
        if (!suffix.empty() && t.suffix == suffix) return t.rgb;
    }
    return std::nullopt;
}

namespace {
// TunicOf's distance (luma and chroma, chroma counted double).
double TunicDistance(std::uint32_t a, std::uint32_t b) {
    const auto ycc = [](std::uint32_t c) {
        const double r = (c >> 16) & 0xFF, g = (c >> 8) & 0xFF, bl = c & 0xFF;
        const double y = 0.299 * r + 0.587 * g + 0.114 * bl;
        return std::array<double, 3>{y, 0.564 * (bl - y), 0.713 * (r - y)};
    };
    const auto p = ycc(a), q = ycc(b);
    const double dy = p[0] - q[0], db = p[1] - q[1], dr = p[2] - q[2];
    return dy * dy + 2.0 * (db * db + dr * dr);
}
}  // namespace

std::map<std::uint8_t, std::uint32_t> TunicsShown(const std::vector<std::pair<std::uint8_t, std::uint32_t>>& players,
                                                  const std::map<std::uint8_t, TunicCopy>& copies, bool repainted,
                                                  std::uint32_t plain) {
    const auto preset = [plain](std::string_view suffix) { return TunicColour(suffix).value_or(plain); };
    std::map<std::string, std::uint32_t> painted;   // a copy's suffix -> the colour its exact owner paints it
    if (repainted) {
        for (const auto& [number, rgb] : players) {
            const auto it = copies.find(number);
            if (it != copies.end() && it->second.exact && !it->second.suffix.empty()) painted[it->second.suffix] = rgb & 0xFFFFFFu;
        }
    }
    std::map<std::uint8_t, std::uint32_t> out;
    for (const auto& [number, rgb] : players) {
        if (!repainted) {
            out[number] = preset(TunicOf(rgb));
            continue;
        }
        const auto it = copies.find(number);
        const std::string suffix = it != copies.end() ? it->second.suffix : std::string(TunicOf(rgb));
        const auto p = painted.find(suffix);
        out[number] = p != painted.end() ? p->second : preset(suffix);
    }
    return out;
}

std::map<std::uint8_t, TunicCopy> AssignTunicCopies(const std::vector<std::pair<std::uint8_t, std::uint32_t>>& players,
                                                   const std::map<std::uint8_t, TunicCopy>& before) {
    auto sorted = players;
    std::sort(sorted.begin(), sorted.end());
    std::map<std::uint8_t, TunicCopy> out;
    std::vector<std::string_view> taken;
    // (first, the players who stay keep the exact copy they had)
    for (const auto& [number, rgb] : sorted) {
        const auto it = before.find(number);
        if (it == before.end() || !it->second.exact || it->second.suffix.empty()) continue;
        const auto known = std::find_if(std::begin(kTunics), std::end(kTunics),
                                        [&](const Tunic& t) { return !t.suffix.empty() && t.suffix == it->second.suffix; });
        if (known == std::end(kTunics) || std::find(taken.begin(), taken.end(), known->suffix) != taken.end()) continue;
        taken.push_back(known->suffix);
        out[number] = TunicCopy{std::string(known->suffix), true};
    }
    for (const auto& [number, rgb] : sorted) {
        if (out.count(number) != 0) continue;
        std::string_view best;
        double best_d = -1.0;
        for (const auto& t : kTunics) {
            if (t.suffix.empty() || std::find(taken.begin(), taken.end(), t.suffix) != taken.end()) continue;
            const double d = TunicDistance(rgb, t.rgb);
            if (best_d < 0.0 || d < best_d) best_d = d, best = t.suffix;
        }
        if (!best.empty()) {
            taken.push_back(best);
            out[number] = TunicCopy{std::string(best), true};
        } else {
            out[number] = TunicCopy{std::string(TunicOf(rgb)), false};   // (more than nine: the nearest, shared)
        }
    }
    return out;
}

std::string_view TunicOf(std::uint32_t rgb) {
    // Brightness (luma) and colour (chroma) apart, chroma counted double: a
    // plain RGB distance puts gray (A0A0A0) nearer pink than white.
    struct Ycc {
        double y, cb, cr;
    };
    const auto ycc = [](std::uint32_t c) {
        const double r = (c >> 16) & 0xFF, g = (c >> 8) & 0xFF, b = c & 0xFF;
        const double y = 0.299 * r + 0.587 * g + 0.114 * b;
        return Ycc{y, 0.564 * (b - y), 0.713 * (r - y)};
    };
    const Ycc want = ycc(rgb);
    std::string_view best;
    double best_d = -1.0;
    for (const auto& t : kTunics) {
        const Ycc have = ycc(t.rgb);
        const double dy = want.y - have.y, db = want.cb - have.cb, dr = want.cr - have.cr;
        const double d = dy * dy + 2.0 * (db * db + dr * dr);
        if (best_d < 0.0 || d < best_d) {
            best_d = d;
            best = t.suffix;
        }
    }
    return best;
}

const std::vector<std::string_view>& Tunics() {
    static const std::vector<std::string_view> all = [] {
        std::vector<std::string_view> v;
        for (const auto& t : kTunics) {
            if (!t.suffix.empty()) {
                v.push_back(t.suffix);
            }
        }
        return v;
    }();
    return all;
}

}  // namespace CoopColors
