// SPDX-License-Identifier: GPL-3.0-or-later
// The other players on the game's own maps as copies of its map icon part (coop_map_icons.h).
#include "coop_map_icons.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <utility>

namespace CoopMapIcons {

namespace addr = CoopNativeTags::addr;

namespace {

std::mutex g_frame_mutex;
Frame g_frame;

constexpr float kHalfPi = 1.57079632679f;

// The copy's own panes (coop_map_icons.h): the icon types other than the player's arrow and the label are hidden.
constexpr const char* kIconHidden[] = {"N_Door_00",    "N_TreasureRoot_00", "N_Boss_00", "N_Facility_00",
                                       "N_Collect_00", "N_WaterLevel_00",   "N_Ruto_00"};
constexpr const char* kEntranceHidden[] = {"N_Mini_00", "N_Loacal_00", "T_Location_01", "T_Location_02"};
constexpr const char* kIconLayout = "PaMapIcon_00";
constexpr const char* kPlayerLayout = "PaMapIconPlayer_00";
constexpr const char* kGamePart = "Pa_MapIcon_00";   // the layout's own icon part (the game copies it)

// A message reference as the game's text setter reads it (as coop_native_tags.cpp's).
struct Ref {
    std::uint64_t text = 0;
    std::uint32_t bytes = 0;
    std::uint32_t pad = 0;
    std::int64_t end = -1;
};
static_assert(sizeof(Ref) == 24);

template <typename T>
bool ReadValue(CoopNativeTags::Game& game, std::uint64_t address, T& out) {
    return game.Read(address, &out, sizeof out);
}

std::string CopyName(std::size_t i) {
    char text[32];
    std::snprintf(text, sizeof text, kCopyName, static_cast<int>(i));
    return text;
}

// The probe's line pieces (printf: this file has no fmt, its test links none).
unsigned long long U(std::uint64_t v) { return static_cast<unsigned long long>(v); }
template <typename... A>
std::string Text(const char* format, A... args) {
    char text[256];
    std::snprintf(text, sizeof text, format, args...);
    return text;
}

// A part object keeps its layout inside it at +0x40 (the balloons' kPartRootPane(part + 0x40)).
constexpr std::uint64_t kPartLayoutAt = 0x40;

// The resource name of the layout at `at` (layout+0xf8 -> resource, +0x18 -> name, as LayoutsHeld reads it); "" when
// it is not one.
std::string LayoutName(CoopNativeTags::Game& game, std::uint64_t at) {
    std::uint64_t res = 0, name_at = 0;
    if (!ReadValue(game, at + 0xf8, res) || res < 0x80000000ull || !ReadValue(game, res + 0x18, name_at) ||
        name_at < 0x80000000ull) {
        return {};
    }
    char text[48] = {};
    if (!game.Read(name_at, text, sizeof text - 1)) return {};
    std::string name(text);
    bool readable = name.size() >= 4;
    for (const char c : name) readable = readable && c > 0x20 && c < 0x7f;
    return readable ? name : std::string{};
}

// The layout of the part object named `part_layout` held by `owner` (a part object: in its first 0x800 bytes or its
// layout's); 0: none.
std::uint64_t PartObjectLayout(CoopNativeTags::Game& game, std::uint64_t owner, const char* part_layout) {
    for (const std::uint64_t from : {owner, owner + kPartLayoutAt}) {
        std::vector<std::uint64_t> words(0x800 / 8);
        if (owner == 0 || !game.Read(from, words.data(), words.size() * 8)) continue;
        for (const std::uint64_t q : words) {
            if (q < 0x80000000ull || (q & 7) != 0) continue;
            if (LayoutName(game, q + kPartLayoutAt).rfind(part_layout, 0) == 0) return q + kPartLayoutAt;
        }
    }
    return 0;
}

// The pause tab's proven route to a part's own panes (coop_pause_tab_module.cpp FindOwnPane / PartLayout / PaneIn;
// pause tab run 2026-11-18, docs/game-ui.md): main+0x43c040(layout + 0x40) -> the layout's pane table; a part's own
// layout is a node of the holding table's parts list (sentinel table + 0x128, first [table + 0x130], next [node + 8],
// the part pane's name at [node + 0x148]); main+0x43e300(table, "name") -> the pane by name, a part's own pane too.
constexpr std::uint64_t kPaneTable = 0x43c040;    // (coop_pause_tab.h kPaneTable)
constexpr std::uint64_t kOwnPaneByName = 0x43e300;   // (coop_pause_tab.h kPaneByName)
constexpr std::uint64_t kPathText = 0xa67d30;        // (coop_pause_tab.h kPaneText, coop_title.cpp kPaneText)
constexpr std::size_t kPathAt = 160;                 // a copy's slot+: the label's path (the name before it)
static_assert(kPathAt + 64 <= Icons::kSlotBytes);
static_assert(kPathAt <= Icons::kTextBytes);   // (a name {ref, text, 0} of at most kPathAt bytes fits a name slot)

std::uint64_t PartIn(CoopNativeTags::Game& game, std::uint64_t table, const char* name) {
    if (table == 0) return 0;
    const std::uint64_t end = table + 0x128;
    std::uint64_t node = 0;
    if (!ReadValue(game, table + 0x130, node)) return 0;
    for (int guard = 0; node != 0 && node != end && guard < 256; ++guard) {
        std::uint64_t at = 0;
        char got[64] = {};
        if (ReadValue(game, node + 0x148, at) && at != 0 && game.Read(at, got, sizeof got - 1) &&
            std::strcmp(got, name) == 0) {
            return node;
        }
        if (!ReadValue(game, node + 8, node)) return 0;
    }
    return 0;
}

}  // namespace

void Publish(Frame frame) {
    std::lock_guard<std::mutex> lock(g_frame_mutex);
    g_frame = std::move(frame);
}

Frame Taken() {
    std::lock_guard<std::mutex> lock(g_frame_mutex);
    return g_frame;
}

std::optional<std::array<float, 6>> Inverse(const float m[12]) {
    const float det = m[0] * m[4] - m[3] * m[1];
    for (const int i : {0, 1, 3, 4, 9, 10}) {
        if (!std::isfinite(m[i])) return std::nullopt;
    }
    if (!(std::fabs(det) > 1e-9f)) return std::nullopt;
    const float a = m[4] / det, c = -m[3] / det, b = -m[1] / det, d = m[0] / det;
    return std::array<float, 6>{a, b, c, d, -(a * m[9] + c * m[10]), -(b * m[9] + d * m[10])};
}

std::array<float, 2> ToLocal(const std::array<float, 6>& v, float x, float y) {
    const float gx = x - addr::kHalfWidth, gy = addr::kHalfHeight - y;
    return {v[0] * gx + v[2] * gy + v[4], v[1] * gx + v[3] * gy + v[5]};
}

std::vector<Slot> Plan(const Frame& frame, const std::array<float, 6>& inverse) {
    std::vector<Slot> out;
    std::vector<const Mark*> used;
    // (the clip's own turn, as the minimap turns with the camera: the inverse turns the other way)
    const float clip_turn = std::atan2(inverse[1], inverse[0]);
    for (const auto& m : frame.marks) {
        if (out.size() >= kCopies) break;
        if (m.clamped || !std::isfinite(m.x) || !std::isfinite(m.y)) continue;
        Slot s;
        s.copy = out.size();
        s.at = ToLocal(inverse, m.x, m.y);
        if (m.angle && std::isfinite(*m.angle)) s.turn = -*m.angle - kHalfPi + clip_turn;
        s.arrow = m.floor_delta == 0;
        s.name = m.name.empty() ? "P" + std::to_string(m.number) : m.name;
        s.rgb = m.rgb & 0xFFFFFFu;
        out.push_back(std::move(s));
        used.push_back(&m);
    }
    // Overlapping arrows: only the name of the one nearer to us (no place of ours: the lower number) shows.
    auto far = [&](const Mark& m) {
        if (!frame.self) return static_cast<float>(m.number);
        return std::hypot(m.x - (*frame.self)[0], m.y - (*frame.self)[1]);
    };
    for (std::size_t i = 0; i < out.size(); ++i) {
        for (std::size_t j = i + 1; j < out.size(); ++j) {
            if (std::hypot(used[i]->x - used[j]->x, used[i]->y - used[j]->y) >= kOverlap) continue;
            const float fi = far(*used[i]), fj = far(*used[j]);
            const bool i_loses = fi > fj || (fi == fj && used[i]->number > used[j]->number);
            (i_loses ? out[i] : out[j]).name_shown = false;
        }
    }
    return out;
}

bool Icons::Block(CoopNativeTags::Game& game) {
    if (block_ != 0) return true;
    if (block_failed_) return false;
    names_.clear();
    names_.emplace_back(kClipPane);
    for (std::size_t i = 0; i < kCopies; ++i) names_.push_back(CopyName(i));
    for (const char* n : kIconHidden) names_.emplace_back(n);
    for (const char* n : kEntranceHidden) names_.emplace_back(n);
    for (const char* n : {"N_Player_00", "Pa_Player_00", "N_Entrance_00", "Pa_Entrance_00", "N_Location_00",
                          "T_Location_00", "N_Type_00", "N_Type_01", "N_PlayerRotate_00", kGamePart, kOwnOnlyPane,
                          "N_InOut_00"}) {
        names_.emplace_back(n);
    }
    const auto got = game.Call(game.MainBase() + addr::kMalloc, {kBlockBytes, 0, 0, 0, 0});
    if (names_.size() > kNames || !got || *got == 0) {
        block_failed_ = true;
        return false;
    }
    std::vector<std::uint8_t> bytes(kBlockBytes, 0);
    for (std::size_t i = 0; i < names_.size(); ++i) {
        std::memcpy(bytes.data() + i * kNameBytes, names_[i].c_str(), std::min(names_[i].size(), kNameBytes - 1));
    }
    if (!game.Write(*got, bytes.data(), bytes.size())) {
        block_failed_ = true;
        return false;
    }
    block_ = *got;
    return true;
}

std::uint64_t Icons::Name(const char* name) {
    for (std::size_t i = 0; i < names_.size(); ++i) {
        if (names_[i] == name) return block_ + i * kNameBytes;
    }
    return 0;
}

std::uint64_t Icons::Find(CoopNativeTags::Game& game, std::uint64_t layout, const char* name) {
    const std::uint64_t at = Name(name);
    if (layout == 0 || at == 0) return 0;
    const auto pane = game.Call(game.MainBase() + addr::kPaneByName, {layout, at, 0, 0, 0});
    return pane ? *pane : 0;
}

void Icons::Show(CoopNativeTags::Game& game, std::uint64_t pane, bool shown) {
    if (pane != 0) game.Call(game.MainBase() + addr::kPaneShow, {pane, shown ? 1u : 0u, 0, 0, 0});
}

// The copy's inner layouts and panes, once per screen; its other icon types hidden, the arrow and the label shown.
bool Icons::Ready(CoopNativeTags::Game& game, std::size_t i) {
    Copy& c = copies_[i];
    if (c.ready) return true;
    if (table_ == 0) {
        const auto t = game.Call(game.MainBase() + kPaneTable, {layout_ + 0x40, 0, 0, 0, 0});
        table_ = t ? *t : 0;
    }
    if (table_ == 0) return why_ = "no pane table of MapMenu_00", false;
    // (the copy's own pane: Find's f_8078e2b0 hands a part's inner root instead, and the copies are stored hidden on
    // their own pane, as the pause tab's)
    if (c.pane == 0) c.pane = Own(game, table_, CopyName(i).c_str());
    if (c.pane == 0) return why_ = "no " + CopyName(i), false;
    // (copy 0 carries the pack's turn mark: put back to 0 on this screen before it is ever shown)
    if (i == 0 && !TurnMark(game)) return why_ = CopyName(0) + ": its turn mark not read", false;
    if (c.icon == 0) c.icon = PartIn(game, table_, CopyName(i).c_str());
    if (c.icon == 0) return why_ = CopyName(i) + ": no part layout", false;
    if (c.player == 0) c.player = PartIn(game, c.icon, "Pa_Player_00");
    if (c.entrance == 0) c.entrance = PartIn(game, c.icon, "Pa_Entrance_00");
    if (c.player == 0 || c.entrance == 0) return why_ = CopyName(i) + ": no arrow or label layout", false;
    c.turn = Own(game, c.player, "N_PlayerRotate_00");
    c.label = Own(game, c.entrance, "T_Location_00");
    if (c.label == 0) return why_ = CopyName(i) + ": no T_Location_00", false;
    for (const char* n : kIconHidden) Show(game, Own(game, c.icon, n), false);
    for (const char* n : kEntranceHidden) Show(game, Own(game, c.entrance, n), false);
    Show(game, Own(game, c.player, "N_Type_01"), false);   // N_Type_00: Link's look
    Show(game, Own(game, c.player, "N_Type_00"), true);
    Show(game, Own(game, c.player, kOwnOnlyPane), false);   // row 383: the view cone is the own player's only
    Show(game, Own(game, c.entrance, "N_Location_00"), true);
    Show(game, c.label, true);
    c.arrow = Own(game, c.icon, "N_Player_00");
    Show(game, Own(game, c.icon, "N_Entrance_00"), true);
    Show(game, c.arrow, true);
    c.arrow_shown = true;
    c.arrow_fade.shown = 1;   // (under the copy's pane, stored hidden: never computed yet, nothing stale to draw)
    // The parts' own layout objects (opened when shown: Open) and the arrow's turn animation, found by its path on the
    // map layout (written into the copy's slot where the label's path goes later: Step writes that one again).
    const std::uint64_t nodes[3] = {c.icon, c.player, c.entrance};
    for (std::size_t k = 0; k < 3; ++k) {
        if (!ReadValue(game, nodes[k] + kPartObjectAt, c.parts[k]) || c.parts[k] < 0x80000000ull) c.parts[k] = 0;
    }
    const std::uint64_t slot = block_ + kNames * kNameBytes + i * kSlotBytes;
    const std::string anim = CopyName(i) + "/Pa_Player_00/" + kRotateAnim;
    if (anim.size() < 64 && game.Write(slot + kPathAt, anim.c_str(), anim.size() + 1)) {
        const auto a = game.Call(game.MainBase() + kAnimFind, {layout_, slot + kPathAt, 0, 0, 0});
        c.rotate = a ? *a : 0;
        std::uint64_t player = 0;
        if (c.rotate != 0 && ReadValue(game, c.rotate + kAnimPlayer, player) && player != 0) {
            const auto last = game.Call(game.MainBase() + kAnimLastFrame, {player, 0, 0, 0, 0});
            c.rotate_last = last ? static_cast<std::int32_t>(static_cast<std::uint32_t>(*last)) : 0;
        }
    }
    c.ready = true;
    return true;
}

void Icons::Open(CoopNativeTags::Game& game, const Copy& c) {
    for (const std::uint64_t part : c.parts) {
        std::uint8_t state = 0;
        if (part == 0 || !ReadValue(game, part + addr::kLayoutState, state) || state != 0) continue;
        std::uint64_t open_arg = 0;   // (as CoopNativeTags::OpenPart: the balloon step's own call)
        ReadValue(game, part + addr::kLayoutOpenArg, open_arg);
        game.Call(game.MainBase() + addr::kLayoutOpen, {part, 0, 0, 1, open_arg != 0 ? 1u : 0u});
    }
}

float RotateFrame(float turn, std::int32_t last) {
    constexpr float kTwoPi = 6.28318530718f;
    if (last <= 0 || !std::isfinite(turn)) return 0.0f;
    float t = std::fmod(turn, kTwoPi);
    if (t < 0) t += kTwoPi;
    const float f = t / kTwoPi * static_cast<float>(last);
    return f >= static_cast<float>(last) ? 0.0f : f;
}

std::uint64_t Icons::Own(CoopNativeTags::Game& game, std::uint64_t table, const char* name) {
    const std::uint64_t at = Name(name);
    if (table == 0 || at == 0) return 0;
    const auto pane = game.Call(game.MainBase() + kOwnPaneByName, {table, at, 0, 0, 0});
    return pane ? *pane : 0;
}

bool Icons::Screen(CoopNativeTags::Game& game) {
    const std::uint64_t screen = CoopNativeTags::ScreenByVtable(game, CoopNativeTags::kMapMenuVtable);
    // A new screen, or the same address holding another layout (a load whose new screen reuses the old one's memory):
    // its panes are new, the old ones may be freed. Forget them without a game call.
    std::uint64_t layout_now = 0;
    if (screen != 0 && !ReadValue(game, screen + addr::kScreenLayout, layout_now)) layout_now = 0;
    if (screen != screen_ || layout_now != layout_) {
        Forget();
        screen_ = screen;
        layout_ = layout_now;
    }
    if (screen == 0) return why_ = "no map screen", false;
    if (layout_ == 0 || !Block(game)) return why_ = layout_ == 0 ? "no map layout" : "no memory", false;
    return true;
}

bool Icons::TurnMark(CoopNativeTags::Game& game) {
    Copy& c = copies_[0];
    if (c.mark_checked) return true;
    if (table_ == 0) {
        const auto t = game.Call(game.MainBase() + kPaneTable, {layout_ + 0x40, 0, 0, 0, 0});
        table_ = t ? *t : 0;
    }
    if (table_ == 0) return false;
    if (c.pane == 0) c.pane = Own(game, table_, CopyName(0).c_str());
    std::uint32_t word = 0;
    if (c.pane == 0 || !game.Read(c.pane + kTurnMarkAt, &word, sizeof word)) return false;
    if (word == kTurnMarkBits) {
        const float zero = 0.0f;
        if (!game.Write(c.pane + kTurnMarkAt, &zero, sizeof zero)) return false;
        CoopNativeTags::MarkPaneMoved(game, c.pane);
        turn_proven_ = true;
    } else if (!turn_proven_) {
        turn_proven_ = false;
    }
    turn_seen_ = word;
    // Row 383: the pack's scale mark (kScaleMarkBits as copy 0's scale x) read on the same pane, put back to 1.
    std::uint32_t scale_word = 0;
    if (game.Read(c.pane + kPaneScaleAt, &scale_word, sizeof scale_word)) {
        const float one = 1.0f;
        if (scale_word == kScaleMarkBits && game.Write(c.pane + kPaneScaleAt, &one, sizeof one)) {
            CoopNativeTags::MarkPaneMoved(game, c.pane);
            if (!scale_proven_.value_or(false)) {
                scale_note_ = Text("scale +%#llx proven (the pack's mark %#x read on %s): the others' arrows are drawn "
                                   "%.2f of the game's own, without its view cone",
                                   U(kPaneScaleAt), scale_word, CopyName(0).c_str(), static_cast<double>(kOtherScale));
            }
            scale_proven_ = true;
            scale_here_ = true;   // (this screen's panes: the mark read on them)
        } else if (!scale_proven_) {
            scale_proven_ = false;
            scale_note_ = Text("scale not proven (+%#llx holds %#x, not the mark %#x): the others' arrows keep the "
                               "pack's scale", U(kPaneScaleAt), scale_word, kScaleMarkBits);
        }
    }
    c.mark_checked = true;
    return true;
}

std::optional<bool> Icons::CheckTurn(CoopNativeTags::Game& game) {
    if (turn_proven_) return turn_proven_;
    if (!Screen(game) || !TurnMark(game)) return std::nullopt;
    return turn_proven_;
}

std::uint64_t TurnPlace(const std::string& turn_env, std::optional<bool> proven) {
    if (TurnChecks(turn_env)) return proven.value_or(false) ? kTurnMarkAt : 0;
    return std::strtoull(turn_env.c_str(), nullptr, 16);   // ("off": no hex digit, 0)
}

bool Icons::Step(CoopNativeTags::Game& game, const Frame& frame) {
    ++steps_, now_ms_ = game.NowMs();   // (row 411: the name slots' clock)
    if (!Screen(game)) return up_ = false;
    if (clip_ == 0) clip_ = Find(game, layout_, kClipPane);
    float m[12] = {};
    const auto inverse = clip_ != 0 && game.Read(clip_ + kPaneMatrix, m, sizeof m) ? Inverse(m) : std::nullopt;
    if (!inverse) {   // (the clip not placed this frame: the copies are not left at old spots)
        HideAll(game);
        Sweep(game);   // (row 468: HideAll walks an empty shown_ after a Forget)
        return why_ = clip_ == 0 ? "no S_MapIcon_00" : "S_MapIcon_00 not placed", up_ = up_ && clip_ != 0;
    }
    if (!Ready(game, 0)) return up_ = false;   // (copy 0 missing: no pack; the rest are made with it)
    up_ = true;
    CheckDrawn(game, m);   // (what the game made of the copies placed on the steps before)
    FadeRest(game);        // (row 379: the copies faded out on the step before hidden now)
    std::string miss;      // (a copy that could not be used: said, never a silent zero icons)
    std::vector<std::size_t> now;
    const std::vector<Slot> plan = Plan(frame, *inverse);
    // Row 383: the game's own arrow as drawn now (kept from the last time seen while the game shows none), and the
    // clip's scale (the map's zoom) the copies sit under.
    const auto clip_scale = MatrixScale(m);
    if (!plan.empty() && scale_here_) {
        if (const auto seen = GameArrowScale(game)) game_scale_ = seen;
    }
    for (const Slot& s : plan) {
        if (!Ready(game, s.copy)) {
            if (miss.empty()) miss = why_;
            continue;
        }
        Copy& c = copies_[s.copy];
        const std::string text = s.name_shown ? CoopNativeTags::Clean(s.name, kPathAt - sizeof(Ref) - 1) : "";
        const auto free = c.named != text ? texts_[s.copy].Free(steps_, now_ms_) : std::nullopt;
        if (free) {   // (none free: the old name a step longer)
            // The game's path setter on the map layout (the pause tab's and the title's kPaneText, main+0xa67d30:
            // (layout, "part/pane", &ref, 1, 0)), the path through the copy's label part; the path in the copy's
            // slot, the name {ref, text} in one of its name slots the label has not shown for a while (row 411: the
            // text box keeps the pointer; one slot rewritten in place could be read half written).
            const std::uint64_t slot = block_ + kNames * kNameBytes + s.copy * kSlotBytes;
            const std::uint64_t named = block_ + kTextsAt + (s.copy * kTextSlots + *free) * kTextBytes;
            const std::string path = CopyName(s.copy) + "/Pa_Entrance_00/T_Location_00";
            Ref ref;
            ref.text = named + sizeof(Ref);
            ref.bytes = static_cast<std::uint32_t>(text.size());
            c.name_set = game.Write(ref.text, text.c_str(), text.size() + 1) && game.Write(named, &ref, sizeof ref) &&
                         game.Write(slot + kPathAt, path.c_str(), path.size() + 1) &&
                         game.Call(game.MainBase() + kPathText, {layout_, slot + kPathAt, named, 1, 0}).has_value();
            if (c.name_set) c.named = text, texts_[s.copy].Shows(*free, steps_, now_ms_);
        }
        if (!c.rgb_set || c.rgb != s.rgb) {   // (as Balloons::Colour: both colours of the text box)
            std::uint64_t inner = 0, box = 0;
            if (ReadValue(game, c.label + 8, inner) && inner != 0 && ReadValue(game, inner + 8, box) && box != 0) {
                const float rgba[4] = {((s.rgb >> 16) & 0xFF) / 255.0f, ((s.rgb >> 8) & 0xFF) / 255.0f,
                                       (s.rgb & 0xFF) / 255.0f, 1.0f};
                const std::uint64_t at = block_ + kNames * kNameBytes + kCopies * kSlotBytes + s.copy * 16;
                if (game.Write(at, rgba, sizeof rgba)) {
                    game.Call(game.MainBase() + addr::kTextColour0, {box, at, 0, 0, 0});
                    game.Call(game.MainBase() + addr::kTextColour1, {box, at, 0, 0, 0});
                    c.rgb = s.rgb, c.rgb_set = true;
                }
            }
        }
        // (the arrow and the label panes found once in Ready; the arrow faded out before it is hidden: row 379)
        CoopNativeTags::FadeShow(game, c.arrow, c.arrow_fade, s.arrow);
        c.arrow_shown = s.arrow;
        c.turned.reset();
        if (s.turn && c.rotate != 0 && c.rotate_last > 0) {   // (the game's own way: its PlayerRotate animation)
            const float frame = RotateFrame(*s.turn, c.rotate_last);
            if (c.rotate_frame != frame &&
                game.CallFloat(game.MainBase() + kAnimStopAt, c.rotate, frame).has_value()) {
                c.rotate_frame = frame;
            }
        } else if (turn_at_ != 0 && c.turn != 0 && s.turn) {
            const float turn = *s.turn;
            if (game.Write(c.turn + turn_at_, &turn, sizeof turn)) {
                CoopNativeTags::MarkPaneMoved(game, c.turn);
                c.turned = turn;
            }
        }
        if (CoopNativeTags::MovePane(game, c.pane, s.at)) {
            CoopNativeTags::FadeShow(game, c.pane, c.fade, true);
            Open(game, c);   // (a closed part is never seen: map-icons-0121)
            if (clip_scale && s.arrow) Scale(game, c, *clip_scale);
            c.placed_before = c.placed;
            c.placed = s.at;
            now.push_back(s.copy);
        } else if (miss.empty()) {
            std::uint32_t flags = 0;
            ReadValue(game, c.pane + addr::kPaneFlags, flags);
            miss = Text("%s: not moved (flags %#x)", CopyName(s.copy).c_str(), flags);
        }
    }
    for (const std::size_t old : shown_) {
        if (std::find(now.begin(), now.end(), old) == now.end()) {
            CoopNativeTags::FadeShow(game, copies_[old].pane, copies_[old].fade, false);
            copies_[old].placed.reset();
            copies_[old].placed_before.reset();
        }
    }
    shown_ = std::move(now);
    Sweep(game);
    why_ = miss;
    return true;
}

// Row 468 (same family as the name tags' orphans): the map screen may live through a scene load, and Forget drops
// which copies were shown with no game call. Once per screen find the panes are the truth: every copy not shown on
// this step whose own pane is lit is faded out (row 379: hidden at the next step by FadeRest). On a new screen every
// copy is already hidden, so nothing is touched.
void Icons::Sweep(CoopNativeTags::Game& game) {
    if (swept_ || layout_ == 0) return;
    if (table_ == 0) {   // (as Ready: the copies' pane table)
        const auto t = game.Call(game.MainBase() + kPaneTable, {layout_ + 0x40, 0, 0, 0, 0});
        table_ = t ? *t : 0;
    }
    if (table_ == 0) return;   // (asked again next step)
    for (std::size_t i = 0; i < kCopies; ++i) {
        if (std::find(shown_.begin(), shown_.end(), i) != shown_.end()) continue;
        Copy& c = copies_[i];
        if (c.pane == 0) c.pane = Own(game, table_, CopyName(i).c_str());
        std::uint32_t flags = 0;
        if (c.pane != 0 && !c.fade.Fading() && ReadValue(game, c.pane + addr::kPaneFlags, flags) && (flags & 1u) != 0) {
            CoopNativeTags::FadeShow(game, c.pane, c.fade, false);
        }
    }
    swept_ = true;
}

std::optional<float> MatrixScale(const float m[12]) {
    for (const int i : {0, 1, 3, 4}) {
        if (!std::isfinite(m[i])) return std::nullopt;
    }
    const float det = std::fabs(m[0] * m[4] - m[3] * m[1]);
    if (!(det > 1e-12f) || !std::isfinite(det)) return std::nullopt;
    return std::sqrt(det);
}

std::optional<float> CopyScale(float clip, float inner, float game) {
    for (const float v : {clip, inner, game}) {
        if (!std::isfinite(v) || !(v > 0.0f)) return std::nullopt;
    }
    const float k = kOtherScale * game / (clip * inner);
    if (!std::isfinite(k)) return std::nullopt;
    return std::clamp(k, kMinScale, kMaxScale);
}

std::optional<float> Icons::GameArrowScale(CoopNativeTags::Game& game) {
    auto shown = [&](std::uint64_t pane) {
        std::uint32_t flags = 0;
        return pane != 0 && ReadValue(game, pane + addr::kPaneFlags, flags) && (flags & 1u) != 0;
    };
    auto seen = [&]() -> std::optional<float> {
        for (const GameArrow& a : game_arrows_) {
            float alpha = 0.0f, mat[12] = {};
            if (!shown(a.part) || !shown(a.holder) || !shown(a.arrow) ||
                !game.Read(a.arrow + kPaneGlobalAlpha, &alpha, sizeof alpha) || !std::isfinite(alpha) ||
                alpha <= kDrawnAlpha || !game.Read(a.arrow + kPaneMatrix, mat, sizeof mat)) {
                continue;
            }
            if (const auto s = MatrixScale(mat)) return s;
        }
        return std::nullopt;
    };
    // (looked for again every kArrowRescan steps, seen or not: the game makes and drops its run-time copies, and an
    // arrow kept past its drop must not decide the size for long)
    if (arrow_scan_wait_ > 0 && !game_arrows_.empty()) {
        --arrow_scan_wait_;
        return seen();
    }
    arrow_scan_wait_ = kArrowRescan;
    game_arrows_.clear();
    // The layout's own icon part (when the game shows Link through it) ...
    const std::uint64_t own = PartIn(game, table_, kGamePart);
    game_arrows_.push_back({Own(game, table_, kGamePart), Own(game, own, "N_Player_00"), ArrowTurnPane(game, table_)});
    // ... and the game's run-time icon copies, held in the map screen's first 0x3000 bytes (as Probe finds them).
    std::vector<std::uint64_t> words(0x3000 / 8), seen_at;
    if (screen_ != 0 && game.Read(screen_, words.data(), words.size() * 8)) {
        for (const std::uint64_t p : words) {
            if (game_arrows_.size() >= 9) break;
            if (p < 0x80000000ull || (p & 7) != 0 || std::find(seen_at.begin(), seen_at.end(), p) != seen_at.end()) {
                continue;
            }
            seen_at.push_back(p);
            if (LayoutName(game, p + kPartLayoutAt).rfind(kIconLayout, 0) != 0) continue;
            const auto root = game.Call(game.MainBase() + addr::kPartRootPane, {p + kPartLayoutAt, 0, 0, 0, 0});
            const std::uint64_t arrow = Find(game, PartObjectLayout(game, p, kPlayerLayout), "N_PlayerRotate_00");
            if (root && *root != 0 && arrow != 0) {
                game_arrows_.push_back({*root, Find(game, p + kPartLayoutAt, "N_Player_00"), arrow});
            }
        }
    }
    return seen();
}

void Icons::Scale(CoopNativeTags::Game& game, Copy& c, float clip_scale) {
    if (!scale_here_ || !game_scale_ || c.turn == 0) return;
    // The arrow's own scale under the copy's pane, measured once the game computed the scale written (two steps on)
    // and the arrow is fully in (its part's In animation over: alpha 1), within a sane range.
    if (++c.scale_age >= 2) {
        float alpha = 0.0f, a[12] = {};
        if (game.Read(c.turn + kPaneGlobalAlpha, &alpha, sizeof alpha) && alpha >= 0.95f &&
            game.Read(c.turn + kPaneMatrix, a, sizeof a)) {
            if (const auto ours = MatrixScale(a)) {
                const float inner = *ours / (clip_scale * c.scale);
                if (std::isfinite(inner) && inner >= 0.25f && inner <= 4.0f) c.inner = inner;
            }
        }
    }
    const auto k = CopyScale(clip_scale, c.inner, *game_scale_);
    if (!k || std::fabs(*k - c.scale) <= kScaleSlack * c.scale) return;
    const float both[2] = {*k, *k};
    if (!game.Write(c.pane + kPaneScaleAt, both, sizeof both)) return;
    CoopNativeTags::MarkPaneMoved(game, c.pane);
    c.scale = *k;
    c.scale_age = 0;
    if (!scale_said_) {
        scale_said_ = true;
        scale_note_ = Text("scaled: the game's arrow drawn at %.3f, the map's zoom %.3f: a copy's pane at %.3f",
                           static_cast<double>(*game_scale_), static_cast<double>(clip_scale), static_cast<double>(*k));
    }
}

void Icons::CheckDrawn(CoopNativeTags::Game& game, const float clip[12]) {
    if (drawn_) return;
    // (a shown copy's place as the game computed it: the clip's matrix applied to a spot we wrote)
    auto near = [&](const float m[12], const std::array<float, 2>& at) {
        const float x = clip[0] * at[0] + clip[3] * at[1] + clip[9], y = clip[1] * at[0] + clip[4] * at[1] + clip[10];
        return std::fabs(m[9] - x) <= kDrawnNear && std::fabs(m[10] - y) <= kDrawnNear;
    };
    auto real = [](const float m[12]) {
        for (const int i : {0, 1, 3, 4, 9, 10}) {
            if (!std::isfinite(m[i])) return false;
        }
        return std::fabs(m[0] * m[4] - m[3] * m[1]) > 1e-6f;
    };
    // One pane's flags, alpha with its parents' and global matrix; false when not readable.
    auto read = [&](std::uint64_t pane, std::uint32_t& flags, float& alpha, float m[12]) {
        return pane != 0 && ReadValue(game, pane + addr::kPaneFlags, flags) &&
               game.Read(pane + kPaneGlobalAlpha, &alpha, sizeof alpha) && game.Read(pane + kPaneMatrix, m, 12 * 4);
    };
    std::string failed;
    bool any = false, all = true;
    for (const std::size_t i : shown_) {
        const Copy& c = copies_[i];
        if (!c.placed || !c.arrow_shown || c.arrow == 0) continue;   // (the arrow is the proof: another floor has none)
        any = true;
        std::uint32_t flags = 0, arrow_flags = 0;
        float alpha = 0, arrow_alpha = 0, m[12] = {}, a[12] = {};
        // (the arrow's N_PlayerRotate_00 when found: it sits under N_InOut_00, whose alpha the part's In / AlphaOut
        // drive, so a closed arrow part reads 0 there; N_Player_00 sits above it)
        const std::uint64_t arrow_pane = c.turn != 0 ? c.turn : c.arrow;
        const bool got = read(c.pane, flags, alpha, m) && read(arrow_pane, arrow_flags, arrow_alpha, a);
        const bool placed = got && real(m) && (near(m, *c.placed) || (c.placed_before && near(m, *c.placed_before)));
        const bool arrow = got && real(a) && std::hypot(a[9] - m[9], a[10] - m[10]) <= kOverlap;
        const bool ok = got && (flags & 1u) != 0 && (arrow_flags & 1u) != 0 && std::isfinite(alpha) &&
                        alpha > kDrawnAlpha && std::isfinite(arrow_alpha) && arrow_alpha > kDrawnAlpha && placed && arrow;
        if (!ok && failed.empty()) {
            const float x = clip[0] * (*c.placed)[0] + clip[3] * (*c.placed)[1] + clip[9];
            const float y = clip[1] * (*c.placed)[0] + clip[4] * (*c.placed)[1] + clip[10];
            failed = Text("%s not drawn: shown %u alpha %.2f at (%.1f, %.1f) for (%.1f, %.1f); arrow shown %u alpha %.2f "
                          "at (%.1f, %.1f); clip (%.3f %.3f %.3f %.3f | %.1f, %.1f)",
                          CopyName(i).c_str(), flags & 1u, static_cast<double>(alpha), static_cast<double>(m[9]),
                          static_cast<double>(m[10]), static_cast<double>(x), static_cast<double>(y),
                          arrow_flags & 1u, static_cast<double>(arrow_alpha), static_cast<double>(a[9]),
                          static_cast<double>(a[10]), static_cast<double>(clip[0]), static_cast<double>(clip[1]),
                          static_cast<double>(clip[3]), static_cast<double>(clip[4]), static_cast<double>(clip[9]),
                          static_cast<double>(clip[10]));
        }
        all = all && ok;
    }
    if (!any) return;   // (nothing to judge this step: the count waits)
    if (all) {
        drawn_missed_ = 0;
        if (++drawn_seen_ >= kDrawnChecks) drawn_ = true, draw_why_.clear();
        return;
    }
    drawn_seen_ = 0;
    if (++drawn_missed_ == kDrawnGiveUp) draw_why_ = failed;
}

std::uint64_t Icons::ArrowTurnPane(CoopNativeTags::Game& game, std::uint64_t table) {
    if (!Block(game)) return 0;
    return Own(game, PartIn(game, PartIn(game, table, kGamePart), "Pa_Player_00"), "N_PlayerRotate_00");
}

State Icons::Snapshot(CoopNativeTags::Game& game) {
    State st;
    st.up = up_;
    st.why = why_;
    st.turn_at = turn_at_;
    st.table = table_ != 0;
    for (std::size_t i = 0; i < kCopies; ++i) {
        const Copy& c = copies_[i];
        if (std::find(shown_.begin(), shown_.end(), i) == shown_.end()) continue;
        State::Shown one;
        one.copy = i;
        float xy[2] = {};
        if (game.Read(c.pane + addr::kPaneXY, xy, sizeof xy)) one.at = {xy[0], xy[1]};
        float t = 0;
        if (c.turn != 0 && turn_at_ != 0 && game.Read(c.turn + turn_at_, &t, sizeof t)) one.turn = t;
        one.wrote_turn = c.turned;
        one.name = c.named;
        one.name_set = c.name_set;
        const std::pair<const char*, std::uint64_t> chain[] = {
            {kClipPane, clip_},
            {"copy", c.pane},
            {"N_Player_00", c.arrow},
            {"Pa_Player_00", Own(game, c.icon, "Pa_Player_00")},
            {"N_InOut_00", Own(game, c.player, "N_InOut_00")},
            {"N_Type_00", Own(game, c.player, "N_Type_00")},
            {"N_PlayerRotate_00", c.turn}};
        for (const auto& [name, pane] : chain) {
            State::Shown::Alpha a;
            a.pane = name;
            if (pane != 0) {
                ReadValue(game, pane + addr::kPaneOwnAlpha, a.own);
                ReadValue(game, pane + kPaneGlobalAlpha, a.drawn);
                ReadValue(game, pane + addr::kPaneFlags, a.flags);
            }
            one.alphas.push_back(a);
        }
        for (std::size_t k = 0; k < one.open.size(); ++k) {
            std::uint8_t state = 0;
            if (c.parts[k] != 0 && ReadValue(game, c.parts[k] + addr::kLayoutState, state)) one.open[k] = state;
        }
        constexpr const char* kAnimNames[3][2] = {{"icon in", "icon out"}, {"arrow in", "arrow out"}, {"label in", "label out"}};
        for (std::size_t k = 0; k < 3; ++k) {
            for (std::size_t o = 0; o < 2; ++o) {
                State::Shown::Anim a;
                a.name = kAnimNames[k][o];
                std::uint64_t anim = 0, player = 0, data = 0;
                if (c.parts[k] != 0) ReadValue(game, c.parts[k] + (o == 0 ? kPartInAnim : kPartOutAnim), anim);
                if (anim >= 0x80000000ull && ReadValue(game, anim + kAnimPlayer, player) && player >= 0x80000000ull) {
                    std::uint16_t flags = 0;
                    std::int32_t last = 0;
                    if (ReadValue(game, anim + kAnimFlags, flags)) a.flags = flags;
                    ReadValue(game, anim + kAnimSpeed, a.speed);
                    ReadValue(game, player + kAnimPlayerFrame, a.frame);
                    if (ReadValue(game, player, data) && data >= 0x80000000ull && ReadValue(game, data + kAnimDataLast, last)) {
                        a.last = static_cast<float>(last);
                    }
                }
                one.anims.push_back(a);
            }
        }
        st.shown.push_back(std::move(one));
    }
    // The game's own icon part (Pa_MapIcon_00, the one it shows Link with): its arrow's words +0x60..+0x7c, for the
    // turn's place (kPaneTurn) to be read against our own facing.
    if (table_ != 0) {
        const std::uint64_t turn = ArrowTurnPane(game, table_);
        st.game_arrow = turn != 0;
        if (turn != 0) game.Read(turn + 0x60, st.game_arrow_words.data(), sizeof(float) * st.game_arrow_words.size());
    }
    return st;
}

State Icons::ProbeArrow(CoopNativeTags::Game& game) {
    State st;
    st.probe = true;
    st.turn_at = turn_at_;
    const std::uint64_t screen = CoopNativeTags::ScreenByVtable(game, CoopNativeTags::kMapMenuVtable);
    std::uint64_t layout = 0;
    if (screen == 0 || !ReadValue(game, screen + addr::kScreenLayout, layout) || layout == 0 || !Block(game)) {
        st.why = screen == 0 ? "probe: no map screen" : "probe: no map layout";
        return st;
    }
    const auto t = game.Call(game.MainBase() + kPaneTable, {layout + 0x40, 0, 0, 0, 0});
    const std::uint64_t table = t ? *t : 0;
    st.table = table != 0;
    if (table != 0) {
        const std::uint64_t turn = ArrowTurnPane(game, table);
        st.game_arrow = turn != 0;
        if (turn != 0) game.Read(turn + 0x60, st.game_arrow_words.data(), sizeof(float) * st.game_arrow_words.size());
        std::array<float, State::kRawWords> raw{};
        if (turn != 0) game.Read(turn + 0x28, raw.data(), sizeof(float) * raw.size());
        st.arrow_raw.push_back(raw);   // [0] the template's (zeros when it has no arrow)
    } else {
        st.arrow_raw.emplace_back();
    }
    // The run-time copies, found as Probe finds them: part objects held in the screen's first 0x3000 bytes whose layout
    // is a PaMapIcon_00, their PaMapIconPlayer_00 layout, its N_PlayerRotate_00.
    std::vector<std::uint64_t> words(0x3000 / 8), seen;
    if (!game.Read(screen, words.data(), words.size() * 8)) return st;
    for (const std::uint64_t p : words) {
        if (st.run_arrow_words.size() >= 4) break;
        if (p < 0x80000000ull || (p & 7) != 0 || std::find(seen.begin(), seen.end(), p) != seen.end()) continue;
        seen.push_back(p);
        if (LayoutName(game, p + kPartLayoutAt).rfind(kIconLayout, 0) != 0) continue;
        const std::uint64_t turn = Find(game, PartObjectLayout(game, p, kPlayerLayout), "N_PlayerRotate_00");
        std::array<float, 8> w{};
        std::array<float, State::kRawWords> raw{};
        if (turn != 0 && game.Read(turn + 0x60, w.data(), sizeof(float) * w.size()) &&
            game.Read(turn + 0x28, raw.data(), sizeof(float) * raw.size())) {
            st.run_arrow_words.push_back(w);
            st.arrow_raw.push_back(raw);
        }
    }
    return st;
}

std::string Json(const State& st) {
    auto num = [](double v) {
        char t[32];
        std::snprintf(t, sizeof t, "%.4f", std::isfinite(v) ? v : 0.0);
        return std::string(t);
    };
    auto quote = [](const std::string& v) {
        std::string o = "\"";
        for (const char ch : v) {
            if (ch == '"' || ch == '\\') o += '\\';
            if (static_cast<unsigned char>(ch) >= 0x20) o += ch;
        }
        return o + "\"";
    };
    std::string o = "{\"up\":" + std::string(st.up ? "true" : "false") + ",\"why\":" + quote(st.why) +
                    ",\"table\":" + (st.table ? "true" : "false") + ",\"turn_at\":" + std::to_string(st.turn_at) +
                    ",\"game_arrow\":" + (st.game_arrow ? "true" : "false") + ",\"game_arrow_words\":[";
    for (std::size_t i = 0; i < st.game_arrow_words.size(); ++i) o += (i ? "," : "") + num(st.game_arrow_words[i]);
    o += "],\"run_arrow_words\":[";
    for (std::size_t k = 0; k < st.run_arrow_words.size(); ++k) {
        o += k ? ",[" : "[";
        for (std::size_t i = 0; i < st.run_arrow_words[k].size(); ++i) o += (i ? "," : "") + num(st.run_arrow_words[k][i]);
        o += "]";
    }
    o += "],\"arrow_raw\":[";
    for (std::size_t k = 0; k < st.arrow_raw.size(); ++k) {
        o += k ? ",[" : "[";
        for (std::size_t i = 0; i < st.arrow_raw[k].size(); ++i) o += (i ? "," : "") + num(st.arrow_raw[k][i]);
        o += "]";
    }
    o += std::string("],\"probe\":") + (st.probe ? "true" : "false") + ",\"shown\":[";
    for (std::size_t i = 0; i < st.shown.size(); ++i) {
        const auto& s = st.shown[i];
        o += std::string(i ? "," : "") + "{\"copy\":" + std::to_string(s.copy) + ",\"x\":" + num(s.at[0]) +
             ",\"y\":" + num(s.at[1]) + ",\"turn\":" + (s.turn ? num(*s.turn) : "null") +
             ",\"wrote_turn\":" + (s.wrote_turn ? num(*s.wrote_turn) : "null") + ",\"name\":" + quote(s.name) +
             ",\"name_set\":" + (s.name_set ? "true" : "false") + ",\"open\":[" + std::to_string(s.open[0]) + "," +
             std::to_string(s.open[1]) + "," + std::to_string(s.open[2]) + "],\"alphas\":[";
        for (std::size_t k = 0; k < s.alphas.size(); ++k) {
            const auto& a = s.alphas[k];
            o += std::string(k ? "," : "") + "{\"pane\":" + quote(a.pane) + ",\"own\":" + num(a.own) + ",\"drawn\":" +
                 num(a.drawn) + ",\"flags\":" + std::to_string(a.flags) + "}";
        }
        o += "],\"anims\":[";
        for (std::size_t k = 0; k < s.anims.size(); ++k) {
            const auto& a = s.anims[k];
            o += std::string(k ? "," : "") + "{\"name\":" + quote(a.name) + ",\"frame\":" + num(a.frame) + ",\"last\":" +
                 num(a.last) + ",\"speed\":" + num(a.speed) + ",\"flags\":" + std::to_string(a.flags) + "}";
        }
        o += "]}";
    }
    return o + "]}";
}

namespace {
std::mutex g_state_mutex;
std::string g_state_json;
}  // namespace

void PublishState(std::string json) {
    std::lock_guard<std::mutex> lock(g_state_mutex);
    g_state_json = std::move(json);
}

std::string StateJson() {
    std::lock_guard<std::mutex> lock(g_state_mutex);
    return g_state_json.empty() ? std::string("null") : g_state_json;
}

// The probe (LICHII_COOP_MAP_PROBE=1) on the game's own icons, the way Step finds the copies: the screen's layout, its
// S_MapIcon_00 and Pa_MapIcon_00 panes, the layouts that part pane holds (all names: which one is the icon's), and the
// icon layouts held one level under the screen (the game's run-time copies, one per icon shown: Link's arrow among
// them), each with its arrow N_PlayerRotate_00's words +0x60..+0x9c.
std::vector<std::string> Icons::Probe(CoopNativeTags::Game& game) {
    std::vector<std::string> out;
    const std::uint64_t screen = CoopNativeTags::ScreenByVtable(game, CoopNativeTags::kMapMenuVtable);
    std::uint64_t layout = 0;
    if (screen != 0) ReadValue(game, screen + addr::kScreenLayout, layout);
    if (screen == 0 || layout == 0 || !Block(game)) {
        out.push_back(Text("screen %#llx layout %#llx: nothing to read", U(screen), U(layout)));
        return out;
    }
    const std::uint64_t clip = Find(game, layout, kClipPane), part = Find(game, layout, kGamePart);
    out.push_back(Text("screen %#llx layout %#llx S_MapIcon_00 %#llx Pa_MapIcon_00 %#llx", U(screen), U(layout),
                       U(clip), U(part)));
    // Probe 2: a part pane (0xb0 bytes) holds no pointer to its part layout. The game keeps a part as its own object
    // with the layout inside it at +0x40 (the balloons: kPartRootPane(part + 0x40)); look for those under the screen
    // and its layout, every name once, and walk the icon ones down to the arrow.
    std::vector<std::uint64_t> seen;
    std::vector<std::string> names;
    int lines = 0;
    for (const auto& [from, bytes] : {std::pair{screen, std::size_t{0x3000}}, std::pair{layout, std::size_t{0x800}}}) {
        std::vector<std::uint64_t> words(bytes / 8);
        if (!game.Read(from, words.data(), bytes)) continue;
        for (std::size_t i = 0; i < words.size() && lines < 40; ++i) {
            const std::uint64_t p = words[i];
            if (p < 0x80000000ull || (p & 7) != 0 || std::find(seen.begin(), seen.end(), p) != seen.end()) continue;
            seen.push_back(p);
            const std::string name = LayoutName(game, p + kPartLayoutAt);
            if (name.empty() || name.rfind("MapMenu_00", 0) == 0) continue;
            const bool icon = name.rfind(kIconLayout, 0) == 0;
            if (!icon && std::find(names.begin(), names.end(), name) != names.end()) continue;
            names.push_back(name);
            const auto root = game.Call(game.MainBase() + addr::kPartRootPane, {p + kPartLayoutAt, 0, 0, 0, 0});
            const std::uint64_t r = root ? *root : 0;
            ++lines;
            out.push_back(Text("part %#llx (%s) at %s+%#llx root pane %#llx%s", U(p), name.c_str(),
                               from == screen ? "screen" : "layout", U(i * 8), U(r), r != 0 && r == part ? " = Pa_MapIcon_00" : ""));
            if (!icon) continue;
            const std::uint64_t player = PartObjectLayout(game, p, kPlayerLayout);
            const std::uint64_t turn = Find(game, player, "N_PlayerRotate_00");
            float w[16] = {};
            if (turn != 0) game.Read(turn + 0x60, w, sizeof w);
            std::string text;
            for (const float f : w) text += Text(" %.3f", static_cast<double>(f));
            out.push_back(Text("%#llx arrow layout %#llx turn pane %#llx +0x60:", U(p), U(player), U(turn)) + text);
        }
    }
    return out;
}

void Icons::Forget() {
    // Row 468: a copy that may still be lit (shown, or its pane known and not seen hidden) is looked at again once
    // a screen is found (Sweep).
    bool lit = !shown_.empty();
    for (const Copy& c : copies_) lit = lit || (c.pane != 0 && c.fade.shown != 0);
    if (lit) swept_ = false;
    screen_ = layout_ = clip_ = table_ = 0;
    copies_ = {};
    for (auto& t : texts_) t.Leave(steps_, now_ms_);   // (row 411: a label of the screen before may still be drawn)
    game_arrows_.clear();
    arrow_scan_wait_ = 0;
    scale_here_ = false;   // (a new screen's panes: proven again by their own mark before any scale is written)
    shown_.clear();
}

// Row 379: one fade step (the copies' own alpha 0 while still shown); the next call, or Step, hides them.
void Icons::HideAll(CoopNativeTags::Game& game) {
    FadeRest(game);
    for (const std::size_t i : shown_) {
        CoopNativeTags::FadeShow(game, copies_[i].pane, copies_[i].fade, false);
        copies_[i].placed.reset();
        copies_[i].placed_before.reset();
    }
    shown_.clear();
}

// The copies faded out on a step before (not shown since: not in shown_) hidden; called before this step's fades.
void Icons::FadeRest(CoopNativeTags::Game& game) {
    for (std::size_t i = 0; i < kCopies; ++i) {
        Copy& c = copies_[i];
        const bool shown = std::find(shown_.begin(), shown_.end(), i) != shown_.end();
        if (!shown && c.fade.Fading()) CoopNativeTags::FadeShow(game, c.pane, c.fade, false);
    }
}

bool Icons::Settled() const {
    if (!swept_) return false;   // row 468: a sweep still to run (the steps keep coming through a load)
    for (const Copy& c : copies_) {
        if (c.fade.Fading()) return false;
    }
    return true;
}

}  // namespace CoopMapIcons
