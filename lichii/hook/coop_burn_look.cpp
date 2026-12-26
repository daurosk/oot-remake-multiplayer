// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_burn_look.h"

#include <algorithm>
#include <array>
#include <cstring>

#include "coop_puppet.h"
#include "coop_puppet_sound.h"

namespace CoopBurnLook {

namespace {

namespace sa = CoopPuppetSound::addr;

static_assert(sizeof(kKey) <= Look::kTextMax);
static_assert(Look::kKeyCell >= Look::kText + Look::kTextMax && Look::kAsset >= Look::kKeyCell + 8 &&
              Look::kFind >= Look::kAsset + 8 && Look::kHandles >= Look::kFind + 0x10);

template <typename T>
bool Read(CoopPuppet::Guest& guest, std::uint64_t address, T& out) {
    return address != 0 && guest.Read(address, &out, sizeof(out));
}

std::uint64_t Read64(CoopPuppet::Guest& guest, std::uint64_t address) {
    std::uint64_t v = 0;
    return Read(guest, address, v) ? v : 0;
}

// The actor's xlink holder ([[actor + 0x270] + 0x68], the start's x0; its ELink user at +0x70); 0 when unreadable.
std::uint64_t XLinkOf(CoopPuppet::Guest& guest, std::uint64_t actor) {
    const std::uint64_t parts = Read64(guest, actor + sa::kActorParts);
    return parts != 0 ? Read64(guest, parts + sa::kPartsXLink) : 0;
}

// Empty handles, as the game's own: s8 pool 0xff, s16 index 0xffff at +2, serial 0 (the ELink half and the SLink half).
bool FreshHandles(CoopPuppet::Guest& guest, std::uint64_t at) {
    std::array<std::uint8_t, Look::kHandleSize> h{};
    h[0] = 0xff;
    h[2] = h[3] = 0xff;
    h[8] = 0xff;
    h[0xa] = h[0xb] = 0xff;
    return guest.Write(at, h.data(), h.size());
}

}  // namespace

std::uint64_t LiveEvent(CoopPuppet::Guest& guest, std::uint64_t handle, std::uint64_t main_base) {
    std::int8_t pool = -1;
    std::int16_t index = -1;
    std::uint32_t serial = 0, live = 0;
    if (main_base == 0) return 0;
    if (!Read(guest, handle, pool) || !Read(guest, handle + 2, index) || !Read(guest, handle + 4, serial) ||
        pool < 0 || index < 0) {
        return 0;
    }
    const std::uint64_t at = 8 * static_cast<std::uint64_t>(pool);
    const std::uint64_t bases = Read64(guest, main_base + addr::kPoolBases);
    const std::uint64_t strides = Read64(guest, main_base + addr::kPoolStrides);
    const std::uint64_t base = bases != 0 ? Read64(guest, bases + at) : 0;
    const std::uint64_t stride = strides != 0 ? Read64(guest, strides + at) : 0;
    const std::uint64_t event = base + stride * static_cast<std::uint64_t>(index);
    return base != 0 && stride != 0 && Read(guest, event + addr::kEventSerial, live) && live == serial ? event : 0;
}

bool RealFire(CoopPuppet::Guest& guest, std::uint64_t actor, std::uint64_t main_base) {
    const std::uint64_t parts = Read64(guest, actor + sa::kActorParts);
    const std::uint64_t chem = parts != 0 ? Read64(guest, parts + addr::kPartsChemistry) : 0;
    if (main_base == 0 || chem == 0 || Read64(guest, chem + addr::kChemActor) != actor) return false;
    return LiveEvent(guest, chem + addr::kChemHandle, main_base) != 0;
}

std::string_view SideName(Side s) {
    return s == Side::owner ? "owner" : "copy";
}

std::string_view WhyName(Why w) {
    switch (w) {
    case Why::ended: return "ended";
    case Why::gone: return "gone";
    case Why::all: return "all";
    case Why::real: return "real";
    }
    return "?";
}

Look::Listed Look::List(std::uint64_t actor, Side side, std::string name, std::uint64_t now_ms) {
    std::lock_guard lock(mutex_);
    return ListLocked(actor, side, std::move(name), now_ms);
}

Look::Listed Look::ListLocked(std::uint64_t actor, Side side, std::string name, std::uint64_t now_ms) {
    if (actor == 0) return Listed::refused;
    if (refused_.contains(name)) return Listed::refused;
    for (Body& b : bodies_) {
        if (b.actor == actor) {
            return Listed::again;
        }
    }
    if (bodies_.size() >= kMaxBodies) return Listed::full;
    std::array<bool, kMaxBodies> used{};
    for (const Body& b : bodies_) used[b.slot] = true;
    Body b;
    b.actor = actor;
    b.side = side;
    b.name = std::move(name);
    b.slot = static_cast<std::size_t>(std::find(used.begin(), used.end(), false) - used.begin());
    b.listed_ms = now_ms;
    bodies_.push_back(std::move(b));
    return Listed::ok;
}

std::size_t Look::Copies(const std::vector<std::pair<std::uint64_t, std::string>>& worn, std::uint64_t now_ms) {
    std::lock_guard lock(mutex_);
    std::set<std::uint64_t> now;
    std::size_t full = 0;
    for (const auto& [actor, name] : worn) {
        now.insert(actor);
        if (!copies_seen_.contains(actor) && ListLocked(actor, Side::copy, name, now_ms) == Listed::full) ++full;
    }
    copies_seen_ = std::move(now);
    return full;
}

void Look::EndAll(Side side) {
    std::lock_guard lock(mutex_);
    (side == Side::owner ? end_owner_ : end_copy_) = true;
    if (side == Side::copy) copies_seen_.clear();
}

bool Look::Busy() {
    std::lock_guard lock(mutex_);
    return !bodies_.empty() || pending_ != Pending::none;
}

std::size_t Look::Bodies() {
    std::lock_guard lock(mutex_);
    return bodies_.size();
}

std::uint64_t Look::Block() {
    std::lock_guard lock(mutex_);
    return block_;
}

void Look::Line(const Say& say, const std::string& text) {
    if (!say || lines_ >= kMaxLines) return;
    ++lines_;
    say(text);
}

std::string Look::Head(const Body& b) const {
    return "burn look: " + (b.name.empty() ? std::string("an enemy") : b.name) + " side=" + std::string(SideName(b.side));
}

// A new frame (reads only): the bit rule and the ends asked.
void Look::Frame(std::uint64_t now_ms, const Facts& facts, const Say& say) {
    for (auto it = bodies_.begin(); it != bodies_.end();) {
        Body& b = *it;
        const bool end = b.side == Side::owner ? end_owner_ : end_copy_;
        if (b.step == Step::stop) {
            ++it;
            continue;
        }
        if (end) {
            if (b.step == Step::on) {
                b.step = Step::stop;
                b.why = Why::all;
                ++it;
            } else {
                it = bodies_.erase(it);  // (no flame yet: nothing to stop)
            }
            continue;
        }
        const bool present = facts.present && facts.present(b.actor);
        if (b.step == Step::on) {
            if (!present) {
                b.step = Step::stop;
                b.why = Why::gone;
            } else if (!(facts.burning && facts.burning(b.actor) == std::optional<bool>(true))) {
                b.step = Step::stop;
                b.why = Why::ended;
            } else if (facts.real_fire && facts.real_fire(b.actor)) {
                b.step = Step::stop;   // (it caught fire for real after our start: the game's flame alone)
                b.why = Why::real;
            }
            ++it;
            continue;
        }
        if (!present) {
            it = bodies_.erase(it);  // (gone before its flame: nothing started)
            continue;
        }
        if (b.step == Step::wait) {
            if (facts.burning && facts.burning(b.actor) == std::optional<bool>(true)) {
                b.step = Step::search;
            } else if (now_ms - std::min(now_ms, b.listed_ms) > kWaitMs) {
                Line(say, Head(b) + ": its Burning never came on within " + std::to_string(kWaitMs) + " ms: no flame");
                it = bodies_.erase(it);
                continue;
            }
        }
        ++it;
    }
    end_owner_ = end_copy_ = false;
}

std::optional<CoopPuppet::Call> Look::CallFor(CoopPuppet::Guest& guest, Body& b, std::uint64_t main_base,
                                              const Say& say) {
    CoopPuppet::Call c;
    const std::uint64_t handles = block_ + kHandles + kHandleSize * b.slot;
    if (b.step == Step::stop) {
        c.function = main_base + addr::kStop;
        c.x[0] = handles;
        c.x[1] = ~std::uint64_t{0};   // (w1 = -1, as the chemistry's own stop)
        pending_ = Pending::stop;
        pending_actor_ = b.actor;
        return c;
    }
    // Every other step reads the enemy's own effect user first (the same guards as the swap effect's calls): none, or no
    // asset accessor, and no call is made.
    const std::uint64_t xlink = XLinkOf(guest, b.actor);
    const std::uint64_t user = xlink != 0 ? Read64(guest, xlink + sa::kXLinkEffectUser) : 0;
    const std::uint64_t resource = user != 0 ? Read64(guest, user + sa::kUserResource) : 0;
    const std::uint64_t accessor = resource != 0 ? Read64(guest, resource + sa::kResourceAccessor) : 0;
    if (accessor == 0) {
        Line(say, Head(b) + ": no effect user (or asset accessor) to play on: no flame");
        b.step = Step::wait;   // (erased by the caller)
        b.actor = 0;
        return std::nullopt;
    }
    switch (b.step) {
    case Step::search: {
        const std::uint64_t zero = 0;
        if (!guest.Write(block_ + kAsset, &zero, sizeof zero)) return std::nullopt;
        c.function = main_base + addr::kSearchAsset;
        c.x[0] = accessor;
        c.x[1] = block_ + kAsset;
        c.x[2] = block_ + kText;
        pending_ = Pending::search;
        break;
    }
    case Step::find:
        if (!FreshHandles(guest, block_ + kFind)) return std::nullopt;
        c.function = main_base + addr::kFindPlaying;
        c.x[0] = user;
        c.x[1] = block_ + kFind;
        c.x[2] = block_ + kText;
        pending_ = Pending::find;
        break;
    case Step::start:
        if (!FreshHandles(guest, handles)) return std::nullopt;
        c.function = main_base + addr::kStart;
        c.x[0] = xlink;
        c.x[1] = block_ + kKeyCell;
        c.x[2] = handles;
        c.x[3] = 2;
        pending_ = Pending::start;
        break;
    default:
        return std::nullopt;
    }
    pending_actor_ = b.actor;
    return c;
}

std::optional<CoopPuppet::Call> Look::Next(CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                           std::uint64_t now_ms, std::uint64_t main_base, const Facts& facts,
                                           const Say& say) {
    std::lock_guard lock(mutex_);
    const Pending was = std::exchange(pending_, Pending::none);
    if (was == Pending::none && bodies_.empty()) {
        end_owner_ = end_copy_ = false;
        return std::nullopt;   // idle: no read, no call
    }
    const auto body = std::find_if(bodies_.begin(), bodies_.end(), [&](const Body& b) { return b.actor == pending_actor_; });
    const bool have = was != Pending::none && was != Pending::malloc && body != bodies_.end();
    switch (was) {
    case Pending::malloc: {
        std::array<std::uint8_t, kBlockSize> clean{};
        std::memcpy(clean.data() + kText, kKey, sizeof kKey);
        const std::uint64_t key_at = result + kText;
        std::memcpy(clean.data() + kKeyCell, &key_at, sizeof key_at);
        block_ = result != 0 && guest.Write(result, clean.data(), clean.size()) ? result : 0;
        if (block_ == 0) return std::nullopt;   // (no memory: next frame)
        break;
    }
    case Pending::search:
        if (have) {
            if ((result & 1) != 0 && Read64(guest, block_ + kAsset) != 0) {
                body->step = Step::find;
            } else {
                refused_.insert(body->name);
                Line(say, Head(*body) + " has no " + kKey + ": burn refused");
                bodies_.erase(body);
            }
        }
        break;
    case Pending::find:
        if (have) {
            if ((result & 1) != 0) {
                Line(say, Head(*body) + ": its own " + kKey + " already plays (a real fire): left alone");
                bodies_.erase(body);
            } else {
                body->step = Step::start;
            }
        }
        break;
    case Pending::start:
        if (have) {
            const std::uint64_t handles = block_ + kHandles + kHandleSize * body->slot;
            std::int16_t elink = -1, slink = -1;
            Read(guest, handles + 2, elink);
            Read(guest, handles + 0xa, slink);
            if (elink != -1) {
                body->step = Step::on;
                body->on_ms = now_ms;
                Line(say, Head(*body) + " on (" + kKey + ")");
            } else {
                // Handles unchanged = no flame: said once for the kind, never asked again (a sound alone is stopped).
                refused_.insert(body->name);
                Line(say, Head(*body) + ": the start gave no effect handle: no flame (not asked again for this kind)");
                if (slink != -1) {
                    body->step = Step::stop;
                    body->why = Why::ended;
                    body->on_ms = now_ms;
                } else {
                    bodies_.erase(body);
                }
            }
        }
        break;
    case Pending::stop:
        if (have) {
            Line(say, Head(*body) + " off after " + std::to_string(now_ms - std::min(now_ms, body->on_ms)) +
                          " ms why=" + std::string(WhyName(body->why)));
            bodies_.erase(body);
        }
        break;
    case Pending::none:
        break;
    }
    if (!after_call) {
        calls_ = 0;
        Frame(now_ms, facts, say);
    }
    if (main_base == 0 || bodies_.empty() || calls_ >= kCallsPerFrame) {
        return std::nullopt;
    }
    const bool any_call = std::any_of(bodies_.begin(), bodies_.end(), [](const Body& b) {
        return b.step != Step::wait && b.step != Step::on;
    });
    if (!any_call) return std::nullopt;
    if (block_ == 0) {
        if (after_call) return std::nullopt;
        CoopPuppet::Call c;
        c.function = main_base + CoopPuppet::addr::kMalloc;
        c.x[0] = kBlockSize;
        pending_ = Pending::malloc;
        ++calls_;
        return c;
    }
    for (auto it = bodies_.begin(); it != bodies_.end();) {
        if (it->step == Step::wait || it->step == Step::on) {
            ++it;
            continue;
        }
        auto c = CallFor(guest, *it, main_base, say);
        if (c) {
            ++calls_;
            return c;
        }
        it = it->actor == 0 ? bodies_.erase(it) : std::next(it);   // (no effect user: dropped; a failed write: next frame)
    }
    return std::nullopt;
}

Look& TheLook() {
    static Look l;
    return l;
}

}  // namespace CoopBurnLook
