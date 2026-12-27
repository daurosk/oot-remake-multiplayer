// SPDX-License-Identifier: GPL-3.0-or-later
// The other players' hearts on the game's own HUD (coop_party_hud.h).
#include "coop_party_hud.h"
#include "coop_rogue_hud.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace CoopPartyHud {

namespace {

constexpr const char* kSay = "coop: party hud: ";
constexpr std::size_t kNameBytes = 64;                    // block+0: a name for one call
constexpr std::size_t kTextBytes = 200;                   // a line's text at most
constexpr std::size_t kLineBytes = sizeof(CoopNativeUi::Ref) + kTextBytes + 8;
// block+kNameBytes: per line kLabelTexts slots of kLineBytes {ref, text} (row 411)
constexpr std::size_t kLinesBytes = kLineBytes * (kSlots + 3) * kLabelTexts;
constexpr std::size_t kOutAt = kNameBytes + kLinesBytes;  // block+: the path lookup's layout out
constexpr std::size_t kNamesAt = kOutAt + 16;             // block+: the run-time gauges' names (32 bytes each)
constexpr std::size_t kLiveNamesAt = kNamesAt + 32 * kSlots;   // block+: their name lines' names (32 bytes each)
constexpr std::size_t kBlockBytes = kLiveNamesAt + 32 * kSlots;
constexpr std::size_t kMore = kSlots, kSelf = kSlots + 1;   // labels_ after the players' lines
constexpr std::size_t kFoeLine = kSlots + 2;                // then the enemy hearts' "xN" (Pa_CoopFoeName_0)
constexpr int kFoe = kSlots;                                // hearts_, gauges_, glows_: the enemy hearts' own set


template <typename T>
bool ReadValue(Game& game, std::uint64_t at, T& out) {
    return game.Read(at, &out, sizeof out);
}

std::string PaneName(const char* what, int slot, int index = -1) {
    char b[40];
    if (index < 0) std::snprintf(b, sizeof b, "Pa_Coop%s_%d", what, slot);
    else std::snprintf(b, sizeof b, "Pa_Coop%s_%d_%02d", what, slot, index);
    return b;
}

// The enemy hearts' set (party_hud.py foe_names): Pa_CoopFoeHeart_00..19, Pa_CoopFoeGauge_0.
std::string FoePaneName(const char* what, int index = -1) {
    char b[40];
    if (index < 0) std::snprintf(b, sizeof b, "Pa_CoopFoe%s_0", what);
    else std::snprintf(b, sizeof b, "Pa_CoopFoe%s_%02d", what, index);
    return b;
}

std::string LabelPart(std::size_t index) {
    return index < static_cast<std::size_t>(kSlots) ? PaneName("Name", static_cast<int>(index))
           : index == kMore                          ? std::string("Pa_CoopMore_0")
           : index == kFoeLine                       ? std::string("Pa_CoopFoeName_0")
                                                     : std::string("Pa_CoopSelf_0");
}

// As the game's pane mover (f_8022a3e0, coop_native_tags.cpp MovePane): x, y at +0x6c, then the layout is told.
bool MovePane(Game& game, std::uint64_t pane, const std::array<float, 2>& at) {
    std::uint32_t flags = 0;
    if (pane == 0 || !ReadValue(game, pane + addr::kPaneFlags, flags)) return false;
    if (!game.Write(pane + addr::kPaneXY, at.data(), sizeof(float) * 2)) return false;
    if ((flags & (1u << 20)) == 0) return true;
    std::uint32_t word[2] = {};
    if (!game.Read(pane, word, sizeof word)) return false;
    const std::uint32_t mark = word[1] & 0x40u;
    if ((mark & ~word[0]) != 0) {
        const std::uint32_t set = word[0] | mark;
        game.Write(pane, &set, sizeof set);
        game.Call(game.At(addr::kPaneMarkA), {pane, mark & ~word[0], 0, 0, 0});
    }
    return game.Call(game.At(addr::kPaneMarkB), {pane, 0, 0, 0, 0}).has_value();
}

}  // namespace

Plan PlanHearts(const std::vector<int>& quarters) {
    Plan p;
    p.hearts = static_cast<int>(std::min<std::size_t>(quarters.size(), kHearts));
    for (int i = 0; i < p.hearts; ++i) {
        const int q = std::clamp(quarters[static_cast<std::size_t>(i)], 0, 4);
        p.whole[static_cast<std::size_t>(i)] = q == 4 ? 2 : 1;   // (an empty heart under the part heart)
        if (q > 0 && q < 4 && p.part_at < 0) {
            p.part_at = i;
            p.part_quarters = q;
        }
    }
    return p;
}

float GaugeFrame(int quarters, std::int32_t last_frame) {
    if (last_frame <= 0) return 0.0f;
    const int q = std::clamp(quarters, 1, 4);
    return static_cast<float>(last_frame) * static_cast<float>(4 - q) / 4.0f;
}

float GlowGaugeFrame(int quarters, std::int32_t last_frame) {
    if (last_frame <= 0) return 0.0f;
    return static_cast<float>(last_frame) * static_cast<float>(std::clamp(quarters, 0, 4)) / 4.0f;
}

float EaseShown(float shown, int real, float frames) {
    const float r = static_cast<float>(real);
    if (shown <= r || frames <= 0.0f) return std::max(shown, r);
    const float t = 1.0f - std::pow(0.85f, frames);   // (0.15 = [0x3e408e4], 0x17e244-0x17e254)
    return std::max(shown + t * (r - shown) - frames * 0.001f, r);   // (0.001: [0x3c83768 + 4]; 0x17e260-0x17e298)
}

int ShownHeart(float life) {
    return life > 0.0f ? std::max(static_cast<int>(std::ceil(life / 4.0f)) - 1, 0) : 0;
}

float FillOf(float life, int heart) {
    return std::clamp((life - 4.0f * static_cast<float>(heart)) / 4.0f, 0.0f, 1.0f);
}

bool LowLife(int life, int max) {
    if (life <= 0 || max <= 0) return false;
    const int at = max <= 20 ? 4 : max <= 40 ? 6 : max <= 60 ? 8 : 11;
    return life <= at;
}

int GlowHeart(int was, int now, int hearts) {
    if (was < 0 || was == now || hearts <= 0) return -1;
    const int heart = now < was ? now / 4 : (now - 1) / 4;
    return std::clamp(heart, 0, std::min(hearts, kHearts) - 1);
}

float PlayedFrame(std::uint64_t ms, std::int32_t last, bool loop) {
    if (last <= 0) return 0.0f;
    const std::uint64_t f = ms * 30 / 1000;
    if (loop) return static_cast<float>(f % (static_cast<std::uint64_t>(last) + 1));
    return static_cast<float>(std::min<std::uint64_t>(f, static_cast<std::uint64_t>(last)));
}

std::array<float, 2> HeartAt(float top, int index) {
    const int i = std::clamp(index, 0, kHearts - 1);
    return {kFirstX + kStepX * static_cast<float>(i % kPerRow),
            top - kLabelHeight - kStepY * (static_cast<float>(i / kPerRow) + 0.5f)};
}

float BlockHeight(int hearts) {
    const int rows = std::clamp((hearts + kPerRow - 1) / kPerRow, 0, kHearts / kPerRow);
    return kLabelHeight + kStepY * static_cast<float>(rows) + kBlockGap;
}

float BarBlockHeight() { return kLabelHeight + kBarRow + kBarGap; }

std::array<float, 2> BarAt(float top) {
    return {kLabelLeft - kBarNudge - kBarBodyLeft * kBarScale, top - kLabelHeight - kBarRow / 2.0f};
}

float BarRight() { return kLabelLeft - kBarNudge + (kBarBodyRight - kBarBodyLeft) * kBarScale; }

float BarFrame(const std::vector<int>& quarters, std::int32_t last) {
    if (last <= 0) return 0.0f;
    const std::size_t hearts = std::min(quarters.size(), static_cast<std::size_t>(kHearts));
    if (hearts == 0) return static_cast<float>(last);
    int life = 0;
    for (std::size_t i = 0; i < hearts; ++i) life += std::clamp(quarters[i], 0, 4);
    return static_cast<float>(last) * (1.0f - static_cast<float>(life) / static_cast<float>(4 * hearts));
}

ParentFrame FrameFrom(const float m[12]) {
    ParentFrame f;
    const float sx = m[0], sy = m[4], tx = m[9], ty = m[10];
    const auto scale_ok = [](float s) { return std::isfinite(s) && s >= 0.25f && s <= 4.0f; };
    // (its origin is the picture's top-left corner: left of the canvas's middle and above it, on the canvas or past it)
    if (!scale_ok(sx) || !scale_ok(sy) || !std::isfinite(tx) || !std::isfinite(ty) || !(tx < 0.0f) || !(ty > 0.0f)) return f;
    f.left = tx, f.top = ty, f.scale_x = sx, f.scale_y = sy;
    return f;
}

float PictureHeight(const ParentFrame& f) {
    // (the picture's top is the parent's, or the canvas's 16:9 top if the parent sits lower: a HUD moved down by hand)
    return (f.top + std::max(f.top, kLayoutHeight / 2)) / f.scale_y;
}

float PictureWidth(const ParentFrame& f) {
    return -2.0f * f.left / f.scale_x;   // (the picture centred: its right edge as far right as its left one is left)
}

float TopFrom(std::optional<double> game_hud_bottom, bool own, const ParentFrame& frame) {
    const float own_line = own ? kLabelHeight + kBlockGap : 0.0f;
    if (!game_hud_bottom || !std::isfinite(*game_hud_bottom)) return kDefaultTop;
    // (the HUD's bottom on the canvas, y up from its middle, then in the parent's frame; row 326: before, the parent
    // was taken to sit at the canvas's 16:9 top, so on a narrower picture the blocks went up into the game's hearts)
    const float on_canvas = kLayoutHeight / 2 - static_cast<float>(*game_hud_bottom) * kLayoutHeight;
    const float bottom = (on_canvas - frame.top) / frame.scale_y;
    const float floor = -PictureHeight(frame);
    if (!(bottom < 0.0f) || !(bottom > floor)) return kDefaultTop;   // (not on the picture: not believable)
    // (never so low that our own line, one block of two rows and the "+N" line leave the picture; more blocks are
    // shown as they fit, BlocksThatFit)
    const float lowest = floor + kBlockGap + own_line + BlockHeight(kHearts) + kLabelHeight + kBlockGap;
    return std::max(bottom - kBlockGap, lowest);
}

float LabelRoom(const ParentFrame& frame) {
    return 0.3f * PictureWidth(frame);   // (kLabelRoom on the 16:9 picture)
}

std::string FitLabel(const std::string& text, float room_units) {
    const std::size_t room = static_cast<std::size_t>(room_units / kLabelEm * 100.0f);   // (CoopNativeUi::Width units)
    if (CoopNativeUi::Width(text) <= room) return text;
    const std::size_t dots = CoopNativeUi::Width("...");
    std::string out;
    std::size_t used = 0;
    for (std::size_t i = 0; i < text.size();) {
        std::size_t n = 1;   // (one whole UTF-8 letter)
        while (i + n < text.size() && (static_cast<unsigned char>(text[i + n]) & 0xc0) == 0x80) ++n;
        const std::size_t w = CoopNativeUi::Width(std::string_view(text).substr(i, n));
        if (used + w + dots > room) break;
        out.append(text, i, n);
        used += w;
        i += n;
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out + "...";
}

Backing BackingFor(float left, float right, float bottom, float top) {
    const float width = right - left, height = top - bottom + 2.0f * kBackPad;
    return {{(left + right) / 2.0f, (bottom + top) / 2.0f}, {width / kBackInnerX, height / kBackInnerY}};
}

bool SizePane(Game& game, std::uint64_t pane, const std::array<float, 2>& size) {
    if (pane == 0 || !game.Write(pane + CoopNativeUi::addr::kPaneSizeAt, size.data(), sizeof size)) return false;
    std::array<float, 2> back{-1.0f, -1.0f};
    return game.Call(game.At(addr::kPaneSizeDirty), {pane, 0, 0, 0, 0}) &&
           game.Read(pane + CoopNativeUi::addr::kPaneSizeAt, back.data(), sizeof back) && back == size;
}

bool ReadyBack(Game& game, std::uint64_t picture, std::uint64_t text) {
    return picture != 0 && text != 0 && game.Call(game.At(addr::kPaneShow), {text, 0, 0, 0, 0}) &&
           game.CallFloat(game.At(addr::kPaneAlpha), picture, 1.0f);
}

float LabelX(const std::string& fitted) {
    return kLabelLeft + static_cast<float>(CoopNativeUi::Width(fitted)) * kLabelEm / 200.0f;
}

std::string MoreText(std::size_t hidden) {
    return hidden > 0 ? "+" + std::to_string(hidden) : std::string();
}

std::size_t BlocksThatFit(float top, const std::vector<int>& hearts, std::size_t slots, const ParentFrame& frame) {
    std::vector<float> heights;
    for (const int h : hearts) heights.push_back(BlockHeight(h));
    return HeightsThatFit(top, heights, slots, frame);
}

std::size_t HeightsThatFit(float top, const std::vector<float>& heights, std::size_t slots, const ParentFrame& frame) {
    const float floor = -PictureHeight(frame) + kBlockGap;
    for (std::size_t n = std::min(heights.size(), slots);; --n) {
        float need = n < heights.size() ? kLabelHeight + kBlockGap : 0.0f;   // (the "+N" line)
        for (std::size_t i = 0; i < n; ++i) need += heights[i];
        if (top - need >= floor || n == 0) return n;
    }
}

std::uint64_t Hud::Name(Game& game, const std::string& text) {
    if (block_ == 0 || text.size() + 1 > kNameBytes || !game.Write(block_, text.c_str(), text.size() + 1)) return 0;
    return block_;
}

// The text pane at `path` ("Pa_CoopName_0/T_Text_00") of `layout`, found as the game's path text call finds each pane
// it sets: the path lookup (the last part's layout and the pane's name there), its pane table, the pane by that name.
// 0 when there is none (`why` says why).
std::uint64_t Hud::TextPane(Game& game, std::uint64_t layout, const std::string& path, std::string& why) {
    const std::uint64_t pane = PathPane(game, layout, path, why);
    if (pane == 0) return 0;
    std::uint32_t flags = 0;
    if (!ReadValue(game, pane + addr::kPaneFlags, flags) || ((flags >> 22) & 0xfu) != addr::kTextPaneKind) {
        return why = "not a text pane", 0;
    }
    return pane;
}

std::uint64_t Hud::PathPane(Game& game, std::uint64_t layout, const std::string& path, std::string& why) {
    const std::uint64_t n = Name(game, path);
    const std::uint64_t out = block_ + kOutAt, none = 0;
    if (n == 0 || !game.Write(out, &none, sizeof none)) return why = "path not written", 0;
    const auto name = game.Call(game.At(addr::kPathFind), {n, layout, out, 0, 0});
    std::uint64_t part = 0;
    if (!name || *name == 0 || !ReadValue(game, out, part) || part == 0) return why = "path not in the layout", 0;
    const auto table = game.Call(game.At(addr::kPaneTable), {part + 0x40, 0, 0, 0, 0});
    if (!table || *table == 0) return why = "no pane table", 0;
    const auto pane = game.Call(game.At(addr::kTablePane), {*table, *name, 0, 0, 0});
    if (!pane || *pane == 0) return why = "pane not found", 0;
    return *pane;
}

// The game's own line of text for the run-time name lines without the pack (addr::kBarePart): among the UI manager's
// running screens (as CoopNativeUi::ScreenByVtable walks them) the layout of the HUD's own layout type that has both
// kBarePart and kBareCheck (= MenuOverlay_00), and that part pane's part layout. 0 when there is none (`why` says).
std::uint64_t Hud::BarePart(Game& game, std::uint64_t hud_layout, std::string& why) {
    namespace ui = CoopNativeUi::addr;
    std::uint64_t type = 0, got = 0, manager = 0, screens = 0;
    std::uint32_t count = 0;
    if (CoopNativeUi::PlayUiDown()) return why = "a scene load runs or the title is up", 0;   // (nothing is live: ScreenLive)
    if (!ReadValue(game, hud_layout, type) || type == 0) return why = "the HUD's layout type not read", 0;
    if (!ReadValue(game, game.At(ui::kUiManagerGot), got) || got == 0 || !ReadValue(game, got, manager) || manager == 0 ||
        !ReadValue(game, manager + ui::kUiCount, count) || !ReadValue(game, manager + ui::kUiScreens, screens) ||
        screens == 0 || count > 512) {
        return why = "no screen list", 0;
    }
    const auto find = [&](std::uint64_t layout, const char* pane) -> std::uint64_t {
        const std::uint64_t n = Name(game, pane);
        const auto p = n == 0 ? std::nullopt : game.Call(game.At(ui::kPaneByName), {layout, n, 0, 0, 0});
        return p ? *p : 0;
    };
    for (std::uint32_t i = 0; i < count; ++i) {
        std::uint64_t screen = 0, layout = 0, t = 0, part = 0;
        if (!ReadValue(game, screens + i * 8ull, screen) || screen == 0 ||
            (layout = CoopNativeUi::ScreenLayout(game, screen)) == 0 || layout == hud_layout ||
            !ReadValue(game, layout, t) || t != type) {
            continue;   // (never hands the lookup a non-layout)
        }
        const std::uint64_t p = find(layout, addr::kBarePart);
        if (p == 0 || find(layout, addr::kBareCheck) == 0) continue;
        if (ReadValue(game, p + addr::kPartLayout, part) && part != 0) return part;
    }
    return why = "no " + std::string(addr::kBareScreen) + " " + addr::kBarePart + " among " + std::to_string(count) +
                 " running screens", 0;
}

bool Hud::Find(Game& game, std::uint64_t layout, std::vector<std::string>* log) {
    layout_ = layout;
    native_ = false;
    primed_ = 0, said_primed_ = false;   // (row 434)
    game_hearts_.clear();
    hearts_ = {};
    gauges_ = {};
    glows_ = {};
    labels_ = {};
    back_ = {}, foe_back_ = {};
    // Enemy hearts lit may still be: the same layout can come back after a load. Put out by the next Step, foe or not.
    foe_left_ = foe_left_ || foe_lit_;
    foe_looked_ = foe_found_ = foe_lit_ = false;   // (the enemy hearts' set: looked for at the first foe on this layout)
    bar_ = {};
    // The bars: looked for at the first player with Party health on Bar. bars_lit_ is kept: the screen is Resident, so a
    // bar lit when a load began comes through it lit, and Step puts it out when its player is gone.
    bars_looked_ = bars_found_ = false;
    for (auto& t : label_texts_) t.Leave(steps_, now_ms_);   // (row 411: the boxes found before may still be drawn)
    if (block_ == 0) {
        const auto block = game.Call(game.At(CoopNativeUi::addr::kMalloc), {kBlockBytes, 0, 0, 0, 0});
        if (!block || *block == 0) return false;
        block_ = *block;
    }
    const auto pane = [&](const std::string& name) -> std::uint64_t {
        if (ignore_pack_ && name.rfind("Pa_Coop", 0) == 0) return 0;   // (IgnorePack: a test's "no pack")
        const std::uint64_t n = Name(game, name);
        const auto p = n == 0 ? std::nullopt : game.Call(game.At(CoopNativeUi::addr::kPaneByName), {layout, n, 0, 0, 0});
        return p ? *p : 0;
    };
    const auto anim = [&](const std::string& path, std::int32_t* last = nullptr) -> std::uint64_t {
        const std::uint64_t n = Name(game, path);
        const auto a = n == 0 ? std::nullopt : game.Call(game.At(addr::kAnimFind), {layout, n, 0, 0, 0});
        if (!a || *a == 0) return 0;
        if (last != nullptr) {
            std::uint64_t player = 0;
            const auto l = ReadValue(game, *a + addr::kAnimPlayer, player) && player != 0
                               ? game.Call(game.At(addr::kAnimLastFrame), {player, 0, 0, 0, 0})
                               : std::nullopt;
            *last = l ? static_cast<std::int32_t>(static_cast<std::uint32_t>(*l)) : -1;
        }
        return *a;
    };
    // The run-time gauges' source: the game's own heart part and its parent (R2: no pack, or players past its slots).
    // The status screen gone a frame and back with the SAME layout: our clones still hang in it (each found by its own
    // name there), so they are kept; only a new layout drops them, else they would be made and attached again while the
    // old ones still show, and 0x820 bytes leak each time (review-b118 01:17 (1)).
    bool keep = layout == live_layout_;
    int kept = 0;
    for (int s = 0; s < kSlots && keep; ++s) {
        const Live& v = live_[static_cast<std::size_t>(s)];
        for (int k = 0; k < 2 && keep; ++k) {
            const std::uint64_t root = k == 0 ? v.root : v.name_root;
            if (root == 0) continue;
            char own[32];
            if (k == 0) std::snprintf(own, sizeof own, "Pa_CoopLive_%d", s);
            else std::snprintf(own, sizeof own, "Pa_CoopLiveName_%d", s);
            const std::uint64_t n = Name(game, own);
            const auto p = n == 0 ? std::nullopt : game.Call(game.At(CoopNativeUi::addr::kPaneByName), {layout, n, 0, 0, 0});
            keep = p && *p == root;
            kept += keep ? 1 : 0;
        }
    }
    if (log && layout == live_layout_ && kept > 0) {
        log->push_back(std::string(kSay) + (keep ? "the same layout again: " + std::to_string(kept) + " run-time part(s) kept"
                                                 : "the same layout address but our run-time parts are not in it: made again"));
    }
    if (!keep) Drop(game);
    gauge_part_ = parent_ = 0;
    source_at_ = {};
    if (const std::uint64_t src = pane("Pa_HeartGauge_00"); src != 0) {
        ReadValue(game, src + addr::kPartLayout, gauge_part_);
        game.Read(src + addr::kPaneXY, source_at_.data(), sizeof(float) * 2);
        parent_ = pane("N_ScaleL_00");
    }
    if (parent_ == 0) gauge_part_ = 0;
    if (gauge_part_ != 0) {   // (row 434 watch: the game's own new-heart effect, read only)
        std::string why;
        for (int i = 0; i < kHearts + 3; ++i) {
            char name[48];
            if (i < kHearts) std::snprintf(name, sizeof name, "Pa_HeartGauge_00/Pa_NoGauge_%02d", i);
            else if (i < kHearts + 2) std::snprintf(name, sizeof name, "Pa_HeartGauge_00/Pa_Gauge_%02d", i - kHearts);
            else std::snprintf(name, sizeof name, "Pa_HeartGauge_00/Pa_Born_00");
            if (const std::uint64_t p = PathPane(game, layout, name, why); p != 0) game_hearts_.emplace_back(name, p);
        }
        if (log) log->push_back(std::string(kSay) + "watch (row 434): " + std::to_string(game_hearts_.size()) +
                                " of the game's own heart parts under Pa_HeartGauge_00 found by path");
    }
    frame_pane_ = pane("N_ScaleL_00");   // (row 326: the frame our panes are placed in, clones or not)
    const bool could_clone = gauge_part_ != 0;
    if (!clones_) gauge_part_ = parent_ = 0;   // (run-time clones off: AllowRunTimeClones)
    live_layout_ = layout;
    if (log && ignore_pack_) log->push_back(std::string(kSay) + "test: the pack's panes are not looked for (no pack)");
    if (log) {
        log->push_back(std::string(kSay) +
                       (gauge_part_ != 0 ? "run-time gauges can be made (Pa_HeartGauge_00 under N_ScaleL_00)"
                        : !clones_ && could_clone
                            ? "run-time gauges are off (the game's part clone crashes outside a screen's own set-up): "
                              "players past the pack's slots go to \"+N\""
                            : "no run-time gauges (Pa_HeartGauge_00 or N_ScaleL_00 not found)"));
    }
    slots_ = 0;
    bool all = true;
    if (pane(PaneName("Heart", 0, 0)) == 0) {
        if (log) {
            log->push_back(std::string(kSay) + "the HUD has no hearts of ours (an older pack): " +
                           (gauge_part_ != 0 ? "every other player gets a run-time gauge"
                                             : "the other players' hearts are hidden (nothing drawn instead)"));
        }
        if (gauge_part_ == 0) return false;
        all = false;
    }
    // The slots the pack has, each complete (an older pack has fewer than kSlots: those are used, the rest go to "+N").
    for (int s = 0; s < kSlots && all; ++s) {
        if (s > 0 && pane(PaneName("Heart", s, 0)) == 0) break;   // (no more slots in this pack)
        for (int i = 0; i <= kHearts; ++i) {   // (the last: the slot's part heart)
            const bool part = i == kHearts;
            Pane& p = part ? gauges_[static_cast<std::size_t>(s)]
                           : hearts_[static_cast<std::size_t>(s)][static_cast<std::size_t>(i)];
            const std::string name = part ? PaneName("Gauge", s) : PaneName("Heart", s, i);
            p.pane = pane(name);
            p.base = anim(name + "/BaseState");
            p.heart = anim(name + "/HeartState");
            if (part) p.gauge = anim(name + "/HeartGauge", &p.gauge_last);
            if (part) p.glow_gauge = anim(name + "/GlowGauge", &p.glow_gauge_last);   // (not needed to show)
            // (glow and pinch: played when there; the hearts show without them)
            p.glow_state = anim(name + "/GlowState");
            p.glow = anim(name + "/Glow", &p.glow_last);
            p.pinch = anim(name + "/Pinch", &p.pinch_last);
            // (row 396: the owner's rc4 log, both heart layouts: DefenceBorn is there, IsDoubleDefense is not)
            p.defence = anim(name + "/DefenceBorn", &p.defence_last);
            all = all && p.pane != 0 && p.base != 0 && p.heart != 0 && (!part || p.gauge != 0);
        }
        labels_[static_cast<std::size_t>(s)].pane = pane(PaneName("Name", s));
        all = all && labels_[static_cast<std::size_t>(s)].pane != 0;
        if (all) slots_ = s + 1;
    }
    all = slots_ > 0;
    labels_[kMore].pane = pane(LabelPart(kMore));
    FindBack(game, back_, "Pa_CoopBack_0");
    labels_[kSelf].pane = pane(LabelPart(kSelf));   // (an older pack without it: no own line, the hearts still show)
    // The run-time slots' name lines, made as their hearts are: the pack's line of the game's text (PaEnemyLocation_00);
    // without the pack the game's own line of the same two text panes, the pause menu's category title (MenuOverlay_00's
    // Pa_Category_00 = PaMenuCategory_00, a Resident screen; its backing panes hidden on each clone). PlayerStatus_00
    // itself has no such part (its parts: hearts, magic, buttons, the stone). Neither: hearts only, the log says so.
    name_part_ = 0;
    name_bare_ = false;
    for (const Label& l : labels_) {
        if (name_part_ == 0 && l.pane != 0) ReadValue(game, l.pane + addr::kPartLayout, name_part_);
    }
    std::string name_from = "the pack's text part";
    if (name_part_ == 0 && parent_ != 0) {
        std::string why;
        name_part_ = BarePart(game, layout, why);
        name_bare_ = name_part_ != 0;
        name_from = name_bare_ ? "the game's " + std::string(addr::kBareScreen) + " " + addr::kBarePart : why;
    }
    if (parent_ == 0) name_part_ = 0;
    if (log && gauge_part_ != 0) {
        log->push_back(std::string(kSay) + (name_part_ != 0 ? "run-time name lines can be made (" + name_from + ")"
                                                            : "no run-time name lines (" + name_from + ")"));
    }
    // A kept layout: its run-time lines back in their slots (labels_ was just cleared).
    for (int s = slots_; s < kSlots && keep; ++s) {
        const Live& v = live_[static_cast<std::size_t>(s)];
        if (v.name_root == 0) continue;
        labels_[static_cast<std::size_t>(s)].pane = v.name_root;
        labels_[static_cast<std::size_t>(s)].boxes = v.name_boxes;
    }
    // Each line's two text panes, found once per layout; the run's log says for each one whether it was found.
    for (std::size_t i = 0; i < labels_.size(); ++i) {
        Label& l = labels_[i];
        if (i >= static_cast<std::size_t>(slots_) && i < static_cast<std::size_t>(kSlots)) continue;   // (not in this pack)
        if (i == kFoeLine) continue;   // (FindFoe's, at the first foe)
        for (std::size_t k = 0; k < l.boxes.size(); ++k) {
            const std::string path = LabelPart(i) + (k == 0 ? "/T_Text_00" : "/T_Text_01");
            std::string why = "no part";
            l.boxes[k] = l.pane == 0 ? 0 : TextPane(game, layout, path, why);
            if (log) log->push_back(std::string(kSay) + "text " + path + (l.boxes[k] != 0 ? ": found" : ": not found (" + why + ")"));
        }
    }
    if (log) {
        // What the screenshots are read against: every animation of the two heart layouts, and its last frame.
        // (row 396: only the ones each layout has, the owner's rc4 log: HeartGauge and GlowGauge are the part heart's
        // (PaHeartGaugeChildGauge_00) alone; a whole heart has none, so they are not asked of Pa_CoopHeart_*)
        for (const bool part : {false, true}) {
            for (const char* a : {"BaseState", "HeartState", "GlowState", "Glow", "Pinch", "HeartGauge", "GlowGauge",
                                  "HeartNoticeLoop", "DefenceBorn"}) {
                const std::string what = a;
                if (!part && (what == "HeartGauge" || what == "GlowGauge")) continue;
                std::int32_t last = -1;
                const std::string name = part ? PaneName("Gauge", 0) : PaneName("Heart", 0, 0);
                const bool found = anim(name + "/" + what, &last) != 0;
                log->push_back(std::string(kSay) + "anim " + name + "/" + what +
                               (found ? ": last frame " + std::to_string(last) : ": not found"));
            }
        }
        log->push_back(std::string(kSay) + (all ? "the game's HUD shows the other players' hearts (its own heart parts, " +
                                                      std::to_string(slots_) + " slots)"
                                                : "no complete slot of ours in the pack"));
    }
    native_ = all || gauge_part_ != 0;
    return native_;
}

void Hud::Drop(Game&) {
    live_ = {};   // (the old layout's: forgotten, see Live)
}

// One run-time gauge, made as the status screen makes its own, taken out of the animation list (it would show Link's
// life), its hearts placed in the game's two rows of ten and hidden until set. The log says what was made or why not.
bool Hud::MakeLive(Game& game, int slot, std::vector<std::string>* log) {
    Live& v = live_[static_cast<std::size_t>(slot)];
    if (v.tried) return v.gauge != 0;
    v.tried = true;
    const std::string who = "run-time gauge " + std::to_string(slot) + ": ";
    const auto say = [&](const std::string& what) {
        if (log) log->push_back(std::string(kSay) + who + what);
        return false;
    };
    const auto call = [&](std::uint64_t f, std::array<std::uint64_t, 5> x) -> std::uint64_t {
        const auto r = game.Call(game.At(f), x);
        return r ? *r : 0;
    };
    if (gauge_part_ == 0 || block_ == 0) return say("no source");
    // (its name kept in our block for the clone's life: the clone may keep the pointer)
    char name[32];
    std::snprintf(name, sizeof name, "Pa_CoopLive_%d", slot);
    const std::uint64_t name_at = block_ + kNamesAt + 32 * static_cast<std::uint64_t>(slot);
    if (!game.Write(name_at, name, std::strlen(name) + 1)) return say("name not written");
    v.obj = call(addr::kNew, {8, addr::kCloneBytes, 0, 0, 0});
    if (v.obj == 0) return say("no memory");
    if (!game.Call(game.At(addr::kClonePart), {v.obj, gauge_part_, name_at, 0, 0})) return v.obj = 0, say("clone failed");
    v.root = call(addr::kPaneTable, {v.obj + 0x40, 0, 0, 0, 0});
    std::uint64_t owner = 0;
    if (v.root == 0 || !ReadValue(game, parent_ + addr::kParentOwner, owner)) {
        return v.obj = v.root = 0, say("clone has no root pane");
    }
    // Each of the game's calls checked (review-b118 01:17 (2)): not attached -> not ours to find again or show; a gauge
    // not made or set up -> its children are garbage to the setters; not unlinked -> it would show Link's own life.
    if (!game.Call(game.At(addr::kAttach), {owner, v.root, parent_, 0, 0})) return v.obj = v.root = 0, say("attach failed");
    const auto hide = [&](const std::string& why) {
        game.Call(game.At(addr::kPaneShow), {v.root, 0, 0, 0, 0});
        return say(why + ": not shown");
    };
    const std::uint64_t gauge = call(addr::kNew, {8, addr::kGaugeBytes, 0, 0, 0});
    if (gauge == 0) return hide("no memory for the gauge");
    if (!game.Call(game.At(addr::kGaugeMake), {gauge, v.obj, 0, 0, 0})) return hide("gauge make failed");
    if (!game.Call(game.At(addr::kGaugeSetUp), {gauge, 0, 1, 0, 0})) return hide("gauge set-up failed");
    if (!game.Call(game.At(addr::kGaugeUnlink), {gauge, 0, 0, 0, 0})) return hide("gauge unlink failed");
    // Its children and their part panes in the clone (Pa_NoGauge_NN, Pa_Gauge_00/01), each checked before use: the
    // setters read their animations with no check of their own.
    int hearts = 0;
    for (int i = 0; i < kHearts; ++i) {
        std::uint64_t c = 0, base = 0;
        ReadValue(game, gauge + addr::kGaugeWhole + 8 * static_cast<std::uint64_t>(i), c);
        if (c != 0 && ReadValue(game, c + addr::kHeartBase, base) && base != 0) v.whole[static_cast<std::size_t>(i)] = c;
        std::snprintf(name, sizeof name, "Pa_NoGauge_%02d", i);
        const std::uint64_t n = Name(game, name);
        v.at[static_cast<std::size_t>(i)] = n == 0 ? 0 : call(addr::kTablePane, {v.root, n, 0, 0, 0});
        hearts += v.whole[static_cast<std::size_t>(i)] != 0 && v.at[static_cast<std::size_t>(i)] != 0;
    }
    std::uint64_t part = 0, base = 0, anim = 0, player = 0;
    ReadValue(game, gauge + addr::kGaugePart, part);
    if (part != 0 && ReadValue(game, part + addr::kHeartBase, base) && base != 0 &&
        ReadValue(game, part + addr::kHeartGauge, anim) && anim != 0) {
        v.part = part;
        if (ReadValue(game, anim + addr::kAnimPlayer, player) && player != 0) {
            const auto l = game.Call(game.At(addr::kAnimLastFrame), {player, 0, 0, 0, 0});
            v.gauge_last = l ? static_cast<std::int32_t>(static_cast<std::uint32_t>(*l)) : -1;
        }
    }
    for (const char* p : {"Pa_Gauge_00", "Pa_Gauge_01"}) {
        const std::uint64_t n = Name(game, p);
        (p[10] == '0' ? v.part_pane : v.part2_pane) = n == 0 ? 0 : call(addr::kTablePane, {v.root, n, 0, 0, 0});
    }
    if (hearts < kHearts || v.part == 0 || v.part_pane == 0) {
        // (kept out of sight: hearts half there would be worse than none)
        game.Call(game.At(addr::kPaneShow), {v.root, 0, 0, 0, 0});
        return say("made but incomplete (" + std::to_string(hearts) + " of 20 hearts, part heart " +
                   (v.part != 0 && v.part_pane != 0 ? "there" : "missing") + "): not shown");
    }
    v.gauge = gauge;
    const float scale[2] = {kScale, kScale};
    game.Write(v.root + addr::kPaneScale, scale, sizeof scale);
    // The game's own rows: one heart and one row apart (78, 61) from the first heart's place.
    std::array<float, 2> first{};
    game.Read(v.at[0] + addr::kPaneXY, first.data(), sizeof first);
    for (int i = 1; i < kHearts; ++i) {
        MovePane(game, v.at[static_cast<std::size_t>(i)],
                 {first[0] + 78.0f * static_cast<float>(i % kPerRow), first[1] - 61.0f * static_cast<float>(i / kPerRow)});
    }
    if (v.part2_pane != 0) game.Call(game.At(addr::kPaneShow), {v.part2_pane, 0, 0, 0, 0});
    // Row 379: the gauge's new-heart effect (Pa_Born_00: the game's gauge set-up, main+0xc004c4, hangs its Born
    // animation on it, gauge+0x730) is never ours to play: a copy's would show at the clone's place at its first frame.
    if (const std::uint64_t n = Name(game, "Pa_Born_00"); n != 0) {
        if (const std::uint64_t born = call(addr::kTablePane, {v.root, n, 0, 0, 0}); born != 0) {
            game.Call(game.At(addr::kPaneShow), {born, 0, 0, 0, 0});
        }
    }
    // (row 434: a fresh clone is visible and never calculated: hidden in the hook that made it, so it is never drawn
    // as it is; primed at alpha 0 the first time it is lit, Light)
    game.Call(game.At(addr::kPaneShow), {v.root, 0, 0, 0, 0});
    v.lit = Lit{0, 0};
    MakeLiveName(game, slot, log);
    if (log) {
        char b[160];
        std::snprintf(b, sizeof b, "made (clone %#llx, root %#llx, gauge %#llx, first heart at %.0f, %.0f, part heart last frame %d)",
                      static_cast<unsigned long long>(v.obj), static_cast<unsigned long long>(v.root),
                      static_cast<unsigned long long>(gauge), first[0], first[1], v.gauge_last);
        say(b);
    }
    return true;
}

// A run-time slot's name line: the pack's text part cloned as the gauge is, under N_ScaleL_00, its two text panes
// found in the clone; then it is the slot's line (labels_), set, placed and hidden as the pack's own lines. No pack (or
// the clone fails): no line, the hearts still show; the log says which.
void Hud::MakeLiveName(Game& game, int slot, std::vector<std::string>* log) {
    if (name_part_ == 0 || block_ == 0) return;
    Label& l = labels_[static_cast<std::size_t>(slot)];
    const auto say = [&](const std::string& what) {
        if (log) log->push_back(std::string(kSay) + "run-time name line " + std::to_string(slot) + ": " + what);
    };
    const auto call = [&](std::uint64_t f, std::array<std::uint64_t, 5> x) -> std::uint64_t {
        const auto r = game.Call(game.At(f), x);
        return r ? *r : 0;
    };
    char name[32];
    std::snprintf(name, sizeof name, "Pa_CoopLiveName_%d", slot);
    const std::uint64_t name_at = block_ + kLiveNamesAt + 32 * static_cast<std::uint64_t>(slot);
    if (!game.Write(name_at, name, std::strlen(name) + 1)) return say("name not written");
    const std::uint64_t obj = call(addr::kNew, {8, addr::kCloneBytes, 0, 0, 0});
    if (obj == 0) return say("no memory");
    if (!game.Call(game.At(addr::kClonePart), {obj, name_part_, name_at, 0, 0})) return say("clone failed");
    const std::uint64_t root = call(addr::kPaneTable, {obj + 0x40, 0, 0, 0, 0});
    std::uint64_t owner = 0;
    if (root == 0 || !ReadValue(game, parent_ + addr::kParentOwner, owner)) return say("clone has no root pane");
    if (!game.Call(game.At(addr::kAttach), {owner, root, parent_, 0, 0})) return say("attach failed");
    game.Call(game.At(addr::kPaneShow), {root, 0, 0, 0, 0});
    live_[static_cast<std::size_t>(slot)].name_root = root;   // (attached: found again on a kept layout)
    if (name_bare_) {
        // The game's category title without its backing (addr::kBareHide), as the pack's line: text only.
        int hidden = 0;
        for (const char* h : addr::kBareHide) {
            const std::uint64_t n = Name(game, h);
            const std::uint64_t p = n == 0 ? 0 : call(addr::kTablePane, {root, n, 0, 0, 0});
            hidden += p != 0 && game.Call(game.At(addr::kPaneShow), {p, 0, 0, 0, 0}).has_value();
        }
        if (log) say(std::string("game's ") + addr::kBarePart + ": " + std::to_string(hidden) + " of 4 backing panes hidden");
    }
    int found = 0;
    for (std::size_t k = 0; k < l.boxes.size(); ++k) {
        const std::uint64_t n = Name(game, k == 0 ? "T_Text_00" : "T_Text_01");
        const std::uint64_t box = n == 0 ? 0 : call(addr::kTablePane, {root, n, 0, 0, 0});
        std::uint32_t flags = 0;
        const bool text = box != 0 && ReadValue(game, box + addr::kPaneFlags, flags) &&
                          ((flags >> 22) & 0xfu) == addr::kTextPaneKind;
        l.boxes[k] = text ? box : 0;
        found += text;
    }
    if (found == 0) return say("made but no text pane in it: not shown");
    live_[static_cast<std::size_t>(slot)].name_boxes = l.boxes;
    const float scale[2] = {kScale, kScale};   // (party_hud.py LABEL_SCALE, as the pack's lines)
    game.Write(root + addr::kPaneScale, scale, sizeof scale);
    l.pane = root;
    l.lit = Lit{0, 0};   // (hidden above; primed when first lit, row 434)
    char b[96];
    std::snprintf(b, sizeof b, "made (clone %#llx, root %#llx, %d text pane(s))", static_cast<unsigned long long>(obj),
                  static_cast<unsigned long long>(root), found);
    say(b);
}

void Hud::HideLive(Game& game, Live& v) {
    if (v.root == 0) return;
    Light(game, v.root, v.lit, v.alpha, 0.0f);
}

// A run-time gauge set as the game sets its own: each whole heart (none past the player's), the part heart moved onto
// the heart partly filled; the whole gauge placed as the pack's copies are (HeartAt), dimmed on its root.
void Hud::StepLive(Game& game, int slot, const Plan& plan, float top, float alpha) {
    Live& v = live_[static_cast<std::size_t>(slot)];
    if (v.gauge == 0) return;
    std::array<float, 2> first{};
    game.Read(v.at[0] + addr::kPaneXY, first.data(), sizeof first);
    const std::array<float, 2> want = HeartAt(top, 0);
    const std::array<float, 2> root = {want[0] - kScale * first[0], want[1] - kScale * first[1]};
    if (!v.placed || v.root_at != root) {
        if (MovePane(game, v.root, root)) v.placed = true, v.root_at = root;
    }
    for (int i = 0; i < kHearts; ++i) {
        const int state = i < plan.hearts ? plan.whole[static_cast<std::size_t>(i)] : 0;
        int& had = v.state[static_cast<std::size_t>(i)];
        if (had != state + 1 && game.Call(game.At(addr::kHeartSet), {v.whole[static_cast<std::size_t>(i)],
                                                                     static_cast<std::uint64_t>(state), 0, 0, 0})) {
            had = state + 1;   // (0: not set yet)
        }
    }
    const bool part = plan.part_at >= 0;
    if (part) {
        if (v.part_on != plan.part_at) {
            std::array<float, 2> at{};
            game.Read(v.at[static_cast<std::size_t>(plan.part_at)] + addr::kPaneXY, at.data(), sizeof at);
            if (MovePane(game, v.part_pane, at)) v.part_on = plan.part_at;
        }
        const int frame = static_cast<int>(GaugeFrame(plan.part_quarters, v.gauge_last));
        if (v.part_frame != frame) {
            const bool a = game.Call(game.At(addr::kHeartSet), {v.part, 2, 0, 0, 0}).has_value();
            const bool b = game.Call(game.At(addr::kGaugeFrame), {v.part, static_cast<std::uint64_t>(frame), 0, 0, 0}).has_value();
            if (a && b) v.part_frame = frame;
        }
    }
    Light(game, v.part_pane, v.part_lit, v.part_alpha, part ? 1.0f : 0.0f);
    Light(game, v.root, v.lit, v.alpha, alpha);
}

// Row 434: lit and put out by own alpha alone; never made visible while lit, never hidden (see Lit). An older pack's
// hidden pane is primed (own alpha 0, then visible) the first time it is to be lit, and lit from the next step: the
// game calculates it in between, so its first lit frame is in place.
void Hud::Light(Game& game, std::uint64_t pane, Lit& lit, float& alpha, float want) {
    if (pane == 0) return;   // (0: a slot an older pack does not have)
    if (lit.vis < 0) {
        std::uint32_t flags = 0;
        if (!ReadValue(game, pane + addr::kPaneFlags, flags)) return;
        lit.vis = (flags & 1u) != 0 ? 1 : 0;
    }
    if (lit.vis == 2 && steps_ > lit.primed) lit.vis = 1;
    if (want > 0.0f && lit.vis == 1) {
        Alpha(game, pane, alpha, want);
        return;
    }
    Alpha(game, pane, alpha, 0.0f);   // (out, or not calculated yet)
    if (want > 0.0f && lit.vis == 0 && alpha == 0.0f &&
        game.Call(game.At(addr::kPaneShow), {pane, 1, 0, 0, 0})) {   // (its own alpha 0 first: drawn as nothing)
        lit.vis = 2, lit.primed = steps_, ++primed_;
    }
}

void Hud::Hide(Game& game, Pane& p) { Light(game, p.pane, p.lit, p.alpha, 0.0f); }

void Hud::Hide(Game& game, Label& l) { Light(game, l.pane, l.lit, l.alpha, 0.0f); }

void Hud::StopAt(Game& game, std::uint64_t anim, float& had, float frame) {
    if (anim == 0 || had == frame) return;
    if (game.CallFloat(game.At(addr::kAnimStopAt), anim, frame)) had = frame;
}

// The rise glow (GlowState 3 = main+0x33bc830's, which the game uses for the item heal preview only; ours plays Glow
// with it; ended as f_833dc8f0, GlowState 0), the hit look (`hit`: GlowState 1, Glow stopped at 0, as 0x2d5eb0 from the
// draw while the shown life is above the real one) and the pinch (Pinch played round while life is low), set frame by
// frame: no game object plays our copies.
// Double defence: DefenceBorn (the heart's white rim coming) held at its end with it, at 0 without (the game's heart
// layouts have no IsDoubleDefense: row 396, the owner's rc4 log).
void Hud::Effects(Game& game, Pane& p, bool glowing, std::uint64_t glow_ms, bool pinch, std::uint64_t now_ms,
                  bool defence, bool hit) {
    StopAt(game, p.defence, p.defence_at,
           defence ? static_cast<float>(std::max<std::int32_t>(p.defence_last, 0)) : 0.0f);
    if (p.glow != 0 && p.glow_state != 0) {
        StopAt(game, p.glow_state, p.glow_state_at, hit ? kHitGlowState : glowing ? kGlowState : 0.0f);
        StopAt(game, p.glow, p.glow_at, !hit && glowing ? PlayedFrame(glow_ms, p.glow_last, false) : 0.0f);
    }
    StopAt(game, p.pinch, p.pinch_at, pinch ? PlayedFrame(now_ms, p.pinch_last, true) : 0.0f);
}

void Hud::Alpha(Game& game, std::uint64_t pane, float& had, float alpha) {
    if (pane == 0 || had == alpha) return;
    if (game.CallFloat(game.At(addr::kPaneAlpha), pane, alpha)) had = alpha;
}

void Hud::Set(Game& game, Pane& p, int state, float frame, const std::array<float, 2>& at, float alpha) {
    if (!p.placed || p.at != at) {
        if (MovePane(game, p.pane, at)) p.placed = true, p.at = at;
    }
    if (p.state != state) {   // as f_833dca10: BaseState, then HeartState
        const bool a = game.CallFloat(game.At(addr::kAnimStopAt), p.base, state == 0 ? 0.0f : 1.0f).has_value();
        const bool b = game.CallFloat(game.At(addr::kAnimStopAt), p.heart, state == 2 ? 1.0f : 0.0f).has_value();
        if (a && b) p.state = state;
    }
    if (p.gauge != 0 && p.frame != frame) {   // as f_833dcb60
        if (game.CallFloat(game.At(addr::kAnimStopAt), p.gauge, frame)) p.frame = frame;
    }
    Light(game, p.pane, p.lit, p.alpha, alpha);   // (row 434: placed, set and lit together at the next calc)
}

void Hud::SetLabel(Game& game, std::size_t index, const std::string& line, float y, float alpha,
                   std::vector<std::string>* log, std::optional<float> centre) {
    Label& l = labels_[index];
    if (l.pane == 0) return;
    // Fitted each frame (cheap: one Width unless cut), so a font measured after the line was first set counts too.
    const std::string text = FitLabel(line, LabelRoom(frame_));
    if (!centre) {   // (a centred line, the foe's, is not in the tags' keep-out box: covered() unchanged)
        cover_right_ = std::max(cover_right_, kLabelLeft + static_cast<float>(CoopNativeUi::Width(text)) * kLabelEm / 100.0f);
    }
    const std::array<float, 2> at{centre ? *centre : LabelX(text), y};
    if (!l.placed || l.at != at) {
        if (MovePane(game, l.pane, at)) l.placed = true, l.at = at;
    }
    const auto free = !l.has_text || l.text != text ? label_texts_[index].Free(steps_, now_ms_) : std::nullopt;
    if (free) {   // (none free: the old text a step longer)
        // The line's text in its own place, kept while it shows (a text box keeps the pointer, not a copy), set on the
        // part's two text panes as the game's path text call sets each pane: {text, bytes, the pane's own attributes}.
        // Row 411: in one of the line's slots the boxes have not shown for a while (was: one slot rewritten in place
        // under the boxes, a mark coming and going read half written).
        const std::string clean = CoopNativeUi::Clean(text, kTextBytes);
        const std::uint64_t ref = block_ + kNameBytes + kLineBytes * (index * kLabelTexts + *free);
        CoopNativeUi::Ref r;
        r.text = ref + sizeof r;
        r.bytes = static_cast<std::uint32_t>(clean.size());
        std::string why = l.boxes[0] == 0 && l.boxes[1] == 0 ? "no text pane found" : "";
        int set = 0;
        if (why.empty() && !game.Write(r.text, clean.c_str(), clean.size() + 1)) why = "text not written";
        for (const std::uint64_t box : l.boxes) {
            if (!why.empty() || box == 0) continue;
            std::uint64_t attrs = 0;
            ReadValue(game, box + addr::kPaneMsgAttrs, attrs);
            r.end = static_cast<std::int64_t>(attrs);
            if (!game.Write(ref, &r, sizeof r)) why = "reference not written";
            else if (!game.Call(game.At(addr::kPaneSetMsg), {box, ref, 0, 0, 0})) why = "the game's set failed";
            else ++set;
        }
        if (set > 0) label_texts_[index].Shows(*free, steps_, now_ms_);   // (a box shows it: never written under it)
        if (why.empty() && set > 0) l.text = text, l.has_text = true, l.drawn_frames = 0, l.said_width = false;
        if (log && !l.said_set) {
            l.said_set = true;
            log->push_back(std::string(kSay) + "text " + LabelPart(index) +
                           (why.empty() ? ": set on " + std::to_string(set) + " text pane(s): \"" + clean + "\""
                                        : ": not set (" + why + ")"));
        }
    }
    // Once per layout: the width the game keeps for the text (+0x13c), with the pane's whole kept box (+0x134 ..
    // +0x140) of both text panes. Row 429: on these left-aligned panes +0x13c stays 0 although the shots show the
    // text drawn (it is filled for centred text only, as far as the logs show), so a 0 is said as "no width kept",
    // never "not drawn"; the box words are there to find where the game keeps a left-aligned text's width.
    if (log && l.has_text && !l.said_width && l.boxes[0] != 0 && ++l.drawn_frames >= 2) {
        float drawn = 0.0f;
        ReadValue(game, l.boxes[0] + addr::kPaneTextWidth, drawn);
        if (drawn > 0.0f || l.drawn_frames >= 60) {
            l.said_width = true;
            std::string boxes;
            for (std::size_t k = 0; k < l.boxes.size(); ++k) {
                if (l.boxes[k] == 0) continue;
                std::array<float, 4> kept{};   // +0x134 +0x138 +0x13c +0x140
                for (std::size_t w = 0; w < kept.size(); ++w) {
                    ReadValue(game, l.boxes[k] + addr::kPaneTextBox + 4 * w, kept[w]);
                }
                char line[160];
                std::snprintf(line, sizeof line, "%s T_Text_0%zu kept %.1f %.1f %.1f %.1f", boxes.empty() ? "" : ";", k,
                              static_cast<double>(kept[0]), static_cast<double>(kept[1]), static_cast<double>(kept[2]),
                              static_cast<double>(kept[3]));
                boxes += line;
            }
            log->push_back(std::string(kSay) + "text " + LabelPart(index) +
                           (drawn > 0.0f ? " drawn " + std::to_string(static_cast<int>(drawn)) + " wide"
                                         : std::string(" has no width kept by the game (+0x13c 0: left-aligned text?)")) +
                           " (box +0x134..+0x140:" + boxes + ")");
        }
    }
    Light(game, l.pane, l.lit, l.alpha, alpha);
}

void Hud::CoverHearts(int hearts) {
    if (hearts > 0) cover_right_ = std::max(cover_right_, HeartAt(0.0f, std::min(hearts, kPerRow) - 1)[0] + kStepX / 2.0f);
}

// A block's hearts (whole hearts, part heart, the glow and a hit's ease) in pack slot `s`, `top` its top edge and its
// hearts `dx` right of a player block's (the foe: centred, design-enemy-health-display phase 1). `who` keys the glow
// (another one in the slot: none of the last one's state). Its hearts shown.
int Hud::ShowHearts(Game& game, int s, const std::vector<int>& quarters, const std::string& who, float top, float dx,
                    float alpha, bool defence, std::uint64_t now_ms, std::vector<std::string>* log) {
    auto& hearts = hearts_[static_cast<std::size_t>(s)];
    Pane& gauge = gauges_[static_cast<std::size_t>(s)];
    Glow& glow = glows_[static_cast<std::size_t>(s)];
    const auto at = [&](int i) {
        auto p = HeartAt(top, i);
        p[0] += dx;
        return p;
    };
    const Plan plan = PlanHearts(quarters);
    int life = 0;
    for (int i = 0; i < plan.hearts; ++i) life += std::clamp(quarters[static_cast<std::size_t>(i)], 0, 4);
    if (glow.who != who) glow = Glow{}, glow.who = who;   // (another player in the slot: none of the last one's state)
    if (glow.life >= 0 && life < glow.life) {
        // A drop, as the game's step (reports/hearts-fable-2.md section 3): the shown life := the OLD life (w21 at
        // main+0x17e38c is [gauge+0x754] read at 0x17de60, before 0x17e37c stores the new life there; so a second
        // hit restarts from the life before it, not from the shown one), held 30 frames, then eased. No glow on a
        // drop: the game's GlowState 3 (and its whole hearts' 0x33bcb60/0x33bcb70) is the heal preview's only.
        glow.shown = static_cast<float>(glow.life);
        glow.hold_until = glow.eased_at = now_ms + kHitHoldMs;
        glow.heart = -1;
    } else if (const int h = GlowHeart(glow.life, life, plan.hearts); h >= 0) {   // a rise: glows as before
        glow.heart = h, glow.since = now_ms;
        glow.shown = -1.0f;
    }
    glow.life = life;
    if (glow.shown >= 0.0f && now_ms > glow.eased_at) {   // (after the hold: eased by the time gone, in frames)
        glow.shown = EaseShown(glow.shown, life, static_cast<float>(now_ms - glow.eased_at) * 30.0f / 1000.0f);
        glow.eased_at = now_ms;
    }
    if (glow.shown >= 0.0f && glow.shown <= static_cast<float>(life)) glow.shown = -1.0f;   // (reached: at rest)
    // (rca-review-fable 03:11: one gauge pane a row. When the real life's part heart is in an EARLIER heart than the
    // shown life's, the game draws it with its second part heart (0x2d792c-0x2d7a14), which ours does not copy: the
    // hit look would leave that heart drawn empty by its whole-heart pane for the hold and ease. Until the second part
    // heart is copied, such a drop goes straight to rest.)
    if (glow.shown >= 0.0f && plan.part_at >= 0 &&
        std::min(ShownHeart(glow.shown), plan.hearts - 1) != plan.part_at) {
        glow.shown = -1.0f;
    }
    const bool hit = glow.shown >= 0.0f;
    const std::uint64_t glow_ms = now_ms - glow.since;
    const std::int32_t glow_last = hearts[0].glow_last;
    const std::uint64_t glow_for = glow_last > 0 ? static_cast<std::uint64_t>(glow_last) * 1000 / 30 + 1 : kGlowMs;
    if (glow.heart >= 0 && glow_ms > glow_for) glow.heart = -1;
    const bool pinch = LowLife(life, plan.hearts * 4);
    for (int i = 0; i < kHearts; ++i) {
        Pane& p = hearts[static_cast<std::size_t>(i)];
        if (i < plan.hearts) {
            const int state = plan.whole[static_cast<std::size_t>(i)];
            Set(game, p, state, 0.0f, at(i), alpha);
            Effects(game, p, glow.heart == i && plan.part_at != i, glow_ms, pinch && state == 2, now_ms,
                    defence);
        } else {
            Hide(game, p);
        }
    }
    // The part heart: at rest on the real life's part heart; after a drop on the shown life's heart, which is the real
    // part heart's or the real life has none (above; the whole hearts keep their state from the real life).
    const int part_at = hit ? std::min(ShownHeart(glow.shown), plan.hearts - 1) : plan.part_at;
    if (part_at >= 0) {
        const float frame = hit ? std::round(static_cast<float>(std::max(gauge.gauge_last, 0)) *
                                              (1.0f - FillOf(glow.shown, part_at)))
                                : GaugeFrame(plan.part_quarters, gauge.gauge_last);
        // GlowGauge always at the REAL life's fraction in that heart (0x2d785c-0x2d78a0; at rest 0x1011760)
        const float glow_frame = hit ? std::round(static_cast<float>(std::max(gauge.glow_gauge_last, 0)) *
                                                   FillOf(static_cast<float>(life), part_at))
                                     : GlowGaugeFrame(plan.part_quarters, gauge.glow_gauge_last);
        const float glow_state = hit ? kHitGlowState : glow.heart == part_at ? kGlowState : 0.0f;
        if (log) {   // (once a change: what the next shot of this row is read against; a hit's ease once, not each frame)
            char said[260];
            if (hit) {
                std::snprintf(said, sizeof said, "%s's part heart: hit, life %d shown from %.2f (%s) on heart %d: HeartGauge "
                              "frame %.0f of %d, GlowGauge %.0f of %d, GlowState %.0f",
                              who.c_str(), life, static_cast<double>(glow.shown), now_ms < glow.hold_until ? "held" : "easing",
                              part_at + 1, static_cast<double>(frame), gauge.gauge_last, static_cast<double>(glow_frame),
                              gauge.glow_gauge_last, static_cast<double>(glow_state));
            } else {
                std::snprintf(said, sizeof said, "%s's part heart: heart %d, %d of 4 quarters (life %d): HeartGauge frame %.0f "
                              "of %d, GlowGauge %.0f of %d, GlowState %.0f",
                              who.c_str(), part_at + 1, plan.part_quarters, life, static_cast<double>(frame), gauge.gauge_last,
                              static_cast<double>(glow_frame), gauge.glow_gauge_last, static_cast<double>(glow_state));
            }
            const std::string key = hit ? std::string(said).substr(0, std::string(said).find(" shown from")) +
                                              (now_ms < glow.hold_until ? " held" : " easing")
                                        : std::string(said);
            if (glow.said != key) glow.said = key, log->push_back(std::string(kSay) + said);
        }
        Set(game, gauge, 2, frame, at(part_at), alpha);
        StopAt(game, gauge.glow_gauge, gauge.glow_gauge_at, glow_frame);
        Effects(game, gauge, glow.heart == part_at, glow_ms, pinch, now_ms, defence, hit);
    } else {
        Hide(game, gauge);
    }
    return plan.hearts;
}

std::string FoeText(int per, const std::string& elite) {
    const std::string times = per > 1 ? "x" + std::to_string(per) : std::string();
    if (elite.empty() || times.empty()) return elite.empty() ? times : elite;
    return elite + " " + times;
}

float FoeTop() { return kFoeRowY + kLabelHeight + kStepY / 2.0f; }

float FoeLeft(int hearts, const ParentFrame& frame) {
    const float row = kStepX * static_cast<float>(std::clamp(hearts, 1, kPerRow));
    return std::max(PictureWidth(frame) / 2.0f - row / 2.0f, kFoeClearX);
}

// The game's TraceGauge part for the pane `name` on the list of `layout`'s screen (as CoopRogueHud::Bar::FindGauge), 0 none.
static std::uint64_t TraceGauge(Game& game, std::uint64_t layout, const std::string& name) {
    namespace rogue = CoopRogueHud::addr;
    std::uint64_t screen = 0, link = 0;
    if (layout == 0 || !ReadValue(game, layout + rogue::kLayoutScreen, screen) || screen == 0) return 0;
    const std::uint64_t head = screen + rogue::kScreenParts, vtable = game.At(rogue::kTraceGaugeVtable);
    if (!ReadValue(game, head + 8, link)) return 0;
    for (int i = 0; link != 0 && link != head && i < rogue::kMaxParts; ++i) {
        const std::uint64_t part = link - rogue::kPartLink;
        std::uint64_t kind = 0, at = 0;
        std::string text(name.size() + 1, '?');
        if (ReadValue(game, part, kind) && kind == vtable && ReadValue(game, part + rogue::kPartName, at) && at != 0 &&
            game.Read(at, text.data(), text.size()) && text.back() == '\0' && text.compare(0, name.size(), name) == 0) {
            return part;
        }
        if (!ReadValue(game, link + 8, link)) return 0;
    }
    return 0;
}

// The bars of every slot of this pack, looked for once a layout, at the first player with Party health on Bar. The fill
// is an animation the game makes in code: by path first, then from the part's TraceGauge (coop_rogue_hud.h).
bool Hud::FindBars(Game& game, std::vector<std::string>* log) {
    namespace rogue = CoopRogueHud::addr;
    bars_looked_ = true;
    std::string why;
    const auto last = [&](std::uint64_t anim) -> std::int32_t {
        std::uint64_t player = 0;
        if (anim == 0 || !ReadValue(game, anim + addr::kAnimPlayer, player) || player == 0) return 0;
        const auto l = game.Call(game.At(addr::kAnimLastFrame), {player, 0, 0, 0, 0});
        return l ? static_cast<std::int32_t>(static_cast<std::uint32_t>(*l)) : 0;
    };
    const auto find = [&](std::uintptr_t how, const std::string& path) -> std::uint64_t {
        const std::uint64_t n = Name(game, path);
        const auto a = n == 0 ? std::nullopt : game.Call(game.At(how), {layout_, n, 0, 0, 0});
        return a ? *a : 0;
    };
    if (slots_ <= 0) why = "no player slots in this pack";
    for (int s = 0; s < slots_ && why.empty(); ++s) {
        Bar& bar = bar_[static_cast<std::size_t>(s)];
        const std::string name = PaneName("Bar", s);
        bar.pane = find(CoopNativeUi::addr::kPaneByName, name);
        if (bar.pane == 0) {
            why = "the HUD has no health bars (Pa_CoopBar_*: an older pack)";
            break;
        }
        bar.fill = find(addr::kAnimFind, name + "/" + CoopRogueHud::kBarFill);
        bar.trace = find(addr::kAnimFind, name + "/" + CoopRogueHud::kBarTrace);
        if (bar.fill == 0) {
            std::uint64_t gauge = TraceGauge(game, layout_, name);
            if (gauge == 0) {   // (a part's own layout may have its own screen)
                std::uint64_t part = 0;
                const std::uint64_t out = block_ + kOutAt, path = Name(game, name + "/" + CoopRogueHud::kBarFill);
                if (path != 0 && game.Write(out, &part, sizeof part) &&
                    game.Call(game.At(rogue::kPathFind), {path, layout_, out, 0, 0}) && ReadValue(game, out, part) &&
                    part != layout_) {
                    gauge = TraceGauge(game, part, name);
                }
            }
            if (gauge != 0) {
                ReadValue(game, gauge + rogue::kGaugeFill, bar.fill);
                ReadValue(game, gauge + rogue::kGaugeTrace, bar.trace);
            }
        }
        bar.max = find(addr::kAnimFind, name + "/" + CoopRogueHud::kBarMax);
        bar.fill_last = last(bar.fill);
        bar.trace_last = last(bar.trace);
        bar.max_last = last(bar.max);
        if (bar.trace_last <= 0) bar.trace = 0;
        if (bar.max_last <= 0) bar.max = 0;
        if (bar.fill_last <= 0) why = "no fill animation in " + name;
    }
    bars_found_ = why.empty();
    if (!bars_found_) bar_ = {};
    if (log) {
        log->push_back(std::string(kSay) + (bars_found_ ? "the players' health bars found (Pa_CoopBar_*: the game's magic gauge)"
                                                        : why + ": the hearts stay"));
    }
    return bars_found_;
}

void Hud::ShowBar(Game& game, Bar& bar, const std::vector<int>& quarters, float top, float alpha) {
    const std::array<float, 2> at = BarAt(top);
    if ((!bar.placed || bar.at != at) && MovePane(game, bar.pane, at)) {
        bar.placed = true;
        bar.at = at;
    }
    StopAt(game, bar.max, bar.max_at, static_cast<float>(bar.max_last));
    StopAt(game, bar.fill, bar.fill_at, BarFrame(quarters, bar.fill_last));
    StopAt(game, bar.trace, bar.trace_at, BarFrame(quarters, bar.trace_last));
    if (bar.placed && bar.fill_at >= 0.0f) Light(game, bar.pane, bar.lit, bar.alpha, alpha);
}

void Hud::HideBar(Game& game, Bar& bar) {
    // (no bar lit yet: the pack's alpha 0 as it is; else a pane found again, alpha -1, is written once whatever it had)
    if (bar.alpha > 0.0f || bars_lit_) Light(game, bar.pane, bar.lit, bar.alpha, 0.0f);
}

// design-enemy-health-display phase 3: the enemy hearts' own set of the pack (party_hud.py foe_names), looked for once
// a layout, at the first foe (no foe: never looked for, no call). The same parts and animations a player slot's needs.
bool Hud::FindFoe(Game& game, std::vector<std::string>* log) {
    foe_looked_ = true;
    const auto pane = [&](const std::string& name) -> std::uint64_t {
        if (ignore_pack_) return 0;   // (IgnorePack: a test's "no pack")
        const std::uint64_t n = Name(game, name);
        const auto p = n == 0 ? std::nullopt : game.Call(game.At(CoopNativeUi::addr::kPaneByName), {layout_, n, 0, 0, 0});
        return p ? *p : 0;
    };
    const auto anim = [&](const std::string& path, std::int32_t* last = nullptr) -> std::uint64_t {
        const std::uint64_t n = Name(game, path);
        const auto a = n == 0 ? std::nullopt : game.Call(game.At(addr::kAnimFind), {layout_, n, 0, 0, 0});
        if (!a || *a == 0) return 0;
        if (last != nullptr) {
            std::uint64_t player = 0;
            const auto l = ReadValue(game, *a + addr::kAnimPlayer, player) && player != 0
                               ? game.Call(game.At(addr::kAnimLastFrame), {player, 0, 0, 0, 0})
                               : std::nullopt;
            *last = l ? static_cast<std::int32_t>(static_cast<std::uint32_t>(*l)) : -1;
        }
        return *a;
    };
    bool all = pane(FoePaneName("Heart", 0)) != 0;
    for (int i = 0; i <= kHearts && all; ++i) {   // (the last: the part heart)
        const bool part = i == kHearts;
        Pane& p = part ? gauges_[kFoe] : hearts_[kFoe][static_cast<std::size_t>(i)];
        const std::string name = part ? FoePaneName("Gauge") : FoePaneName("Heart", i);
        p.pane = pane(name);
        p.base = anim(name + "/BaseState");
        p.heart = anim(name + "/HeartState");
        if (part) p.gauge = anim(name + "/HeartGauge", &p.gauge_last);
        if (part) p.glow_gauge = anim(name + "/GlowGauge", &p.glow_gauge_last);
        p.glow_state = anim(name + "/GlowState");
        p.glow = anim(name + "/Glow", &p.glow_last);
        p.pinch = anim(name + "/Pinch", &p.pinch_last);
        p.defence = anim(name + "/DefenceBorn", &p.defence_last);
        all = all && p.pane != 0 && p.base != 0 && p.heart != 0 && (!part || p.gauge != 0);
    }
    Label& line = labels_[kFoeLine];
    line.pane = all ? pane(LabelPart(kFoeLine)) : 0;
    for (std::size_t k = 0; k < line.boxes.size() && line.pane != 0; ++k) {
        std::string why = "no part";
        line.boxes[k] = TextPane(game, layout_, LabelPart(kFoeLine) + (k == 0 ? "/T_Text_00" : "/T_Text_01"), why);
    }
    foe_found_ = all && line.pane != 0;
    if (foe_found_) FindBack(game, foe_back_, "Pa_CoopFoeBack_0");
    if (log) {
        log->push_back(std::string(kSay) +
                       (foe_found_ ? "the enemy hearts' own parts found (Pa_CoopFoe*: 20 hearts, the part heart, the line)"
                                   : "the HUD has no enemy hearts' parts (Pa_CoopFoe*: an older pack): the enemy hearts "
                                     "are not shown"));
    }
    if (!foe_found_) hearts_[kFoe] = {}, gauges_[kFoe] = {}, line = {};
    return foe_found_;
}

// The band's part, its picture, and its own text hidden: the part is stored at alpha 0, so that never shows.
void Hud::FindBack(Game& game, Back& back, const char* part) {
    back = {};
    const std::uint64_t n = ignore_pack_ ? 0 : Name(game, part);
    const auto p = n == 0 ? std::nullopt : game.Call(game.At(CoopNativeUi::addr::kPaneByName), {layout_, n, 0, 0, 0});
    if (!p || *p == 0) return;
    std::string why;
    const std::uint64_t text = PathPane(game, layout_, std::string(part) + kBackText, why);
    back.picture = PathPane(game, layout_, std::string(part) + kBackPicture, why);
    if (!ReadyBack(game, back.picture, text)) return;
    back.pane = *p;
}

void Hud::SetBack(Game& game, Back& back, const std::optional<Backing>& want) {
    if (back.pane == 0) return;
    if (want && back.now != want) {
        const bool set = SizePane(game, back.picture, want->size) && MovePane(game, back.pane, want->at);
        back.now = set ? want : std::nullopt;
    }
    Light(game, back.pane, back.lit, back.alpha, want && back.now ? 1.0f : 0.0f);   // (never at a size not ours)
}

void Hud::HideFoe(Game& game) {
    for (Pane& p : hearts_[kFoe]) Hide(game, p);
    Hide(game, gauges_[kFoe]);
    Hide(game, labels_[kFoeLine]);
    SetBack(game, foe_back_, std::nullopt);
    glows_[kFoe] = {};
}

void Hud::StepFoe(Game& game, const Foe& foe, std::uint64_t now_ms) {
    const int hearts = PlanHearts(foe.hearts).hearts;
    const float left = FoeLeft(hearts, frame_);
    const float top = FoeTop();
    const std::string text = FoeText(foe.per, foe.elite);
    if (text.empty()) {
        Hide(game, labels_[kFoeLine]);
        SetBack(game, foe_back_, std::nullopt);
    } else {   // (centred over the hearts' first row)
        const float row = kStepX * static_cast<float>(std::clamp(hearts, 1, kPerRow));
        SetLabel(game, kFoeLine, text, top - kLabelHeight / 2.0f, 1.0f, nullptr, left + row / 2.0f);
        const float half = static_cast<float>(CoopNativeUi::Width(text)) * kLabelEm / 200.0f, x = left + row / 2.0f;
        SetBack(game, foe_back_, BackingFor(x - half, x + half, top - kLabelHeight, top));
    }
    // (the glow keyed by the target: another enemy starts at rest; no part-heart log lines, the probe logs its life)
    ShowHearts(game, kFoe, foe.hearts, "(foe " + std::to_string(foe.id) + ")", top, left + kStepX / 2.0f - kFirstX, 1.0f,
               false, now_ms, nullptr);
}

bool Hud::Step(Game& game, const std::vector<Block>& blocks, std::optional<double> game_hud_bottom,
               std::vector<std::string>* log, std::uint64_t now_ms, const std::string& own, const Foe* foe) {
    ++steps_, now_ms_ = now_ms;   // (row 411: the line slots' clock; now_ms 0: the steps alone)
    covered_.reset();
    cover_right_ = 0.0f;
    foe_shown_ = false;
    // The status screen is called into only while it is live (CoopNativeUi::ScreenLive, party-hud-crash-c126): not
    // during a scene load (SceneLoading, logged here) and not before the game's HUD screen has run after it (listed
    // from the title on, it first runs at the first play frame); its panes are found again after.
    const bool loading = CoopNativeUi::SceneLoading();
    if (loading != said_loading_) {
        said_loading_ = loading;
        if (log) {
            log->push_back(std::string(kSay) + (loading ? std::string("a scene load began: the HUD's layout left alone until it ends")
                                                        : std::string("the scene load ended: the HUD is looked for again")));
        }
    }
    const std::uint64_t screen = CoopNativeUi::ScreenByVtable(game, addr::kStatusVtable);
    const std::uint64_t layout = CoopNativeUi::ScreenLayout(game, screen);
    if (layout == 0) {
        layout_ = 0;   // (the HUD is gone: its panes with it; found again when it is back)
        native_ = false;
        return false;
    }
    if (layout != layout_ && !Find(game, layout, log)) return false;
    if (!native_) return false;
    const bool own_shown = !own.empty() && !blocks.empty();
    // Row 326: N_ScaleL_00's frame as Longshot placed it for the picture's shape (moved to the corner of a narrower one)
    frame_ = ParentFrame{};
    if (float m[12] = {}; frame_pane_ != 0 && game.Read(frame_pane_ + addr::kPaneMatrix, m, sizeof m)) frame_ = FrameFrom(m);
    if (log && frame_says_ < 8 && (!frame_said_ || said_frame_.left != frame_.left || said_frame_.top != frame_.top ||
                said_frame_.scale_x != frame_.scale_x || said_frame_.scale_y != frame_.scale_y)) {
        frame_said_ = true, said_frame_ = frame_, ++frame_says_;   // (at most 8 lines: a HUD sliding in moves it)
        char b[200];
        std::snprintf(b, sizeof b, "frame: N_ScaleL_00 at (%.1f, %.1f) scale (%.3f, %.3f): picture %.0f x %.0f of our units "
                      "(16:9: (-1920.0, 1080.0) scale 1, 3840 x 2160)", frame_.left, frame_.top, frame_.scale_x,
                      frame_.scale_y, PictureWidth(frame_), PictureHeight(frame_));
        log->push_back(std::string(kSay) + b);
    }
    float top = TopFrom(game_hud_bottom, own_shown, frame_);
    const float first_top = top;
    if (own_shown) {
        SetLabel(game, kSelf, own, top - kLabelHeight / 2.0f, 1.0f, log);
        top -= kLabelHeight + kBlockGap;
    } else {
        Hide(game, labels_[kSelf]);
    }
    if (((bars_ && !blocks.empty()) || bars_lit_) && !bars_looked_) FindBars(game, log);   // (bars_lit_: a load, Find)
    const bool bars = bars_ && bars_found_;
    if (bars_lit_ && (!bars || blocks.empty())) {   // (switched back to Hearts, or nobody left)
        for (Bar& bar : bar_) HideBar(game, bar);
        bars_lit_ = false;
    }
    std::vector<float> heights;
    for (const Block& b : blocks) {
        const bool as_bar = bars && !b.hearts.empty() && heights.size() < static_cast<std::size_t>(slots_);
        heights.push_back(as_bar ? BarBlockHeight() : BlockHeight(PlanHearts(b.hearts).hearts));
    }
    // The pack's slots first, then a run-time gauge for each player past them (R2/R3).
    const std::size_t shown = HeightsThatFit(top, heights, static_cast<std::size_t>(gauge_part_ != 0 ? kSlots : slots_), frame_);
    std::size_t shown_now = shown;
    // design-enemy-health-display phase 3: the foe in the pack's own enemy hearts' set (FindFoe), beside the players'
    // blocks whatever their number; an older pack without it: not shown (foe_shown() false, the caller logs
    // `hide no-part`). No foe: nothing looked for or called, but hiding what a foe showed.
    const bool want_foe = foe != nullptr && !foe->hearts.empty();
    if ((want_foe || foe_left_) && !foe_looked_) FindFoe(game, log);
    if (want_foe && foe_found_) {
        StepFoe(game, *foe, now_ms);
        foe_shown_ = foe_lit_ = true;
    } else if (foe_lit_ || foe_left_) {
        HideFoe(game);
        foe_lit_ = false;
    }
    foe_left_ = false;
    for (int s = 0; s < kSlots; ++s) {
        auto& hearts = hearts_[static_cast<std::size_t>(s)];
        Pane& gauge = gauges_[static_cast<std::size_t>(s)];
        Label& label = labels_[static_cast<std::size_t>(s)];
        Glow& glow = glows_[static_cast<std::size_t>(s)];
        const bool live = s >= slots_;
        if (static_cast<std::size_t>(s) < shown && live && !MakeLive(game, s, log)) {
            // (no run-time gauge: this player and the rest are left out, "+N" counts them below)
            for (int r = s; r < kSlots; ++r) {
                HideLive(game, live_[static_cast<std::size_t>(r)]);
                if (r >= slots_) Hide(game, labels_[static_cast<std::size_t>(r)]);
            }
            shown_now = static_cast<std::size_t>(s);
            break;
        }
        if (static_cast<std::size_t>(s) >= shown) {   // nobody there (solo: every slot), no room, or not in the pack
            glow = {};
            HideLive(game, live_[static_cast<std::size_t>(s)]);
            for (Pane& p : hearts) Hide(game, p);
            Hide(game, gauge);
            HideBar(game, bar_[static_cast<std::size_t>(s)]);
            Hide(game, label);
            continue;
        }
        const Block& b = blocks[static_cast<std::size_t>(s)];
        const float alpha = b.dim ? kDimAlpha : 1.0f;
        if (live) {   // (its name line: the pack's text part cloned, none without the pack)
            const Plan plan = PlanHearts(b.hearts);
            SetLabel(game, static_cast<std::size_t>(s), b.text, top - kLabelHeight / 2.0f, alpha, log);
            StepLive(game, s, plan, top, alpha);
            CoverHearts(plan.hearts);
            top -= BlockHeight(plan.hearts);
            continue;
        }
        SetLabel(game, static_cast<std::size_t>(s), b.text, top - kLabelHeight / 2.0f, alpha, log);
        if (bars) {   // (Party health: Bar)
            glow = {};
            for (Pane& p : hearts) Hide(game, p);
            Hide(game, gauge);
            if (b.hearts.empty()) {   // (life not known yet: the name alone, as with hearts; an empty bar would say down)
                HideBar(game, bar_[static_cast<std::size_t>(s)]);
                top -= BlockHeight(0);
                continue;
            }
            ShowBar(game, bar_[static_cast<std::size_t>(s)], b.hearts, top, alpha);
            bars_lit_ = true;
            cover_right_ = std::max(cover_right_, BarRight());
            top -= BarBlockHeight();
            continue;
        }
        const std::string who = b.text.substr(0, b.text.find("  "));   // (the name: the place may change)
        const int shown_hearts = ShowHearts(game, s, b.hearts, who, top, 0.0f, alpha, b.double_defence, now_ms, log);
        CoverHearts(shown_hearts);
        top -= BlockHeight(shown_hearts);
    }
    const std::string more = MoreText(blocks.size() - std::min(shown, shown_now));
    if (more.empty()) Hide(game, labels_[kMore]);
    else SetLabel(game, kMore, more, top - kLabelHeight / 2.0f, 1.0f, log), top -= kLabelHeight;
    if (cover_right_ > 0.0f && top < first_top) {   // (tag-hud-0130: something shown; parent units to the canvas)
        covered_ = Covered{frame_.left, frame_.left + cover_right_ * frame_.scale_x, frame_.top + top * frame_.scale_y,
                           frame_.top + first_top * frame_.scale_y};
        SetBack(game, back_, BackingFor(kLabelLeft, cover_right_, top, first_top));
    } else {
        SetBack(game, back_, std::nullopt);
    }
    if (log && primed_ > 0 && !said_primed_) {   // (row 434: an older pack, once per layout)
        said_primed_ = true;
        log->push_back(std::string(kSay) + "an older pack stores our parts hidden: each is made visible once at alpha 0 "
                       "and lit from the next frame (" + std::to_string(primed_) + " so far on this layout)");
    }
    return true;
}

// Row 434 watch: "" when the game would not draw the pane, else what it is drawn as. The game's own test (the alpha calc
// main+0x152c890, its end 0x152c9f0..0x152ca14): the pane is drawn when +0x78 x (flag bit 3 ? 1 : own alpha) > 0.001.
// +0x78 is written only by that calc (own x the parent's +0x78 with bit 3, the parent's alone without), which runs only
// when the pane's dirty word (pane+0) has bit 5, set by the own-alpha setter (main+0x2d8ac0) only when the value
// changes and the update mask (pane+4) has bit 5. So with bit 3, own 0 and +0x78 above 0 the calc has not run since:
// said as STALE. A global matrix all 0 has never been calculated: every corner lands on one point, no pixels (the
// pre-gate run 1 lines at the "centre" were these).
std::string Hud::Drawn(Game& game, std::uint64_t pane, const char* name, float held, int menu_state) {
    std::uint32_t flags = 0;
    float own = -1.0f, drawn = 0.0f;
    if (pane == 0 || !ReadValue(game, pane + addr::kPaneFlags, flags) || (flags & 1u) == 0) return {};
    if (!ReadValue(game, pane + addr::kPaneDrawnAlpha, drawn)) return {};
    ReadValue(game, pane + addr::kPaneOwnAlpha, own);
    float m[12] = {};
    game.Read(pane + addr::kPaneMatrix, m, sizeof m);
    bool zero = true;
    for (const float v : m) zero = zero && v == 0.0f;
    if (zero) return {};
    const bool own_used = (flags & addr::kOwnAlphaUsed) != 0;
    const float shown = drawn * (own_used ? 1.0f : own);
    if (!(shown > addr::kDrawnMin)) return {};
    const bool stale = own_used && !(own > addr::kDrawnMin);
    std::uint32_t words[2] = {};
    game.Read(pane, words, sizeof words);
    float scale[2] = {};
    game.Read(pane + addr::kPaneOwnScale, scale, sizeof scale);
    std::uint32_t parent_flags = 0;
    float parent_drawn = -1.0f;
    if (frame_pane_ != 0) {
        ReadValue(game, frame_pane_ + addr::kPaneFlags, parent_flags);
        ReadValue(game, frame_pane_ + addr::kPaneDrawnAlpha, parent_drawn);
    }
    char b[480];
    std::snprintf(b, sizeof b, "%s (menu state %d): visible, %s, +0x78 %.2f, own %.2f (we hold %.2f): drawn at %.2f by the "
                  "game's test%s; own scale %.2f x %.2f; dirty word %#x, update mask %#x (alpha bit 5 %s); N_ScaleL_00 %s, "
                  "+0x78 %.2f, at (%.1f, %.1f) scale (%.3f, %.3f)",
                  name, menu_state, own_used ? "own alpha in its +0x78 (bit 3)" : "own alpha applied at the draw (no bit 3)",
                  static_cast<double>(drawn), static_cast<double>(own), static_cast<double>(held), static_cast<double>(shown),
                  stale ? " (STALE: own 0 yet +0x78 above 0, its alpha not recalculated since it changed; its children "
                          "take this +0x78)" : "",
                  static_cast<double>(scale[0]), static_cast<double>(scale[1]), words[0], words[1],
                  (words[1] & 0x20u) != 0 ? "set" : "CLEAR: our alpha never reaches the calc",
                  (parent_flags & 1u) != 0 ? "visible" : "hidden", static_cast<double>(parent_drawn),
                  static_cast<double>(frame_.left), static_cast<double>(frame_.top), static_cast<double>(frame_.scale_x),
                  static_cast<double>(frame_.scale_y));
    return b;
}

void Hud::Watch(Game& game, int menu_state, std::vector<std::string>* log) {
    if (layout_ == 0 || !native_) return;
    std::vector<std::string> ours;   // our drawn parts' names this frame
    std::size_t at = 0;
    if (watch_held_.size() != static_cast<std::size_t>(slots_) * (kHearts + 1) + labels_.size()) {
        watch_held_.assign(static_cast<std::size_t>(slots_) * (kHearts + 1) + labels_.size(), 1.0f);
    }
    const auto look = [&](std::uint64_t pane, const std::string& name, float held, const std::string& set) {
        const float before = watch_held_[at];   // (held out last frame too: its last calc already had alpha 0)
        watch_held_[at++] = held;
        const std::string d = Drawn(game, pane, name.c_str(), held, menu_state);
        if (d.empty()) return;
        ours.push_back(name);
        const bool out = held <= 0.0f && before <= 0.0f;   // (lit by someone else)
        if ((out || AtCentre(game, pane)) && log && watch_lines_ < kWatchLines) {
            ++watch_lines_;
            log->push_back(std::string(kSay) + "watch (row 434): OURS drawn " +
                           (out ? "while held out: " : "at the canvas centre: ") + d + "; " + Pose(game, pane, name) + set);
        }
    };
    for (int s = 0; s < slots_; ++s) {
        for (int i = 0; i <= kHearts; ++i) {
            const bool part = i == kHearts;
            const Pane& p = part ? gauges_[static_cast<std::size_t>(s)] : hearts_[static_cast<std::size_t>(s)][static_cast<std::size_t>(i)];
            char set[160];
            std::snprintf(set, sizeof set, "; our last set: state %d, gauge %.0f, GlowState %.0f, Glow %.0f, Pinch %.0f, "
                          "DefenceBorn %.0f (the running frame is not read)", p.state, static_cast<double>(p.frame),
                          static_cast<double>(p.glow_state_at), static_cast<double>(p.glow_at),
                          static_cast<double>(p.pinch_at), static_cast<double>(p.defence_at));
            look(p.pane, part ? PaneName("Gauge", s) : PaneName("Heart", s, i), p.alpha, set);
        }
    }
    for (std::size_t i = 0; i < labels_.size(); ++i) {
        if ((i >= static_cast<std::size_t>(slots_) && i < static_cast<std::size_t>(kSlots)) || i == kFoeLine) {
            ++at;   // (the enemy hearts' line: not in the row 434 watch)
            continue;
        }
        look(labels_[i].pane, LabelPart(i), labels_[i].alpha, "");
    }
    // The game's own heart parts: said when drawn at the canvas centre (its new-heart effect at a menu, in its own place,
    // is the game's and not said: pre-gate run 1). Their own cap, so ours are never crowded out.
    for (const auto& [name, pane] : game_hearts_) {
        if (!log || game_lines_ >= kWatchLines) break;
        const std::string d = Drawn(game, pane, name.c_str(), -1.0f, menu_state);
        if (d.empty() || !AtCentre(game, pane)) continue;
        ++game_lines_;
        log->push_back(std::string(kSay) + "watch (row 434): THE GAME'S drawn: " + d + "; " + Pose(game, pane, name));
    }
    // Once per pause close (the strip in state 3, closing): whether any of ours was drawn meanwhile.
    if (menu_state == 3) {
        for (const std::string& n : ours) {
            if (std::find(watch_close_.begin(), watch_close_.end(), n) == watch_close_.end()) watch_close_.push_back(n);
        }
    } else if (watch_state_ == 3 && log && watch_closes_ < kWatchCloses) {
        ++watch_closes_;
        std::string names;
        for (std::size_t k = 0; k < watch_close_.size() && k < 4; ++k) names += (k ? ", " : "") + watch_close_[k];
        log->push_back(std::string(kSay) + "watch (row 434): pause closed: " +
                       (watch_close_.empty() ? std::string("none of our HUD parts drawn while it closed")
                                             : std::to_string(watch_close_.size()) + " of our HUD parts drawn while it closed (" +
                                                   names + (watch_close_.size() > 4 ? ", ..." : "") + ")"));
    }
    if (menu_state != 3) watch_close_.clear();
    watch_state_ = menu_state;
}

bool Hud::AtCentre(Game& game, std::uint64_t pane) {
    float m[12] = {};
    if (pane == 0 || !game.Read(pane + addr::kPaneMatrix, m, sizeof m)) return false;
    bool zero = true;
    for (const float v : m) zero = zero && v == 0.0f;
    if (zero) return false;   // (never calculated: no pixels, Drawn)
    // (the matrix's place is in the canvas's units, centre 0, y up: N_ScaleL_00's reads (-1920, 1080) on a 16:9 picture,
    // FrameFrom / the "frame:" log line; a box of 200 x 150 round the centre holds no HUD heart of ours or the game's,
    // which sit in the top left corner)
    return std::fabs(m[9]) < kCentreBox[0] && std::fabs(m[10]) < kCentreBox[1];
}

std::string Hud::Pose(Game& game, std::uint64_t pane, const std::string& path) {
    float m[12] = {};
    game.Read(pane + addr::kPaneMatrix, m, sizeof m);
    bool zero = true;
    for (const float v : m) zero = zero && v == 0.0f;
    std::string dd = "P_DoubleDefense_00 not found";
    std::string why;
    if (const std::uint64_t d = PathPane(game, layout_, path + "/P_DoubleDefense_00", why); d != 0) {
        std::uint32_t flags = 0;
        ReadValue(game, d + addr::kPaneFlags, flags);
        dd = std::string("P_DoubleDefense_00 ") + ((flags & 1u) != 0 ? "visible" : "hidden");
    }
    char b[240];
    std::snprintf(b, sizeof b, "global matrix [%.2f %.2f; %.2f %.2f] at (%.1f, %.1f): scale %.2f x %.2f on the canvas%s; %s",
                  static_cast<double>(m[0]), static_cast<double>(m[1]), static_cast<double>(m[3]), static_cast<double>(m[4]),
                  static_cast<double>(m[9]), static_cast<double>(m[10]), std::hypot(static_cast<double>(m[0]), static_cast<double>(m[1])),
                  std::hypot(static_cast<double>(m[3]), static_cast<double>(m[4])),
                  zero ? " (all 0: never calculated)" : "", dd.c_str());
    return b;
}

std::string TestOwn() { return "You (talking)"; }

std::vector<Block> TestBlocks(std::uint64_t now_ms) {
    const int step = static_cast<int>(now_ms / kTestStepMs);
    const auto block = [&](const char* name, int max_quarters, bool dim = false) {
        Block b;
        b.dim = dim;
        const int life = max_quarters - step % (max_quarters + 1);
        b.text = std::string(name) + " " + std::to_string(life) + "/" + std::to_string(max_quarters);
        for (int i = 0; i < (max_quarters + 3) / 4; ++i) b.hearts.push_back(std::clamp(life - 4 * i, 0, 4));
        return b;
    };
    // (the second: the longest line a player can have, 16 wide letters + voice words + the longest place name)
    const std::string longest = std::string(16, 'W') + " (talking)  Inside Ganondorf's Castle";
    return {block("Twenty", 80), block(longest.c_str(), 40), block("Three", 12, true), block("Four", 16)};
}

}  // namespace CoopPartyHud
