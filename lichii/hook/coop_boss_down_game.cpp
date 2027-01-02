// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_boss_down_game.h"

#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <utility>

#include "coop_boss_aim.h"
#include "coop_boss_down.h"
#include "coop_dbno_game.h"
#include "coop_every.h"
#include "coop_hv_mode.h"
#include "coop_hv_side_game.h"
#include "coop_puppet.h"

#include "common/logging.h"

namespace CoopBossDown {

namespace {
// The places the others send (NoteSentPlaces: the object walk), for the bosses' own thread too.
struct Sent {
    std::mutex mutex;
    std::map<std::uint8_t, coop::protocol::Vec3> places;
    std::uint64_t at_us = 0;
};
Sent& TheSent() {
    static Sent sent;
    return sent;
}
constexpr std::uint64_t kSentFreshUs = 2'000'000;

struct Others {
    std::map<std::uint8_t, coop::protocol::Vec3> places;
    std::uint32_t no_body = 0;  // of those: nobody a boss here could aim at
};
Others OthersHere() {
    std::map<std::uint8_t, coop::protocol::Vec3> sent, bodies;
    {
        Sent& now = TheSent();
        std::lock_guard lock(now.mutex);
        if (CoopEvery::NowUs() - now.at_us < kSentFreshUs) sent = now.places;
    }
    for (std::uint8_t p = 1; p <= coop::protocol::kMaxPlayers; ++p) {
        if (const auto at = CoopPuppet::FightCandidatePlace(p)) bodies.emplace(p, *at);
    }
    Others out;
    out.places = OtherPlaces(std::move(sent), bodies, CoopBossAim::TheBoard().Self());
    for (const auto& [p, at] : out.places) {
        if (!bodies.contains(p)) out.no_body |= 1u << p;
    }
    return out;
}
}  // namespace

void NoteSentPlaces(std::map<std::uint8_t, coop::protocol::Vec3> places) {
    Sent& sent = TheSent();
    std::lock_guard lock(sent.mutex);
    sent.places = std::move(places);
    sent.at_us = CoopEvery::NowUs();
}

bool AnotherUpNear(const coop::protocol::Vec3& boss_at) {
    const Others others = OthersHere();
    const std::uint16_t up = UpNear(boss_at, others.places, CoopPuppet::UnfightablePlayers());
    static std::uint16_t said = 0;  // (the object walk's thread only)
    static std::uint32_t lines = 0;
    const auto by_place = static_cast<std::uint16_t>(up & (others.no_body >> 1));
    if (const auto fresh = static_cast<std::uint16_t>(by_place & ~std::exchange(said, by_place)); fresh != 0) {
        for (std::uint8_t p = 1; p <= coop::protocol::kMaxPlayers; ++p) {
            if ((fresh >> (p - 1) & 1u) != 0 && (++lines <= 64 || lines % 100 == 0)) {
                LOG_INFO(Core, "coop: bosses: P{} counts in the boss's fight by the place they send (no body to aim at: {})", p,
                         CoopPuppet::FightOutWhy(p));
            }
        }
    }
    return up != 0;
}

std::uint16_t PlayersUpNear(const coop::protocol::Vec3& boss_at, const std::optional<coop::protocol::Vec3>& our_link) {
    std::map<std::uint8_t, coop::protocol::Vec3> places = OthersHere().places;
    const std::uint32_t unfightable = CoopPuppet::UnfightablePlayers();
    std::uint32_t out = 0;
    const std::uint8_t self = CoopBossAim::TheBoard().Self();
    const bool sides = CoopHvMode::InForce().on;
    if (our_link && self != 0) places[self] = *our_link;
    for (std::uint8_t p = 1; p <= coop::protocol::kMaxPlayers; ++p) {
        const bool up = p == self ? CoopDbno::OurState() == CoopDbno::State::up : (unfightable >> p & 1u) == 0;
        const bool villain = sides && (p == self ? CoopHvSideGame::MySide() : CoopHvSideGame::SideOf(p)) ==
                                          coop::protocol::HvSide::villain;
        if (!up || villain) out |= 1u << p;
    }
    return UpNear(boss_at, places, out);
}

bool IsHitReaction(std::string_view animation) { return animation.find("Damage") != std::string_view::npos; }

}  // namespace CoopBossDown
