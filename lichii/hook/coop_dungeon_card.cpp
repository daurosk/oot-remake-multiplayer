// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_dungeon_card.h"

#include <algorithm>
#include <cstdio>

namespace CoopDungeonCard {
namespace {

void Put(std::vector<std::uint8_t>& out, std::uint32_t v, int bytes) {
    for (int i = 0; i < bytes; ++i) {
        out.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
    }
}

std::uint32_t Get(std::span<const std::uint8_t> in, std::size_t at, int bytes) {
    std::uint32_t v = 0;
    for (int i = 0; i < bytes; ++i) {
        v |= static_cast<std::uint32_t>(in[at + static_cast<std::size_t>(i)]) << (8 * i);
    }
    return v;
}

std::uint16_t Add(std::uint16_t a, std::uint32_t b) {
    return static_cast<std::uint16_t>(std::min<std::uint64_t>(std::uint64_t{a} + b, 0xffff));
}

std::string Clock(std::uint32_t seconds) {
    char out[24];
    std::snprintf(out, sizeof out, "%u:%02u", static_cast<unsigned>(seconds / 60), static_cast<unsigned>(seconds % 60));
    return out;
}

std::string Title(const Deeds& d, const Deeds& top, std::string (*tr)(const char*)) {
    struct Kind {
        std::uint16_t Deeds::*field;
        const char* title;
        const char* unit;
    };
    static constexpr Kind kKinds[] = {{&Deeds::revives, "Guardian", "revives"},
                                      {&Deeds::hits, "Sharp eye", "hits"},
                                      {&Deeds::pots, "Pot breaker", "pots"}};
    const auto say = [&](const Kind& k) {
        return tr(k.title) + ": " + std::to_string(d.*k.field) + " " + tr(k.unit);
    };
    // The one they led in; else what they did; else they were there.
    for (const Kind& k : kKinds) {
        if (d.*k.field != 0 && d.*k.field == top.*k.field) {
            return say(k);
        }
    }
    for (const Kind& k : kKinds) {
        if (d.*k.field != 0) {
            return say(k);
        }
    }
    return tr("Explorer");
}

}  // namespace

std::vector<std::uint8_t> Encode(const Deeds& d) {
    std::vector<std::uint8_t> out{kVersion, d.room};
    Put(out, d.hits, 2);
    Put(out, d.revives, 2);
    Put(out, d.pots, 2);
    Put(out, d.enemies, 2);
    Put(out, d.seconds, 4);
    return out;
}

std::optional<Deeds> Decode(std::span<const std::uint8_t> bytes) {
    if (bytes.size() != kSize || bytes[0] != kVersion || bytes[1] > 7) {
        return std::nullopt;
    }
    Deeds d;
    d.room = bytes[1];
    d.hits = static_cast<std::uint16_t>(Get(bytes, 2, 2));
    d.revives = static_cast<std::uint16_t>(Get(bytes, 4, 2));
    d.pots = static_cast<std::uint16_t>(Get(bytes, 6, 2));
    d.enemies = static_cast<std::uint16_t>(Get(bytes, 8, 2));
    d.seconds = Get(bytes, 10, 4);
    return d;
}

Lines Build(std::uint8_t room, std::span<const Player> players, std::uint32_t chests,
            std::string (*tr)(const char*)) {
    Deeds top;
    for (const Player& p : players) {
        if (p.deeds && p.deeds->room == room) {
            top.hits = std::max(top.hits, p.deeds->hits);
            top.revives = std::max(top.revives, p.deeds->revives);
            top.pots = std::max(top.pots, p.deeds->pots);
            top.enemies = std::max(top.enemies, p.deeds->enemies);
            top.seconds = std::max(top.seconds, p.deeds->seconds);
        }
    }
    Lines out;
    out.head = tr("Dungeon cleared") + " - " + Clock(top.seconds);
    for (const Player& p : players) {
        out.players.emplace_back(p.name, p.deeds && p.deeds->room == room ? Title(*p.deeds, top, tr) : "-");
    }
    out.foot = tr("Enemies") + " " + std::to_string(top.enemies) + "   " + tr("Chests") + " " + std::to_string(chests);
    return out;
}

void Card::Frame(const In& in) {
    const std::uint64_t dt = last_ms_ != 0 && in.now_ms > last_ms_ ? in.now_ms - last_ms_ : 0;
    last_ms_ = in.now_ms;
    at_boss_ = in.at_boss;
    const auto dead = [&](std::uint8_t room) {
        return std::find(in.beaten.begin(), in.beaten.end(), room) != in.beaten.end();
    };
    // The host loaded a save from before that boss: the dungeon starts anew (a card still up ends first).
    std::erase_if(dungeons_, [&](const auto& e) { return e.second.carded && !dead(e.first); });
    const auto room = in.trial ? std::nullopt : in.room;  // (a run's arena is not a visit to its dungeon)
    if (room) {
        const auto [it, first] = dungeons_.try_emplace(*room);
        Dungeon& d = it->second;
        if (first) {
            d.deeds.room = *room;
            d.carded = dead(*room);
        }
        if (!d.carded && due_ != room) {
            d.ms += first ? 0 : dt;  // (what passed before we came in is not ours)
            d.deeds.seconds = static_cast<std::uint32_t>(d.ms / 1000);
            d.deeds.hits = Add(d.deeds.hits, in.hits);
            d.deeds.revives = Add(d.deeds.revives, in.revives);
            d.deeds.pots = Add(d.deeds.pots, in.pots);
            d.deeds.enemies = Add(d.deeds.enemies, in.enemies);
        }
        d.chests = std::max(d.chests, in.chests);
    }
    for (auto& [number, d] : dungeons_) {
        if (d.carded || due_ == number || !dead(number)) {
            continue;
        }
        if (d.ms < kJoinMs) {
            d.carded = true;  // told to us as we came in: it fell before
        } else if (!due_) {
            due_ = number;
            due_ms_ = in.now_ms;
            shown_ms_ = 0;
            last_show_ms_ = 0;
            ours_ = d.deeds;
        }
    }
}

std::uint32_t Card::Chests() const {
    const auto it = due_ ? dungeons_.find(*due_) : dungeons_.end();
    return it == dungeons_.end() ? 0 : it->second.chests;
}

std::optional<std::size_t> Card::Show(std::uint64_t now_ms, bool held, bool close, std::size_t players) {
    if (!due_) {
        return std::nullopt;
    }
    if (held || at_boss_ || now_ms < due_ms_ + kSettleMs) {
        last_show_ms_ = 0;
        return std::nullopt;
    }
    if (last_show_ms_ != 0 && now_ms > last_show_ms_) {
        shown_ms_ += now_ms - last_show_ms_;
    }
    last_show_ms_ = now_ms;
    const std::size_t pages = std::max<std::size_t>(1, (players + kPlayersPerPage - 1) / kPlayersPerPage);
    if (close || shown_ms_ >= std::max(kShownMs, pages * kPageMs)) {
        dungeons_[*due_].carded = true;
        due_.reset();
        return std::nullopt;
    }
    return std::min<std::size_t>(shown_ms_ / kPageMs % pages, pages - 1);
}

void Card::Clear() {
    *this = Card{};
}

}  // namespace CoopDungeonCard
