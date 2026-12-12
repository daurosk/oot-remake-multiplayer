// SPDX-License-Identifier: GPL-3.0-or-later
//
// design-battle-stance-per-player-0142 P0: the log-only probe of the game's "in battle" state: coop_stance_probe.h.
#include "coop_stance_probe.h"

#include <array>
#include <cinttypes>
#include <cmath>
#include <cstdio>
#include <utility>

namespace CoopStanceProbe {

namespace {

template <class T>
bool Get(const Reader& read, std::uint64_t address, T& out) {
    return address != 0 && read(address, &out, sizeof out);
}

std::string NameAt(const Reader& read, std::uint64_t actor) {
    std::uint64_t at = 0;
    if (!Get(read, actor + addr::kActorName, at) || at == 0) {
        return "?";
    }
    std::string name;
    for (std::uint64_t i = 0; i < 80; ++i) {
        char c = 0;
        if (!read(at + i, &c, 1) || c == 0) {
            break;
        }
        name.push_back(c);
    }
    return name.empty() ? "?" : name;
}

std::optional<std::array<float, 3>> PositionOf(const Reader& read, std::uint64_t actor) {
    std::array<float, 3> p{};
    if (actor == 0 || !read(actor + addr::kActorPosition, p.data(), sizeof p)) {
        return std::nullopt;
    }
    return p;
}

std::string Hex(std::uint64_t v) {
    char text[24];
    std::snprintf(text, sizeof text, "0x%" PRIx64, v);
    return text;
}

}  // namespace

bool OthersOnly(const std::vector<Listed>& listed) {
    if (listed.empty()) {
        return false;
    }
    for (const Listed& l : listed) {
        const Fight* f = l.fight;
        if (f == nullptr || !f->ours.has_value() || *f->ours || f->targeting_us || f->boss) {
            return false;
        }
    }
    return true;
}

const Listed* Nearest(const Look& look) {
    const Listed* best = nullptr;
    for (const Listed& l : look.listed) {
        if (best == nullptr || (l.distance >= 0.0f && (best->distance < 0.0f || l.distance < best->distance))) {
            best = &l;
        }
    }
    return best;
}

std::string LookText(const Look& look) {
    if (!look.read) {
        return "not read";
    }
    std::string text = std::string("ready=") + (look.ready ? "1" : "0");
    const Listed* n = Nearest(look);
    if (n == nullptr) {
        return text + " nearest fighting none (list " + std::to_string(look.count) + ")";
    }
    text += " nearest fighting " + n->name;
    if (n->distance >= 0.0f) {
        char d[24];
        std::snprintf(d, sizeof d, " %.1f m", static_cast<double>(n->distance));
        text += d;
    }
    const Fight* f = n->fight;
    if (f == nullptr) {
        text += " (not on the walk)";
    } else {
        text += " owner " + (f->owner ? std::to_string(*f->owner) : std::string("?"));
        text += std::string(" ours=") + (!f->ours ? "?" : *f->ours ? "1" : "0");
        text += std::string(" targeting_us=") + (f->targeting_us ? "1" : "0");
        if (f->boss) {
            text += " boss";
        }
    }
    std::size_t on_walk = 0;
    for (const Listed& l : look.listed) {
        on_walk += l.fight != nullptr ? 1 : 0;
    }
    text += "; list " + std::to_string(look.count) + ", read " + std::to_string(look.listed.size()) + ", on the walk " +
            std::to_string(on_walk);
    if (look.others_only) {
        text += "; only others' copies hold it";
    }
    return text;
}

Look ReadLook(const Reader& read, std::uint64_t main_base, std::uint64_t link, const std::vector<Fight>& fights) {
    Look look;
    std::uint64_t holder = 0;
    std::uint32_t state = 0;
    if (!Get(read, main_base + addr::kBattleHolder, holder) || holder == 0 ||
        !Get(read, holder + addr::kBattleState, state)) {
        return look;
    }
    look.read = true;
    look.ready = state == 1;
    std::int32_t offset = 0;
    std::uint64_t node = 0;
    if (!Get(read, holder + addr::kBattleListCount, look.count) ||
        !Get(read, holder + addr::kBattleNodeOffset, offset) || !Get(read, holder + addr::kBattleListHead, node)) {
        return look;
    }
    const auto at = PositionOf(read, link);
    for (std::size_t i = 0; node != 0 && i < kMaxListed; ++i) {
        Listed l;
        l.actor = node - static_cast<std::uint64_t>(static_cast<std::int64_t>(offset));
        l.name = NameAt(read, l.actor);
        if (const auto p = PositionOf(read, l.actor); p && at) {
            const float dx = (*p)[0] - (*at)[0], dy = (*p)[1] - (*at)[1], dz = (*p)[2] - (*at)[2];
            l.distance = std::sqrt(dx * dx + dy * dy + dz * dz);
        }
        for (const Fight& f : fights) {
            if (f.actor == l.actor) {
                l.fight = &f;
                break;
            }
        }
        look.listed.push_back(std::move(l));
        if (!Get(read, node, node)) {  // {next, prev}
            break;
        }
    }
    look.others_only = look.ready && OthersOnly(look.listed);
    return look;
}

void Probe::Publish(std::vector<Fight> fights, std::uint64_t now_ms) {
    std::lock_guard lock(mutex_);
    fights_ = std::move(fights);
    published_ms_ = fights_.empty() ? 0 : now_ms;
}

void Probe::Frame(const Reader& read, std::uint64_t main_base, std::uint64_t link, std::uint64_t now_ms) {
    std::lock_guard lock(mutex_);
    if (published_ms_ == 0 || now_ms < published_ms_ || now_ms - published_ms_ > kFreshMs) {
        return;  // not in a session (or the walk stalled): nothing read
    }
    if (!site_ok_) {
        std::uint32_t a = 0, b = 0;
        if (!Get(read, main_base + addr::kStanceRead, a) || !Get(read, main_base + addr::kStanceTest, b)) {
            return;  // main not readable yet
        }
        site_ok_ = a == kStanceReadWord && b == kStanceTestWord;
        lines_.push_back(*site_ok_ ? "the battle state's read site main+" + Hex(addr::kStanceRead) +
                                         " is this build's: the state is looked at while a session's walk runs"
                                   : "the battle state's read site main+" + Hex(addr::kStanceRead) + " reads " +
                                         Hex(a) + " " + Hex(b) + ", not " + Hex(kStanceReadWord) + " " +
                                         Hex(kStanceTestWord) + ": another build, nothing is looked at");
    }
    if (!*site_ok_) {
        return;
    }
    // The line first, so each line counts the looks of one kLineMs window: [line_ms_, line_ms_ + kLineMs).
    if (line_ms_ == 0) {
        line_ms_ = now_ms;
    }
    if (now_ms - line_ms_ >= kLineMs) {
        line_ms_ = now_ms;
        if (counts_.ready > 0) {
            std::string text = "stance: " + std::to_string(counts_.ready) + " of " + std::to_string(counts_.looks) +
                               " looks in battle, " + std::to_string(counts_.others_only) +
                               " held only by others' copies (targeting_us=0); last: " + last_ready_;
            if (!last_others_.empty() && last_others_ != last_ready_) {
                text += "; last others-only: " + last_others_;
            }
            lines_.push_back(std::move(text));
        }
        counts_ = {};
        last_ready_.clear();
        last_others_.clear();
    }
    if (now_ms - looked_ms_ >= kLookMs) {
        looked_ms_ = now_ms;
        const Look look = ReadLook(read, main_base, link, fights_);
        if (look.read) {
            ++counts_.looks;
            if (look.ready) {
                ++counts_.ready;
                last_ready_ = LookText(look);
            }
            if (look.others_only) {
                ++counts_.others_only;
                last_others_ = LookText(look);
            }
        }
    }
}

std::vector<std::string> Probe::TakeLines() {
    std::lock_guard lock(mutex_);
    return std::exchange(lines_, {});
}

Probe::Counts Probe::GetCounts() const {
    std::lock_guard lock(mutex_);
    return counts_;
}

void Probe::Reset() {
    std::lock_guard lock(mutex_);
    fights_.clear();
    published_ms_ = 0;
    site_ok_.reset();
    looked_ms_ = 0;
    line_ms_ = 0;
    counts_ = {};
    last_ready_.clear();
    last_others_.clear();
    lines_.clear();
}

Probe& TheProbe() {
    static Probe probe;
    return probe;
}

}  // namespace CoopStanceProbe
