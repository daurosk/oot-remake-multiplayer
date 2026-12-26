// SPDX-License-Identifier: GPL-3.0-or-later
// The other players' name tags on the game's own balloons (coop_native_tags.h).
#include "coop_native_tags.h"
#include "coop_pane_alpha.h"
#include "coop_show_step.h"
#include "coop_native_ui.h"   // ScreenLive: only a live screen handed out (party-hud-crash-c126)

#include <algorithm>
#include <cmath>
#include <cstring>

namespace CoopNativeTags {

namespace {

// Bytes in the UTF-8 sequence `lead` starts; 0 for a byte that cannot start one.
std::size_t SequenceBytes(unsigned char lead) {
    if (lead < 0x80) return 1;
    if (lead >= 0xC2 && lead <= 0xDF) return 2;
    if (lead >= 0xE0 && lead <= 0xEF) return 3;
    if (lead >= 0xF0 && lead <= 0xF4) return 4;
    return 0;
}

// Whether s[i..i+n) is a whole, shortest-form, non-surrogate UTF-8 character.
bool WholeCharacter(std::string_view s, std::size_t i, std::size_t n) {
    if (i + n > s.size()) return false;
    for (std::size_t k = 1; k < n; ++k) {
        if ((static_cast<unsigned char>(s[i + k]) & 0xC0) != 0x80) return false;
    }
    const auto b0 = static_cast<unsigned char>(s[i]);
    const auto b1 = n > 1 ? static_cast<unsigned char>(s[i + 1]) : 0;
    if (n == 3 && ((b0 == 0xE0 && b1 < 0xA0) || (b0 == 0xED && b1 >= 0xA0))) return false;  // overlong, surrogate
    if (n == 4 && ((b0 == 0xF0 && b1 < 0x90) || (b0 == 0xF4 && b1 >= 0x90))) return false;  // overlong, past U+10FFFF
    return true;
}

template <typename T>
bool ReadValue(Game& game, std::uint64_t address, T& out) {
    return game.Read(address, &out, sizeof out);
}

// A message reference as the game's text setter reads it: {const char* utf8, u32 bytes, i64 -1}.
struct Ref {
    std::uint64_t text = 0;
    std::uint32_t bytes = 0;
    std::uint32_t pad = 0;
    std::int64_t end = -1;
};
static_assert(sizeof(Ref) == 24);

constexpr std::uint64_t kColours = Balloons::NameSlot(addr::kParts, 0);   // block+: the colour slots
constexpr std::uint64_t kPaneName = kColours + 16 * addr::kParts;         // block+: "T_Text_00"
constexpr char kTextPane[] = "T_Text_00";
static_assert(sizeof kTextPane <= 16);

std::uint64_t PartRoot(Game& game, std::uint64_t part) {
    if (part == 0) return 0;
    const auto root = game.Call(game.MainBase() + addr::kPartRootPane, {part + 0x40, 0, 0, 0, 0});
    return root ? *root : 0;
}

bool ShowPane(Game& game, std::uint64_t pane, bool shown) {
    return pane != 0 && game.Call(game.MainBase() + addr::kPaneShow, {pane, shown ? 1u : 0u, 0, 0, 0}).has_value();
}

bool PaneShown(Game& game, std::uint64_t pane) {
    std::uint32_t flags = 0;
    return pane != 0 && ReadValue(game, pane + addr::kPaneFlags, flags) && (flags & 1u) != 0;
}

bool HasAnims(Game& game, std::uint64_t part) {
    std::uint64_t anims[2] = {};
    return game.Read(part + addr::kLayoutAnims, anims, sizeof anims) && (anims[0] | anims[1]) != 0;
}

// As the balloon step shows one of its own: a closed part opened (its in animation, when it has one, brings it in),
// the root pane shown when the part has no animations (row 379: through FadeShow, `fade` its root's).
void OpenPart(Game& game, std::uint64_t part, std::uint64_t root, Fade& fade) {
    std::uint8_t state = 0;
    std::uint64_t open_arg = 0;
    if (ReadValue(game, part + addr::kLayoutState, state) && state == 0) {
        ReadValue(game, part + addr::kLayoutOpenArg, open_arg);
        game.Call(game.MainBase() + addr::kLayoutOpen, {part, 0, 0, 1, open_arg != 0 ? 1u : 0u});
    }
    if (HasAnims(game, part)) {
        CoopPaneAlpha::Refresh(game, game.MainBase(), root);   // (A277: as FadeShow does for the others)
        return;
    }
    if (fade.shown == 1 && !PaneShown(game, root)) fade.shown = 0;   // (hidden since by someone else: shown again)
    FadeShow(game, root, fade, true);
}

// As the balloon step lets one of its own go: an open part closed (not one already closing), the root pane hidden
// when the part has no animations (row 379: faded first, hidden at the next step: FadeShow).
void ClosePart(Game& game, std::uint64_t part, Fade& fade) {
    std::uint8_t state = 0;
    if (ReadValue(game, part + addr::kLayoutState, state) && state != 0 && state != 3) {
        game.Call(game.MainBase() + addr::kLayoutClose, {part, 0, 0, 1, 0});
    }
    if (!HasAnims(game, part)) FadeShow(game, PartRoot(game, part), fade, false);
}

std::uint64_t ScreenRoot(Game& game, std::uint64_t screen) {
    std::uint64_t layout = 0;
    return screen != 0 && ReadValue(game, screen + addr::kScreenLayout, layout) && layout != 0
               ? PartRoot(game, layout)
               : 0;
}

}  // namespace

void FadeShow(Game& game, std::uint64_t pane, Fade& fade, bool want) {
    if (pane == 0) return;
    struct Ops {
        Game& game;
        std::uint64_t pane;
        bool shown() { return PaneShown(game, pane); }
        std::optional<float> own() {
            float a = 0.0f;
            return ReadValue(game, pane + addr::kPaneOwnAlpha, a) ? std::optional<float>(a) : std::nullopt;
        }
        bool alpha(float a) { return game.CallFloat(game.MainBase() + addr::kPaneAlpha, pane, a).has_value(); }
        bool show(bool on) { return ShowPane(game, pane, on); }
    } ops{game, pane};
    CoopShowStep::Step(ops, fade, want);
    // (A277: worked out while the screen still faded in after a load, and left so: worked out again by the game)
    if (want && fade.shown == 1) CoopPaneAlpha::Refresh(game, game.MainBase(), pane);
}

std::string Clean(std::string_view utf8, std::size_t max_bytes) {
    std::string out;
    out.reserve(std::min(utf8.size(), max_bytes));
    std::size_t i = 0;
    while (i < utf8.size()) {
        const auto lead = static_cast<unsigned char>(utf8[i]);
        std::size_t n = SequenceBytes(lead);
        std::string_view piece;
        if (n == 0 || !WholeCharacter(utf8, i, n)) {
            piece = "?";
            n = 1;  // and start again at the next byte
        } else if (n == 1 && (lead < 0x20 || lead == 0x7F)) {
            piece = lead == '\t' || lead == '\n' || lead == '\r' ? " " : "";  // tags (0x0E) and controls go
        } else {
            piece = utf8.substr(i, n);
        }
        if (out.size() + piece.size() > max_bytes) break;
        out.append(piece);
        i += n;
    }
    return out;
}

std::array<float, 2> PictureScale(float width, float height) {
    // (host/hos_wide_ui.c: GAME 16:9, HUD_FULL 3:2, hos_hud_scale; the same 1.001 / 0.999 margins)
    constexpr float kGame = 16.0f / 9.0f, kHudFull = 1.5f;
    if (!(width > 0.0f) || !(height > 0.0f) || !std::isfinite(width) || !std::isfinite(height)) return {1.0f, 1.0f};
    const float r = width / height;
    if (r > kGame * 1.001f) return {kGame / r, 1.0f};
    if (r < kGame * 0.999f) {
        const float k = r < kHudFull ? r / kHudFull : 1.0f;
        return {k * kGame / r, k};
    }
    return {1.0f, 1.0f};
}

std::array<float, 2> PictureHalf(float width, float height) {
    const auto q = PictureScale(width, height);
    return {addr::kHalfWidth / q[0], addr::kHalfHeight / q[1]};
}

std::array<float, 2> LayoutPoint(float x, float y, float width, float height) {
    if (!(width > 0.0f) || !(height > 0.0f)) return {0.0f, 0.0f};
    const auto half = PictureHalf(width, height);
    return {(x / width * 2.0f - 1.0f) * half[0], (1.0f - y / height * 2.0f) * half[1]};
}

std::optional<Box> PaneBox(const float m[12], float w, float h) {
    if (!std::isfinite(w) || !std::isfinite(h) || !(w > 0.0f) || !(h > 0.0f)) return std::nullopt;
    for (int i = 0; i < 12; ++i) {
        if (!std::isfinite(m[i])) return std::nullopt;
    }
    Box b{1e9f, -1e9f, 1e9f, -1e9f};
    for (const float x : {-0.5f * w, 0.5f * w}) {
        for (const float y : {-0.5f * h, 0.5f * h}) {
            const float gx = m[0] * x + m[3] * y + m[9], gy = m[1] * x + m[4] * y + m[10];
            b.left = std::min(b.left, gx), b.right = std::max(b.right, gx);
            b.bottom = std::min(b.bottom, gy), b.top = std::max(b.top, gy);
        }
    }
    if (!(b.right > b.left) || !(b.top > b.bottom) || b.right - b.left > 2.0f * addr::kHalfWidth ||
        b.top - b.bottom > 2.0f * addr::kHalfHeight) {
        return std::nullopt;
    }
    return b;
}

std::optional<Box> PaneBox(const float m[12], float x, float y, float w, float h) {
    float at[12];
    std::copy(m, m + 12, at);
    at[9] += m[0] * x + m[3] * y, at[10] += m[1] * x + m[4] * y;
    return PaneBox(at, w, h);
}

float TagWidth(const std::string& name) {
    const float extra = static_cast<float>(CoopNativeUi::Width(name)) - static_cast<float>(CoopNativeUi::Width("B"));
    return kTagWidthOne + std::max(extra, 0.0f) * kTagEm / 100.0f;   // (Width: hundredths of an em)
}

Box TagReach(const std::string& name) {
    return {kTagLeft - kTagMargin, kTagLeft + TagWidth(name) + kTagMargin, kTagBottom - kTagMargin,
            kTagBottom + kTagHeight + kTagMargin};
}

std::optional<std::array<float, 2>> Avoid(const std::string& name, const std::array<float, 2>& at,
                                          const std::vector<Box>& keep_out, std::array<float, 2> half) {
    const Box reach = TagReach(name);
    // (the point is clear of a box when it is outside the box grown by the balloon's reach)
    const auto inside = [&](const Box& b, const std::array<float, 2>& p) {
        return p[0] > b.left - reach.right && p[0] < b.right - reach.left && p[1] > b.bottom - reach.top &&
               p[1] < b.top - reach.bottom;
    };
    // The whole balloon on the picture (PictureHalf), not its point alone: a long name at the right edge was cut there.
    // (a balloon wider than the picture: its start is kept)
    const float x_max = std::max(half[0] - reach.right, -half[0] - reach.left), y_max = half[1] - reach.top;
    const auto on_canvas = [&](const std::array<float, 2>& p) {
        return p[0] >= -half[0] && p[0] <= x_max && p[1] >= -half[1] && p[1] <= y_max;
    };
    const std::array<float, 2> p{std::min(at[0], x_max), std::min(at[1], y_max)};
    const auto clear = [&](const std::array<float, 2>& q) {
        return std::none_of(keep_out.begin(), keep_out.end(), [&](const Box& b) {
            return b.right > b.left && b.top > b.bottom && inside(b, q);
        });
    };
    if (clear(p)) return p;
    // The nearest clear point has each of its x and y either unchanged or on a side of a (grown) box: all of those are
    // tried, so boxes side by side (the game's HUD in a corner) never push the tag back and forth between them.
    std::vector<float> xs{p[0]}, ys{p[1]};
    for (const Box& b : keep_out) {
        if (!(b.right > b.left) || !(b.top > b.bottom)) continue;
        xs.push_back(b.left - reach.right), xs.push_back(b.right - reach.left);
        ys.push_back(b.bottom - reach.top), ys.push_back(b.top - reach.bottom);
    }
    std::optional<std::array<float, 2>> best;
    float best_cost = 0.0f;
    for (const float x : xs) {
        for (const float y : ys) {
            const std::array<float, 2> q{x, y};
            const float cost = (x - p[0]) * (x - p[0]) + (y - p[1]) * (y - p[1]);
            if ((best && cost >= best_cost) || !on_canvas(q) || !clear(q)) continue;
            best = q, best_cost = cost;
        }
    }
    return best;
}

std::uint32_t TagColour(std::string_view armor, std::uint32_t kokiri, std::uint32_t goron, std::uint32_t zora) {
    if (armor.starts_with("Armor_Adult_Goron")) return goron & 0xFFFFFFu;
    if (armor.starts_with("Armor_Adult_Zora")) return zora & 0xFFFFFFu;
    return kokiri & 0xFFFFFFu;
}

std::vector<PartTag> PlanParts(const std::vector<Spot>& far_to_near, float width, float height,
                               const std::vector<Box>& keep_out, const std::vector<Spot>& labels,
                               std::vector<LabelFate>* fates) {
    std::vector<PartTag> out;
    if (fates != nullptr) fates->assign(labels.size(), LabelFate::over_cap);
    if (!(width > 0.0f) || !(height > 0.0f)) return out;
    const auto half = PictureHalf(width, height);
    for (auto it = far_to_near.rbegin(); it != far_to_near.rend() && out.size() < kMaxTags; ++it) {
        if (!(it->alpha > 0.0f) || !std::isfinite(it->x) || !std::isfinite(it->y)) continue;
        PartTag t;
        t.name = Clean(it->name, kNameBytes);
        if (t.name.empty()) continue;
        t.name += it->mark;   // (after the cut: a long name never loses its mark; Name's slot has room for it)
        t.at = LayoutPoint(it->x, it->y, width, height);
        if (std::fabs(t.at[0]) > half[0] || std::fabs(t.at[1]) > half[1]) continue;   // (off the picture)
        // tag-hud-0130: never over a co-op HUD panel; and (no panel too) the whole balloon on the picture
        const auto clear = Avoid(t.name, t.at, keep_out, half);
        if (!clear) continue;
        t.at = *clear;
        t.part = addr::kParts - 1 - out.size();
        t.rgb = it->rgb & 0xFFFFFFu;
        out.push_back(std::move(t));
    }
    // (mod API v5) The labels on the parts the tags left, nearest first, the same checks as a tag.
    std::size_t placed = 0;
    for (std::size_t i = 0; i < labels.size(); ++i) {
        const Spot& l = labels[i];
        LabelFate fate = LabelFate::over_cap;
        PartTag t;
        if (!(l.alpha > 0.0f) || !std::isfinite(l.x) || !std::isfinite(l.y) ||
            (t.name = Clean(l.name, kNameBytes)).empty()) {
            fate = LabelFate::bad;
        } else if (t.at = LayoutPoint(l.x, l.y, width, height);
                   std::fabs(t.at[0]) > half[0] || std::fabs(t.at[1]) > half[1]) {
            fate = LabelFate::off_picture;
        } else if (out.size() < kMaxTags && placed < kMaxLabels) {
            const auto clear = Avoid(t.name, t.at, keep_out, half);
            if (!clear) {
                fate = LabelFate::in_hud;
            } else {
                t.at = *clear;
                t.part = addr::kParts - 1 - out.size();
                t.rgb = l.rgb & 0xFFFFFFu;
                t.label = static_cast<int>(i);
                out.push_back(std::move(t));
                ++placed;
                fate = LabelFate::shown;
            }
        }
        if (fates != nullptr) (*fates)[i] = fate;
    }
    return out;
}

std::uint64_t ScreenByVtable(Game& game, std::uint64_t vtable_offset) {
    if (CoopNativeUi::PlayUiDown()) return 0;   // (nothing is live: CoopNativeUi::ScreenLive)
    const std::uint64_t base = game.MainBase();
    std::uint64_t got = 0, manager = 0, screens = 0;
    std::uint32_t count = 0;
    if (!ReadValue(game, base + addr::kUiManagerGot, got) || got == 0 || !ReadValue(game, got, manager) ||
        manager == 0 || !ReadValue(game, manager + addr::kUiCount, count) ||
        !ReadValue(game, manager + addr::kUiScreens, screens) || screens == 0 || count > 512) {
        return 0;
    }
    for (std::uint32_t i = 0; i < count; ++i) {
        std::uint64_t screen = 0, vt = 0;
        if (ReadValue(game, screens + i * 8ull, screen) && screen != 0 && ReadValue(game, screen, vt) &&
            vt == base + vtable_offset && CoopNativeUi::ScreenLive(screen)) {
            return screen;
        }
    }
    return 0;
}

// As f_8022a3e0 (pane, s0 x, s1 y): the call takes two floats, so its steps are done here. Bit 8 of the flags: a
// pane the game places another way (not a balloon's root): left alone. Same place: nothing. Else x, y at +0x6c; with
// bit 20, the pane's dirty bit 6 is set as the game does (f_815457d0 with the newly set bits) and f_8154d540 tells the
// layout.
bool MovePane(Game& game, std::uint64_t pane, const std::array<float, 2>& at) {
    std::uint32_t flags = 0;
    if (pane == 0 || !ReadValue(game, pane + addr::kPaneFlags, flags) || (flags & (1u << 8)) != 0) return false;
    float now[2] = {};
    if (game.Read(pane + addr::kPaneXY, now, sizeof now) && now[0] == at[0] && now[1] == at[1]) return true;
    if (!game.Write(pane + addr::kPaneXY, at.data(), sizeof(float) * 2)) return false;
    if ((flags & (1u << 20)) == 0) return true;
    return MarkPaneMoved(game, pane);
}

bool MarkPaneMoved(Game& game, std::uint64_t pane) {
    std::uint32_t word[2] = {};
    if (!game.Read(pane, word, sizeof word)) return false;
    const std::uint32_t mark = word[1] & 0x40u;
    if ((mark & ~word[0]) != 0) {
        const std::uint32_t set = word[0] | mark;
        game.Write(pane, &set, sizeof set);
        game.Call(game.MainBase() + addr::kPaneMarkA, {pane, mark & ~word[0], 0, 0, 0});
    }
    return game.Call(game.MainBase() + addr::kPaneMarkB, {pane, 0, 0, 0, 0}).has_value();
}

std::vector<Held> LayoutsHeld(Game& game, std::uint64_t screen, std::size_t bytes, std::string_view contains) {
    std::vector<Held> out;
    std::vector<std::uint64_t> words(bytes / 8);
    if (screen == 0 || words.empty() || !game.Read(screen, words.data(), words.size() * 8)) return out;
    for (std::size_t i = 0; i < words.size(); ++i) {
        const std::uint64_t p = words[i];
        std::uint64_t res = 0, name_at = 0;
        if (p < 0x80000000ull || (p & 7) != 0 || !ReadValue(game, p + 0xf8, res) || res < 0x80000000ull ||
            !ReadValue(game, res + 0x18, name_at) || name_at < 0x80000000ull) {
            continue;
        }
        char text[48] = {};
        if (!game.Read(name_at, text, sizeof text - 1)) continue;
        const std::string name(text);   // (the last byte stays 0)
        bool readable = name.size() >= 4;
        for (const char c : name) readable = readable && c > 0x20 && c < 0x7f;
        if (!readable || name.find(contains) == std::string::npos) continue;
        out.push_back({i * 8, p, name});
    }
    return out;
}

bool Balloons::Block(Game& game) {
    if (block_ != 0) return true;
    if (block_failed_) return false;
    const auto got = game.Call(game.MainBase() + addr::kMalloc, {kBlockBytes, 0, 0, 0, 0});
    if (!got || *got == 0) {
        block_failed_ = true;
        return false;
    }
    std::vector<std::uint8_t> zero(kBlockBytes, 0);
    std::memcpy(zero.data() + kPaneName, kTextPane, sizeof kTextPane);
    if (!game.Write(*got, zero.data(), zero.size())) {
        block_failed_ = true;
        return false;
    }
    block_ = *got;
    return true;
}

// The part's T_Text_00 shows `name` (from one of the part's own slots: the text box keeps the pointer, so a new name
// goes into a slot the box has not shown for kNameReuseSteps steps and CoopTextSlots::kReuseMs (row 411); none free:
// the old name stays a step longer).
// The part's text box (kind 2 pane T_Text_00: *(*(pane+8)+8), as Colour), looked up once per part object; 0: none.
std::uint64_t Balloons::TextBox(Game& game, std::size_t i, std::uint64_t part) {
    if (box_on_[i] == part) return box_[i];
    box_on_[i] = part;
    box_[i] = 0;
    const auto pane = game.Call(game.MainBase() + addr::kPaneByName, {part, block_ + kPaneName, 0, 0, 0});
    std::uint32_t flags = 0;
    std::uint64_t inner = 0, textbox = 0;
    if (pane && *pane != 0 && ReadValue(game, *pane + addr::kPaneFlags, flags) && ((flags >> 22) & 0xF) == 2 &&
        ReadValue(game, *pane + 8, inner) && inner != 0 && ReadValue(game, inner + 8, textbox)) {
        box_[i] = textbox;
    }
    return box_[i];
}

// Row 430: part `i` is ours to show a tag on: not while one of the game's own balloons has it; marked taken in the
// game's record while we hold it.
bool Balloons::Take(Game& game, std::size_t i, std::uint64_t part) {
    const std::uint64_t record = screen_ + addr::kPartTable + i * addr::kPartStride;
    std::uint8_t taken = 0;
    if (!ReadValue(game, record + addr::kPartTaken, taken)) return false;
    if (taken != 0) return taken_[i] == part;   // (ours already, or the game's own balloon has it)
    const std::uint8_t one = 1;
    if (!game.Write(record + addr::kPartTaken, &one, sizeof one)) return false;
    taken_[i] = part;
    return true;
}

// Row 468: part `i` shows a name of ours: its text box points into our block (the box keeps the very pointer we gave
// it, docs/game-ui.md f_80459680 at +0xf0; the block is never freed, so no balloon of the game's points there), at a
// name that is not blank (row 449's Name(..., "") leaves no name of ours).
bool Balloons::Ours(Game& game, std::size_t i, std::uint64_t part) {
    if (block_ == 0 || part == 0) return false;
    const std::uint64_t box = TextBox(game, i, part);
    std::uint64_t text = 0;
    std::uint8_t first = 0;
    return box != 0 && ReadValue(game, box + addr::kTextBoxText, text) && text >= block_ && text < block_ + kBlockBytes &&
           ReadValue(game, text, first) && first != 0;
}

// Row 468: on a screen find, what we hold is read back from the game: a part showing our name that is marked taken or
// still open (opening, open, closing) is ours (taken_ when marked; part_of_ + used_, so it is named again when its tag
// is planned, else closed and given back); every other part is not. `same`: the screen taken_ is of, in the same
// play-UI generation (not found for a step): a part we marked there and still marked stays ours also when its box
// cannot be read (as before row 468). True when any part was ours.
bool Balloons::Reclaim(Game& game, std::uint64_t screen, bool same) {
    bool any = false;
    for (std::size_t i = 0; i < addr::kParts; ++i) {
        const std::uint64_t had = same ? taken_[i] : 0;
        taken_[i] = 0;
        give_wait_[i] = 0;
        if (i == 0) continue;   // (part 0 is the game's own, never planned)
        const std::uint64_t record = screen + addr::kPartTable + i * addr::kPartStride;
        std::uint64_t part = 0;
        std::uint8_t taken = 0, state = 0;
        if (!ReadValue(game, record, part) || part == 0 || !ReadValue(game, record + addr::kPartTaken, taken)) continue;
        ReadValue(game, part + addr::kLayoutState, state);
        if ((taken == 0 && state == 0) || !((had == part && taken != 0) || Ours(game, i, part))) continue;
        if (taken != 0) taken_[i] = part;
        part_of_[i] = part;
        used_.push_back(part);
        if (!HasAnims(game, part)) part_fade_[i].shown = PaneShown(game, PartRoot(game, part)) ? 1 : 0;
        any = true;
    }
    return any;
}

bool Balloons::GiveBack(Game& game, std::size_t i) {
    if (taken_[i] == 0) return true;
    if (screen_ == 0 || screen_ != taken_screen_) return false;   // (its screen is not there now: kept, given back once it is)
    const std::uint64_t record = screen_ + addr::kPartTable + i * addr::kPartStride;
    std::uint64_t part = 0;
    const std::uint8_t none = 0;
    // (only the record still of that part object, on the screen we marked it on)
    if (screen_ != 0 && ReadValue(game, record, part) && part == taken_[i]) {
        // Row 449: closed first (state 0), so a balloon of the game's that takes it sets its own text.
        std::uint8_t state = 0;
        const bool closed = !ReadValue(game, part + addr::kLayoutState, state) || state == 0;
        if (!closed && ++give_wait_[i] < kGiveBackWaitSteps) return false;
        if (!closed) Name(game, i, part, "");   // (never closed: no name of ours left on it)
        game.Write(record + addr::kPartTaken, &none, sizeof none);
    }
    taken_[i] = 0;
    give_wait_[i] = 0;
    return true;
}

bool Balloons::Name(Game& game, std::size_t i, std::uint64_t part, const std::string& name) {
    if (named_on_[i] == part && box_text_[i] != 0) {
        // Row 430: is the box still on the text we set? (the game's own balloon step sets its text on a closed part)
        std::uint64_t now_text = 0;
        const std::uint64_t box = TextBox(game, i, part);
        if (box != 0 && ReadValue(game, box + addr::kTextBoxText, now_text) && now_text != box_text_[i]) {
            slots_[i].Leave(steps_, now_ms_);
            named_on_[i] = 0;
            rgb_on_[i] = 0;
            box_text_[i] = 0;
            ++renamed_;
        }
    }
    if (named_on_[i] == part && named_[i] == name) return true;
    const auto free = slots_[i].Free(steps_, now_ms_);
    if (!free) return named_on_[i] == part;   // (shown with its old name, set again next step)
    const std::size_t k = *free;
    const std::uint64_t slot = block_ + NameSlot(i, k);
    std::string bytes = name.substr(0, kSlotBytes - sizeof(Ref) - 1);
    bytes.push_back('\0');
    Ref ref;
    ref.text = slot + sizeof(Ref);
    ref.bytes = static_cast<std::uint32_t>(bytes.size() - 1);
    if (!game.Write(ref.text, bytes.data(), bytes.size()) || !game.Write(slot, &ref, sizeof ref) ||
        !game.Call(game.MainBase() + addr::kSetPaneText, {part, block_ + kPaneName, slot, 1, 0})) {
        named_on_[i] = 0;
        return false;
    }
    slots_[i].Shows(k, steps_, now_ms_);   // (the slot the box showed till now waits)
    box_text_[i] = 0;
    if (const std::uint64_t box = TextBox(game, i, part)) ReadValue(game, box + addr::kTextBoxText, box_text_[i]);
    named_on_[i] = part;
    named_[i] = name;
    return true;
}

// The player's colour on the part's text: both colours of the text box (the top and the bottom of its gradient) as
// the layout's own animation sets them. Only on a text pane (kind 2, bits 22 to 25 of the flags); left as the game
// has it otherwise.
void Balloons::Colour(Game& game, std::size_t i, std::uint64_t part, std::uint32_t rgb) {
    if (rgb_on_[i] == part && rgb_[i] == rgb) return;
    rgb_on_[i] = part;
    rgb_[i] = rgb;
    const auto pane = game.Call(game.MainBase() + addr::kPaneByName, {part, block_ + kPaneName, 0, 0, 0});
    std::uint32_t flags = 0;
    std::uint64_t inner = 0, textbox = 0;
    if (!pane || *pane == 0 || !ReadValue(game, *pane + addr::kPaneFlags, flags) || ((flags >> 22) & 0xF) != 2 ||
        !ReadValue(game, *pane + 8, inner) || inner == 0 || !ReadValue(game, inner + 8, textbox) || textbox == 0) {
        return;
    }
    const float rgba[4] = {static_cast<float>((rgb >> 16) & 0xFF) / 255.0f, static_cast<float>((rgb >> 8) & 0xFF) / 255.0f,
                           static_cast<float>(rgb & 0xFF) / 255.0f, 1.0f};
    const std::uint64_t at = block_ + kColours + i * 16;
    if (!game.Write(at, rgba, sizeof rgba)) return;
    game.Call(game.MainBase() + addr::kTextColour0, {textbox, at, 0, 0, 0});
    game.Call(game.MainBase() + addr::kTextColour1, {textbox, at, 0, 0, 0});
}

bool Balloons::Step(Game& game, const std::vector<Spot>& far_to_near, float width, float height,
                     const std::vector<Box>& keep_out, const std::vector<Spot>& labels) {
    const std::uint64_t screen = ScreenByVtable(game, addr::kBalloonVtable);
    ++steps_;
    now_ms_ = game.NowMs();
    if (screen != screen_) {
        screen_ = screen;
        // Row 468: the balloon screen and its part records live through a scene load (owner P2 log 4456-4985: the
        // same screen found again, our mark still in its record). What we held is rebuilt from the records below
        // (Reclaim), never just dropped: dropped, an open part with our name stayed open with nobody to close it.
        used_.clear();
        named_on_ = {};
        rgb_on_ = {};
        box_on_ = {}, box_ = {}, box_text_ = {};
        // review-b212-2: the screen's root keeps its fade while no screen is found for a moment (a read, not
        // live) and the same screen comes back: a root forgotten mid-fade stayed lit at own alpha 0, so no balloon
        // (ours or the game's own) was ever seen again. The same screen = the same address in the same play-UI
        // generation (CoopNativeUi::PlayUiGeneration). The title frees every play screen, and one made again at the
        // old address is a new screen whose root is not ours to fade or hide. A scene load does NOT always free the
        // balloon screen (row 468): when Reclaim finds parts of ours on it, it is the same screen and its root is
        // given back as we left it.
        const std::uint64_t gen = CoopNativeUi::PlayUiGeneration();
        // (row 468: the root as we left it, given back below when this is the same screen after all)
        const bool forced_before = root_forced_ && root_screen_ == screen;
        const Fade fade_before = root_fade_;
        bool root_reset = false;
        if (screen != 0 && (screen != root_screen_ || gen != root_gen_)) {
            root_forced_ = false;
            root_fade_ = {};
            root_screen_ = screen, root_gen_ = gen;
            root_reset = true;
        }
        part_fade_ = {};
        part_of_ = {};
        if (screen != 0) {
            // Row 430 / 468: the parts we hold, from the game's own records (a new screen, at an old address or not,
            // holds none of ours).
            const bool reclaimed = Reclaim(game, screen, screen == taken_screen_ && gen == taken_gen_);
            taken_screen_ = screen, taken_gen_ = gen;
            // review-0140-g note 1: a part of ours reclaimed = the same screen; a root we lit before the load is
            // still ours to fade back hidden once our tags are gone.
            if (reclaimed && root_reset && forced_before) root_forced_ = true, root_fade_ = fade_before;
        }
        // Row 411: the boxes may still be drawn (the same screen found again a moment later, or the old one's last
        // frames): the slots they showed wait as just left, never written at once (was: every slot free, slot 0
        // written under a box still showing it).
        for (auto& s : slots_) s.Leave(steps_, now_ms_);
    }
    seen_ = {};
    label_fates_.clear();
    if (screen == 0) return false;
    const auto plan = PlanParts(far_to_near, width, height, keep_out, labels, &label_fates_);
    std::vector<std::uint64_t> now;
    std::vector<bool> shown_labels(labels.size(), false);
    if (!plan.empty() && Block(game)) {
        std::array<bool, addr::kParts> planned{}, got{};
        for (const auto& tag : plan) planned[tag.part < addr::kParts ? tag.part : 0] = true;
        for (const auto& tag : plan) {
            // Row 430: the planned part, or, while one of the game's own balloons has it, the last part that is
            // neither planned for another tag nor the game's.
            std::size_t index = addr::kParts;
            std::uint64_t part = 0;
            for (std::size_t n = 0; n < addr::kParts && index == addr::kParts; ++n) {
                const std::size_t c = n == 0 ? tag.part : addr::kParts - n;
                if (c == 0 || c >= addr::kParts || got[c] || (n != 0 && (planned[c] || c == tag.part))) continue;
                std::uint64_t p = 0;
                if (!ReadValue(game, screen + addr::kPartTable + c * addr::kPartStride, p) || p == 0) {
                    if (n == 0) break;   // (no part object there: as before, no tag)
                    continue;
                }
                if (Take(game, c, p)) index = c, part = p;
            }
            if (index == addr::kParts) continue;
            got[index] = true;
            moved_parts_ += index != tag.part;
            if (!Name(game, index, part, tag.name)) continue;
            Colour(game, index, part, tag.rgb);
            const std::uint64_t root = PartRoot(game, part);
            if (root == 0 || !MovePane(game, root, tag.at)) continue;
            if (part_of_[index] != part) part_fade_[index] = {}, part_of_[index] = part;
            OpenPart(game, part, root, part_fade_[index]);
            now.push_back(part);
            if (tag.label >= 0) shown_labels[static_cast<std::size_t>(tag.label)] = true;
        }
    }
    // (mod API v5) a label planned but given no part here (the game had it, no memory): over the cap
    for (std::size_t i = 0; i < label_fates_.size(); ++i) {
        if (label_fates_[i] == LabelFate::shown && !shown_labels[i]) label_fates_[i] = LabelFate::over_cap;
    }
    // Row 379: parts let go (closed, a root with no animations faded) and roots still fading hidden at this step.
    for (std::size_t i = 0; i < addr::kParts; ++i) {
        const std::uint64_t part = part_of_[i];
        if (part == 0 || std::find(now.begin(), now.end(), part) != now.end()) continue;
        if (std::find(used_.begin(), used_.end(), part) != used_.end()) ClosePart(game, part, part_fade_[i]);
        else if (part_fade_[i].Fading()) FadeShow(game, PartRoot(game, part), part_fade_[i], false);
    }
    // Row 430: parts we marked taken and show no tag on this step go back to the game (row 449: after the close
    // above, once closed).
    for (std::size_t i = 0; i < addr::kParts; ++i) {
        if (taken_[i] != 0 && std::find(now.begin(), now.end(), taken_[i]) == now.end()) GiveBack(game, i);
        else if (taken_[i] != 0) give_wait_[i] = 0;
    }
    used_ = std::move(now);
    // The screen's root pane: shown while we have tags (the game hides it when its own NPC balloon is behind the
    // camera or none ran yet), given back hidden once ours are gone and we were the ones who showed it (row 379:
    // faded first, its own alpha put back once hidden, so the game's own balloons keep theirs).
    const std::uint64_t screen_root = ScreenRoot(game, screen);
    const bool root_lit = PaneShown(game, screen_root);
    if (!used_.empty() && screen_root != 0 && (!root_lit || root_fade_.Fading())) {
        if (!root_lit && !root_fade_.Fading()) root_fade_.shown = 0;   // (hidden by the game: ours to show again)
        FadeShow(game, screen_root, root_fade_, true);
        root_forced_ = root_fade_.shown == 1 || root_forced_;
    } else if (used_.empty() && root_forced_) {
        FadeShow(game, screen_root, root_fade_, false);
        root_forced_ = root_fade_.shown != 0;
    }
    seen_.shown = used_.size();
    seen_.screen_root = PaneShown(game, screen_root);
    for (const std::uint64_t part : used_) {
        std::uint8_t state = 0;
        seen_.open += ReadValue(game, part + addr::kLayoutState, state) && (state == 1 || state == 2);
    }
    return block_ != 0 || plan.empty();
}

// Row 379: one fade step; call it again (or Step) until Settled() to have the faded panes hidden.
void Balloons::HideAll(Game& game) {
    for (std::size_t i = 0; i < addr::kParts; ++i) {
        const std::uint64_t part = part_of_[i];
        if (part == 0) continue;
        if (std::find(used_.begin(), used_.end(), part) != used_.end()) ClosePart(game, part, part_fade_[i]);
        else if (part_fade_[i].Fading()) FadeShow(game, PartRoot(game, part), part_fade_[i], false);
    }
    used_.clear();
    for (std::size_t i = 0; i < addr::kParts; ++i) GiveBack(game, i);   // row 430
    if (root_forced_) {
        FadeShow(game, ScreenRoot(game, screen_), root_fade_, false);
        root_forced_ = root_fade_.shown != 0;
    }
    seen_ = {};
}

bool Balloons::Settled() const {
    if (root_forced_ || root_fade_.Fading()) return false;
    // Row 449: a part still to be given back once closed (on the screen it was marked on) keeps the steps coming.
    // Row 468: so does one while no screen is found (a load): Reclaim runs on the first step the screen is back,
    // also with nobody in view.
    for (const std::uint64_t t : taken_) {
        if (t != 0 && (screen_ == 0 || screen_ == taken_screen_)) return false;
    }
    for (const Fade& f : part_fade_) {
        if (f.Fading()) return false;
    }
    return true;
}

}  // namespace CoopNativeTags
