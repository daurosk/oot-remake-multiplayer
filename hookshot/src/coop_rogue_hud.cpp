// SPDX-License-Identifier: GPL-3.0-or-later
// Trial of Courage: the run HUD and the shared text screen (coop_rogue_hud.h; design-rogue-levelup P2).
#include "coop_rogue_hud.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "coop_form_swap_screen.h"   // (the game's pane calls, as the form swap and pick screens make them)
#include "coop_i18n.h"
#include "coop_native_icon.h"        // (Phase 1 icons: the game's own picture object)
#include "coop_party_hud.h"          // (MovePane, a pane's matrix and place)

namespace CoopRogueHud {

namespace nui = CoopNativeUi;
namespace fsa = CoopFormSwapScreen::addr;

namespace {

template <typename T>
bool ReadValue(nui::Game& game, std::uint64_t address, T& out) {
    return game.Read(address, &out, sizeof out);
}

bool CallSlot(nui::Game& game, std::uint64_t screen, int slot, std::uint64_t arg) {
    std::uint64_t vtable = 0, fn = 0;
    if (!ReadValue(game, screen, vtable) || vtable == 0 || !ReadValue(game, vtable + slot * 8ull, fn) || fn == 0) {
        return false;
    }
    return game.Call(fn, {screen, arg, 0, 0, 0}).has_value();
}

// Up (opening or open) or an open asked (coop_native_ui.cpp UpOrAsked's reading).
bool UpOrAsked(nui::Game& game, std::uint64_t screen) {
    std::int8_t request = 0;
    std::uint8_t state = 0;
    if (!ReadValue(game, screen + nui::addr::kScreenRequest, request) ||
        !ReadValue(game, screen + nui::addr::kScreenState, state)) {
        return false;
    }
    return ((state == 1 || state == nui::addr::kStateOpen) && request >= 0) || (state == 0 && request >= 1);
}

}  // namespace

std::string LinePane(int line) {
    char b[32];
    std::snprintf(b, sizeof b, "T_RogueHud_%02d", line);
    return b;
}

std::vector<std::string> Panes() {
    std::vector<std::string> p{kTimePane};
    for (int i = 0; i < kLines; ++i) p.push_back(LinePane(i));
    return p;
}

std::string Clock(std::uint32_t ms) {
    const std::uint32_t s = ms / 1000, h = s / 3600, m = (s / 60) % 60, sec = s % 60;
    char b[32];
    if (h > 0) {
        std::snprintf(b, sizeof b, "%u:%02u:%02u", h, m, sec);
    } else {
        std::snprintf(b, sizeof b, "%u:%02u", m, sec);
    }
    return b;
}

std::string Fit(const std::vector<std::string>& items, std::size_t width) {
    std::string line;
    for (std::size_t i = 0; i < items.size(); ++i) {
        const std::string next = line.empty() ? items[i] : line + ", " + items[i];
        const std::size_t rest = items.size() - i - 1;
        const std::string more = rest > 0 ? " +" + std::to_string(rest) : std::string();
        if (nui::Width(next + more) > width) {
            return line.empty() ? "+" + std::to_string(items.size()) : line + " +" + std::to_string(items.size() - i);
        }
        line = next;
    }
    return line;
}

bool Want(CoopRogue::RunState state, bool in_arena, bool waiting, bool left) {
    using RS = CoopRogue::RunState;
    if (in_arena) return state == RS::gather || state == RS::countdown || state == RS::waves;
    return waiting && !left && state == RS::waves;
}

std::string GatherLine(const Status& status, const Words& words) {
    if (status.count <= 0) return words.ready;
    if (status.count == 1) {
        return status.names.empty() ? CoopI18n::Tr("Waiting for 1 player")
                                    : CoopI18n::TrAround("Waiting for ", nui::Clean(status.names.front(), 64));
    }
    return CoopI18n::Tr("Waiting for " + std::to_string(status.count) + " players");
}

std::string ChoosingLine(const std::vector<std::string>& names) {
    if (names.empty()) return {};
    std::string joined;
    for (const auto& n : names) joined += (joined.empty() ? "" : ", ") + nui::Clean(n, 64);
    const std::string line = CoopI18n::TrAround("", joined, names.size() == 1 ? " is choosing" : " are choosing");
    if (names.size() == 1 || nui::Width(line) <= kLineWidth) return line;
    return CoopI18n::Tr(std::to_string(names.size()) + " players are choosing");
}

std::vector<std::string> TextsFor(const CoopRogue::RunInfo& run, const std::vector<std::string>& picks,
                                  const Words& words, std::optional<int> icons_more, const Status& status) {
    std::vector<std::string> t;
    t.push_back(Clock(run.elapsed_ms));
    t.push_back(run.wave > 0 ? words.wave + " " + std::to_string(run.wave) : words.ready);
    using K = Status::Kind;
    if (status.kind == K::gather) {
        std::vector<std::string> names;
        for (const auto& n : status.names) names.push_back(nui::Clean(n, 64));
        return {std::string(), GatherLine(status, words), status.count > 1 ? Fit(names, kLineWidth) : std::string(),
                std::string()};
    }
    if ((status.kind == K::choosing || status.kind == K::joining) && !status.names.empty()) {
        t.back() = ChoosingLine(status.names);
    }
    if (status.kind == K::shrine && !status.line.empty()) t.back() = Fit({status.line}, kLineWidth);
    if (status.kind == K::joining) {
        t.push_back(words.join);
        t.emplace_back();
        return t;
    }
    // (the level on the same line: the line under it is the level bar's place, rogue_ui.bar_place)
    const int level = std::max<int>(run.party_level, 1);
    const std::string both = t.back() + "   " + words.level + " " + std::to_string(level) + "   " +
                             std::to_string(run.xp) + " / " + std::to_string(run.xp_need);
    if (nui::Width(both) <= kLineWidth) t.back() = both;   // (a very long status: the bar alone tells the level)
    t.emplace_back();
    if (icons_more) {
        t.push_back(*icons_more > 0 ? "+" + std::to_string(*icons_more) : std::string());
    } else {
        t.push_back(Fit(picks, kLineWidth));
    }
    return t;
}

// ---- Phase 1: the buttons ----

std::string IconPath(int slot) {
    char b[32];
    std::snprintf(b, sizeof b, "Pa_RogueIcon_%02d", slot);
    return b;
}

SlotList SlotsFor(const std::vector<std::pair<std::uint8_t, std::uint8_t>>& rows, const FindRow& find_row,
                  const PictureOfRow& picture_of, int slots) {
    struct Kept {
        std::size_t at;   // its place: its own, or (a combo) that of its partner taken first
        std::uint8_t id, level;
        RowInfo row;
    };
    std::vector<Kept> kept;
    std::vector<std::uint8_t> dropped;   // partners of a combo I own
    const auto index_of = [&rows](std::uint8_t id) -> std::optional<std::size_t> {
        for (std::size_t i = 0; i < rows.size(); ++i) {
            if (rows[i].first == id) return i;
        }
        return std::nullopt;
    };
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const auto row = find_row(rows[i].first);
        if (!row || row->filler) continue;
        std::size_t at = i;
        if (row->combo) {
            for (const std::uint8_t p : {row->partner_a, row->partner_b}) {
                if (p == 0) continue;
                if (const auto j = index_of(p)) {
                    at = std::min(at, *j);
                    dropped.push_back(p);
                }
            }
        }
        kept.push_back({at, rows[i].first, rows[i].second, *row});
    }
    std::erase_if(kept, [&dropped](const Kept& k) {
        return !k.row.combo && std::find(dropped.begin(), dropped.end(), k.id) != dropped.end();
    });
    std::stable_sort(kept.begin(), kept.end(), [](const Kept& a, const Kept& b) { return a.at < b.at; });
    SlotList out;
    if (slots <= 0) {
        out.text = true;
        return out;
    }
    for (const auto& k : kept) {
        Slot s;
        s.id = k.id;
        s.picture = picture_of(k.id, k.level);
        if (s.picture.empty()) return SlotList{{}, 0, true};
        s.level = k.row.max_level > 1 ? std::to_string(k.level) : std::string();
        if (static_cast<int>(out.shown.size()) < slots) {
            out.shown.push_back(std::move(s));
        } else {
            ++out.more;
        }
    }
    return out;
}

SlotList WithMomentum(SlotList list, int level, int slots) {
    if (level > 0 && !list.text && static_cast<int>(list.shown.size()) < slots) {
        list.shown.push_back(Slot{kMomentumPicture, std::to_string(level), 0});
    }
    return list;
}

void Icons::Say(const std::string& line) {
    if (std::find(said_.begin(), said_.end(), line) != said_.end()) return;
    if (said_.size() < 64) said_.push_back(line);
    if (lines_.size() < 64) lines_.push_back("rogue: hud icons: " + line);
}

void Icons::Drop() {
    layout_ = 0;   // (the panes found again and every button written again; the objects kept while it is the same layout)
    for (auto& s : slots_) {
        s.rot.Leave(step_, 0);
        s.picture_set.reset();
        s.level_set.reset();
        s.on.reset();
    }
}

void Icons::Forget() {
    Drop();
    slots_.clear();
    made_on_ = 0;
    icons_.clear();
}

std::uint64_t Icons::PartLayout(nui::Game& game, const std::string& path, std::uint64_t* name) {
    const std::uint64_t none = 0, out = block_ + kOutAt;
    if (path.size() + 1 > kPathBytes || !game.Write(block_, path.c_str(), path.size() + 1) ||
        !game.Write(out, &none, sizeof none)) {
        return 0;
    }
    const auto found = game.Call(game.At(fsa::kPathFind), {block_, layout_, out, 0, 0});
    std::uint64_t part = 0;
    if (!found || *found == 0 || !ReadValue(game, out, part) || part == 0) return 0;
    if (name != nullptr) *name = *found;
    return part;
}

// The pane at 'path' ("Part/Pane"), as the form swap screen's Path (coop_form_swap_screen.cpp), 0 none.
std::uint64_t Icons::Path(nui::Game& game, const std::string& path) {
    std::uint64_t name = 0;
    const std::uint64_t part = PartLayout(game, path, &name);
    if (part == 0) return 0;
    const auto table = game.Call(game.At(fsa::kPaneTable), {part + 0x40, 0, 0, 0, 0});
    if (!table || *table == 0) return 0;
    const auto pane = game.Call(game.At(fsa::kTablePane), {*table, name, 0, 0, 0});
    return pane ? *pane : 0;
}

void Icons::Find(nui::Game& game) {
    std::vector<One> found;
    for (int i = 0; i < kMaxIcons; ++i) {
        const std::string p = IconPath(i);
        if (!game.Write(block_, p.c_str(), p.size() + 1)) break;
        const auto part = game.Call(game.At(fsa::kFindPane), {layout_, block_, 0, 0, 0});
        if (!part || *part == 0) break;   // (the copies are numbered from 0: the first missing ends them)
        One o;
        o.part = *part;
        o.picture = Path(game, p + "/" + kIconPicture);
        o.count_node = Path(game, p + "/" + kIconCountNode);
        o.count = Path(game, p + "/" + kIconCount);
        std::uint32_t flags = 0;
        if (o.count != 0 && (!ReadValue(game, o.count + fsa::kPaneFlags, flags) ||
                             ((flags >> 22) & 0xfu) != fsa::kTextPaneKind)) {
            o.count = 0;
        }
        found.push_back(std::move(o));
    }
    for (std::size_t i = 0; i < found.size() && i < slots_.size(); ++i) found[i].rot = slots_[i].rot;   // (a load: the
    slots_.clear();                                      // digits' text slots keep their ages, never written under the box)
    if (found.empty()) {
        Say("none in the layout (older pack): the names line");
        return;
    }
    if (made_on_ != layout_) {   // (once per layout: each make is the game's for good, fault 9d)
        icons_.clear();
        made_on_ = 0;
        const CoopNativeIcon::PictureHeap heap = CoopNativeIcon::UiHeap(game);   // (fault 9: never heap 0)
        Say(heap.note);
        if (heap.heap == 0) {
            Say("no picture heap: the names line");
            return;
        }
        made_on_ = layout_;
        for (std::size_t i = 0; i < found.size(); ++i) {
            const std::uint64_t holder = PartLayout(game, IconPath(static_cast<int>(i)) + "/" + kIconPicturePart, nullptr);
            const std::uint64_t obj = holder != 0 ? CoopNativeIcon::Make(game, holder, block_ + kIconAt, heap.heap) : 0;
            if (obj == 0) {
                Say("picture object not made (button " + std::to_string(i) + "): the buttons before it only");
                break;
            }
            icons_.push_back(obj);
        }
    }
    found.resize(std::min(found.size(), icons_.size()));   // (a button with no picture object is never used)
    slots_ = std::move(found);
    Say(std::to_string(slots_.size()) + " slots" + (slots_.empty() ? ": the names line" : ""));
}

bool Icons::SetLevel(nui::Game& game, std::size_t i, const std::string& text, std::uint64_t now_ms) {
    One& o = slots_[i];
    const auto free = o.rot.Free(step_, now_ms);
    if (!free) return false;   // (no slot free yet: the old digits stay a step longer)
    const std::string clean = nui::Clean(text, kTextBytes - 1);
    const std::uint64_t ref = block_ + kTextsAt + (i * kSlotsPerCount + *free) * kTextSlotBytes;
    nui::Ref r;
    r.text = ref + sizeof r;
    r.bytes = static_cast<std::uint32_t>(clean.size());
    std::uint64_t attrs = 0;
    ReadValue(game, o.count + fsa::kPaneMsgAttrs, attrs);
    r.end = static_cast<std::int64_t>(attrs);
    if (!game.Write(r.text, clean.c_str(), clean.size() + 1) || !game.Write(ref, &r, sizeof r) ||
        !game.Call(game.At(fsa::kPaneSetMsg), {o.count, ref, 0, 0, 0}).has_value()) {
        Say("level digits not set");
        return false;
    }
    o.rot.Shows(*free, step_, now_ms);
    return true;
}

void Icons::Step(nui::Game& game, std::uint64_t layout, const SlotList& list, std::uint64_t now_ms) {
    ++step_;
    if (layout == 0) {
        if (layout_ != 0 || made_on_ != 0) Forget();
        return;
    }
    if (block_ == 0) {
        const auto block = game.Call(game.At(nui::addr::kMalloc), {kBlockBytes, 0, 0, 0, 0});
        if (!block || *block == 0) {
            Say("the game gave no memory: the names line");
            return;
        }
        block_ = *block;
    }
    if (layout != layout_) {
        Drop();
        layout_ = layout;
        Find(game);
    }
    const auto show = [&](std::uint64_t pane, bool on) {
        if (pane != 0) game.Call(game.At(addr::kPaneShow), {pane, on ? 1ull : 0ull, 0, 0, 0});
    };
    for (std::size_t i = 0; i < slots_.size(); ++i) {
        One& o = slots_[i];
        const Slot* s = !list.text && i < list.shown.size() ? &list.shown[i] : nullptr;
        if (s != nullptr) {
            if (o.picture_set != s->picture) {
                if (CoopNativeIcon::Set(game, icons_[i], s->picture, block_ + kIconAt)) {
                    o.picture_set = s->picture;
                    // (fix-trial-images-0152: the game's own size for this item on its button)
                    if (!CoopNativeIcon::FitTile(game, layout_, IconPath(static_cast<int>(i)), s->picture,
                                                 block_ + kIconAt)) {
                        Say("picture " + s->picture + " not sized");
                    }
                    show(o.picture, true);
                } else {
                    Say("picture " + s->picture + " not set");
                }
            }
            if (o.level_set != s->level) {
                if (s->level.empty()) {
                    show(o.count_node, false);
                    o.level_set = s->level;
                } else if (o.count != 0 && SetLevel(game, i, s->level, now_ms)) {
                    show(o.count_node, true);
                    o.level_set = s->level;
                }
            }
        }
        const bool on = s != nullptr && o.picture_set == s->picture;
        if (o.on != on) {
            show(o.part, on);
            o.on = on;
        }
    }
}

float BarFrame(std::uint32_t xp, std::uint32_t need, std::int32_t last) {
    if (last <= 0) return 0.0f;
    const double ratio = need == 0 ? 1.0 : std::min(1.0, static_cast<double>(xp) / static_cast<double>(need));
    return static_cast<float>(static_cast<double>(last) * (1.0 - ratio));
}

// ---- Bar ----

void Bar::Say(const std::string& line) {
    if (std::find(said_.begin(), said_.end(), line) != said_.end()) return;
    if (said_.size() < 64) said_.push_back(line);
    if (lines_.size() < 64) lines_.push_back("rogue: hud bar: " + line);
}

void Bar::Forget() {
    layout_ = pane_ = 0;
    fill_ = trace_ = {};
    had_.reset();
    shown_ = dead_ = false;
}

Bar::Anim Bar::FindAnim(nui::Game& game, const char* name) {
    const std::string path = std::string(kBarPane) + "/" + name;
    if (path.size() + 1 > kNameBytes || !game.Write(block_, path.c_str(), path.size() + 1)) return {};
    const auto a = game.Call(game.At(addr::kAnimFind), {layout_, block_, 0, 0, 0});
    return a ? AnimAt(game, *a) : Anim{};
}

Bar::Anim Bar::AnimAt(nui::Game& game, std::uint64_t anim) {
    std::uint64_t player = 0;
    if (anim == 0 || !ReadValue(game, anim + addr::kAnimPlayer, player) || player == 0) return {};
    const auto l = game.Call(game.At(addr::kAnimLastFrame), {player, 0, 0, 0, 0});
    const auto last = l ? static_cast<std::int32_t>(static_cast<std::uint32_t>(*l)) : 0;
    if (last <= 0) return {};
    return {anim, last};
}

// F14: the TraceGauge part named kBarPane on the parts list of layout's screen (the status screen's own find), 0 none.
std::uint64_t Bar::FindGauge(nui::Game& game, std::uint64_t layout) {
    if (layout == 0) return 0;
    static constexpr std::size_t kName = std::char_traits<char>::length(kBarPane) + 1;
    std::uint64_t screen = 0;
    if (!ReadValue(game, layout + addr::kLayoutScreen, screen) || screen == 0) return 0;
    const std::uint64_t head = screen + addr::kScreenParts;
    const std::uint64_t vtable = game.At(addr::kTraceGaugeVtable);
    std::uint64_t link = 0;
    if (!ReadValue(game, head + 8, link)) return 0;
    for (int i = 0; link != 0 && link != head && i < addr::kMaxParts; ++i) {
        const std::uint64_t part = link - addr::kPartLink;
        std::uint64_t vt = 0, name = 0;
        std::array<char, kName> text{};
        if (ReadValue(game, part, vt) && vt == vtable && ReadValue(game, part + addr::kPartName, name) && name != 0 &&
            game.Read(name, text.data(), text.size()) && std::string_view(text.data(), kName) ==
                                                              std::string_view(kBarPane, kName)) {
            return part;
        }
        if (!ReadValue(game, link + 8, link)) return 0;
    }
    return 0;
}

// The bar part's own layout (PaMpGauge_00's, kPathFind's out), 0 none.
std::uint64_t Bar::PartLayout(nui::Game& game) {
    const std::string path = std::string(kBarPane) + "/" + kBarFill;
    const std::uint64_t out = block_ + kNameBytes - 8;
    const std::uint64_t zero = 0;
    if (path.size() + 1 > kNameBytes - 8 || !game.Write(block_, path.c_str(), path.size() + 1) ||
        !game.Write(out, &zero, sizeof zero)) {
        return 0;
    }
    const auto n = game.Call(game.At(addr::kPathFind), {block_, layout_, out, 0, 0});
    std::uint64_t layout = 0;
    if (!n || *n == 0 || !ReadValue(game, out, layout) || layout == layout_) return 0;
    return layout;
}

void Bar::Find(nui::Game& game) {
    dead_ = true;
    if (block_ == 0) {
        const auto block = game.Call(game.At(nui::addr::kMalloc), {kNameBytes, 0, 0, 0, 0});
        if (!block || *block == 0) {
            Say("the game gave no memory: the numbers only");
            return;
        }
        block_ = *block;
    }
    const std::string name = kBarPane;
    const auto p = game.Write(block_, name.c_str(), name.size() + 1)
                       ? game.Call(game.At(fsa::kFindPane), {layout_, block_, 0, 0, 0})
                       : std::nullopt;
    if (!p || *p == 0) {
        Say(std::string("no ") + kBarPane + " (a pack before P5): the numbers only");
        return;
    }
    pane_ = *p;
    fill_ = FindAnim(game, kBarFill);
    bool own = false;
    if (fill_.anim != 0) {
        trace_ = FindAnim(game, kBarTrace);
    } else {
        // F14: the game makes the Functional animations in code, so the lookup does not list them: its TraceGauge.
        std::uint64_t gauge = FindGauge(game, layout_);
        if (gauge == 0) gauge = FindGauge(game, PartLayout(game));
        std::uint64_t fill = 0, trace = 0;
        if (gauge != 0 && ReadValue(game, gauge + addr::kGaugeFill, fill)) {
            fill_ = AnimAt(game, fill);
            if (ReadValue(game, gauge + addr::kGaugeTrace, trace)) trace_ = AnimAt(game, trace);
            own = fill_.anim != 0;
        }
    }
    if (fill_.anim == 0) {
        Say(std::string("no ") + kBarFill + " in " + kBarPane + ": the numbers only");
        return;
    }
    const Anim max = FindAnim(game, kBarMax);
    if (max.anim != 0) game.CallFloat(game.At(addr::kAnimStopAt), max.anim, static_cast<float>(max.last));
    Say(std::string(own ? "found its TraceGauge" : "found") + " (fill last frame " + std::to_string(fill_.last) +
        (trace_.anim ? ", trail" : ", no trail") +
        (max.anim ? ", length " + std::to_string(max.last) : ", no length") + ")");
    dead_ = false;
}

void Bar::Step(nui::Game& game, std::uint64_t layout, std::uint32_t xp, std::uint32_t need) {
    if (layout == 0) {
        if (layout_ != 0) Forget();
        return;
    }
    if (layout != layout_) {
        Forget();
        layout_ = layout;
        Find(game);
    }
    if (dead_) return;
    const float frame = BarFrame(xp, need, fill_.last);
    if (had_ && std::fabs(*had_ - frame) < 0.01f) return;
    if (!game.CallFloat(game.At(addr::kAnimStopAt), fill_.anim, frame)) {
        Say("the fill could not be stopped (no float calls): the numbers only");
        dead_ = true;
        return;
    }
    had_ = frame;
    if (trace_.anim != 0) game.CallFloat(game.At(addr::kAnimStopAt), trace_.anim, BarFrame(xp, need, trace_.last));
    if (!shown_ && game.Call(game.At(addr::kPaneShow), {pane_, 1, 0, 0, 0})) {
        shown_ = true;
        Say("shown");
    }
}

void Bar::Hide(nui::Game& game) {
    if (!shown_ || !game.Call(game.At(addr::kPaneShow), {pane_, 0, 0, 0, 0})) return;
    shown_ = false;
    had_.reset();   // (filled and shown again by the next Step)
}

// ---- the HUD's place ----

float Rise(std::optional<float> hearts_bottom, float scale) {
    if (!hearts_bottom || !std::isfinite(*hearts_bottom) || !(scale > 0.0f)) return 0.0f;
    // (in the layout's own units: Longshot's fit makes the root's place smaller with it, widescreen panes.rs placed)
    return std::max(0.0f, (*hearts_bottom - CoopPartyHud::kBlockGap) / scale - kHudTop);
}

void Place::Step(nui::Game& game, std::uint64_t layout, std::optional<float> hearts_bottom) {
    if (layout != layout_) layout_ = layout, root_ = 0, said_ = -1.0f;
    if (layout == 0) return;
    if (root_ == 0) {
        if (block_ == 0) block_ = game.Call(game.At(nui::addr::kMalloc), {kNameBytes, 0, 0, 0, 0}).value_or(0);
        const std::string name = kRootPane;
        if (block_ == 0 || !game.Write(block_, name.c_str(), name.size() + 1)) return;
        root_ = game.Call(game.At(fsa::kFindPane), {layout, block_, 0, 0, 0}).value_or(0);
        if (root_ == 0) return;
    }
    float m[12] = {}, at[2] = {};
    if (!game.Read(root_ + CoopPartyHud::addr::kPaneMatrix, m, sizeof m) ||
        !game.Read(root_ + CoopPartyHud::addr::kPaneXY, at, sizeof at)) {
        return;
    }
    // (its scale as drawn: Longshot fits this layout to a narrower picture as a menu; 0 before its first frame)
    if (!std::isfinite(m[4]) || m[4] < 0.25f || m[4] > 4.0f) return;
    const float rise = Rise(hearts_bottom, m[4]);
    if (std::fabs(at[1] - rise) < 0.5f || !CoopPartyHud::MovePane(game, root_, {at[0], rise})) return;
    if (std::fabs(said_ - rise) < 0.5f || lines_.size() >= 16) return;
    said_ = rise;
    char b[128];
    std::snprintf(b, sizeof b, "rogue: hud place: up %.0f (hearts down to %.0f, scale %.3f)", rise, *hearts_bottom, m[4]);
    lines_.push_back(b);
}

void StepParts(nui::Game& game, Place& place, Bar& bar, Icons& icons, bool wanted, std::uint64_t screen,
               std::uint64_t layout, std::optional<float> hearts_bottom, bool bar_on, std::uint32_t xp,
               std::uint32_t need, const SlotList& slots, std::uint64_t now_ms) {
    place.Step(game, wanted && screen != 0 ? layout : 0, hearts_bottom);
    if (wanted && screen == 0) {
        bar.Step(game, 0, 0, 0);
        icons.Drop();   // (not Step(0): that makes every picture object anew, and the game never frees them, fault 9d)
        return;
    }
    if (wanted && layout != 0 && !bar_on) {
        bar.Hide(game);   // (a text stands in its place)
    } else {
        bar.Step(game, wanted ? layout : 0, wanted ? xp : 0, wanted ? need : 0);
    }
    icons.Step(game, wanted ? layout : 0, slots, now_ms);
}

// ---- TextScreen ----

void TextScreen::Say(const std::string& line) {
    if (std::find(said_.begin(), said_.end(), line) != said_.end()) return;
    if (said_.size() < 64) said_.push_back(line);
    if (lines_.size() < 64) lines_.push_back("rogue: " + tag_ + " screen: " + line);
}

void TextScreen::LeaveAll(std::uint64_t now_ms) {
    for (auto& r : rot_) r.Leave(step_, now_ms);
    std::fill(set_.begin(), set_.end(), std::nullopt);
}

bool TextScreen::Find(nui::Game& game, std::uint64_t screen) {
    const std::uint64_t layout = nui::ScreenLayout(game, screen);
    if (layout == 0) return false;
    if (layout == layout_) return true;
    layout_ = layout;
    for (std::size_t i = 0; i < panes_.size(); ++i) {
        const std::string& n = panes_[i];
        pane_[i] = 0;
        if (n.size() + 1 > kNameBytes || !game.Write(block_, n.c_str(), n.size() + 1)) continue;
        const auto p = game.Call(game.At(fsa::kFindPane), {layout, block_, 0, 0, 0});
        std::uint32_t flags = 0;
        if (p && *p != 0 && ReadValue(game, *p + fsa::kPaneFlags, flags) &&
            ((flags >> 22) & 0xfu) == fsa::kTextPaneKind) {
            pane_[i] = *p;
        } else {
            Say("no text pane " + n);
        }
    }
    return true;
}

bool TextScreen::Set(nui::Game& game, std::size_t i, const std::string& text, std::uint64_t now_ms) {
    const auto free = rot_[i].Free(step_, now_ms);
    if (!free) return false;   // (no slot free yet: the old text stays a step longer)
    const std::string clean = nui::Clean(text, kTextBytes - 1);
    const std::uint64_t ref = block_ + kNameBytes + (i * kSlotsPerPane + *free) * kSlotBytes;
    nui::Ref r;
    r.text = ref + sizeof r;
    r.bytes = static_cast<std::uint32_t>(clean.size());
    std::uint64_t attrs = 0;
    ReadValue(game, pane_[i] + fsa::kPaneMsgAttrs, attrs);
    r.end = static_cast<std::int64_t>(attrs);
    if (!game.Write(r.text, clean.c_str(), clean.size() + 1) || !game.Write(ref, &r, sizeof r) ||
        !game.Call(game.At(fsa::kPaneSetMsg), {pane_[i], ref, 0, 0, 0}).has_value()) {
        Say("text " + panes_[i] + " not set");
        return false;
    }
    rot_[i].Shows(*free, step_, now_ms);
    return true;
}

void TextScreen::Step(nui::Game& game, std::uint64_t screen, const std::optional<std::vector<std::string>>& texts,
                      std::uint64_t now_ms) {
    ++step_;
    if (!texts) {
        if (open_) {
            open_ = false;
            // kept-screen-close-0153: never the screen we opened: this step does not run while a load or the title is up,
            // and the title frees every play screen (ScreenLive says yes for any address once the HUD runs again).
            // `screen` is the one CoopRogueScreens::Lifetime found since; not found yet (0): closed once it is.
            close_due_ = true;
            open_screen_ = 0;
            LeaveAll(now_ms);
            lines_.push_back("rogue: " + tag_ + " screen: closed");
        }
        if (close_due_ && screen != 0) {
            close_due_ = false;
            if (nui::ScreenLive(screen) && UpOrAsked(game, screen)) {
                CallSlot(game, screen, nui::addr::kSlotClose, ~0ull);
            }
        }
        return;
    }
    if (screen == 0) {   // (not made yet, or a load: shown when it is there)
        open_screen_ = 0;   // (found again: perhaps another at the same address, so its panes are looked up again)
        return;
    }
    if (block_ == 0) {
        const auto block = game.Call(game.At(nui::addr::kMalloc), {BlockBytes(), 0, 0, 0, 0});
        if (!block || *block == 0) {
            Say("the game gave no memory");
            return;
        }
        block_ = *block;
    }
    const bool opening = !open_ || screen != open_screen_;
    if (screen != open_screen_) {
        layout_ = 0;
        LeaveAll(now_ms);
    }
    if (!Find(game, screen)) {
        Say("its layout is not readable");
        return;
    }
    for (std::size_t i = 0; i < panes_.size() && i < texts->size(); ++i) {
        if (pane_[i] == 0 || set_[i] == (*texts)[i]) continue;
        if (Set(game, i, (*texts)[i], now_ms)) set_[i] = (*texts)[i];
    }
    if (opening) {
        if (!UpOrAsked(game, screen) && !CallSlot(game, screen, nui::addr::kSlotOpen, mode_)) {
            Say("open failed");
            return;
        }
        open_ = true;
        close_due_ = false;
        open_screen_ = screen;
        lines_.push_back("rogue: " + tag_ + " screen: opened");
    }
}

}  // namespace CoopRogueHud
