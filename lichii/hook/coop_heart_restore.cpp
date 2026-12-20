// SPDX-License-Identifier: GPL-3.0-or-later
// The host's heart check at its save load (coop_heart_restore.h). No emulator code.
#include "coop_heart_restore.h"

#include <algorithm>

#include "coop/host/game_items.hpp"

namespace CoopHeartRestore {

namespace {

using coop::protocol::FlagEntry;
using coop::protocol::FlagKey;
using coop::protocol::FlagKind;

std::optional<std::int32_t> ReadInt(coop::host::FlagStore& game, std::uint32_t hash) {
    const auto v = game.read(FlagKey{hash, 0});
    if (!v || v->kind != FlagKind::int32) return std::nullopt;
    return static_cast<std::int32_t>(v->value);
}

std::string Num(const std::optional<std::int32_t>& v) { return v ? std::to_string(*v) : std::string("?"); }

}  // namespace

Taken Count(coop::host::FlagStore& game, const std::vector<CoopPickups::OneTimeHeart>& hearts) {
    Taken out;
    using CoopPickups::HeartSource;
    for (const auto& h : hearts) {
        const bool named = h.source == HeartSource::chest || h.source == HeartSource::reward;
        const auto v = game.read(named ? FlagKey{static_cast<std::uint32_t>(h.key), 0} : FlagKey::key64_flag(h.key));
        if (!v) {
            ++out.unread;
        } else if (v->value != 0) {
            switch (h.source) {
            case HeartSource::container: ++out.containers; break;
            case HeartSource::chest: ++out.chests, ++out.pieces; break;
            case HeartSource::reward: ++out.rewards, ++out.pieces; break;
            case HeartSource::piece: ++out.pieces; break;
            }
        }
    }
    return out;
}

std::int32_t Expected(const Taken& taken) {
    const std::int32_t hearts = taken.containers + taken.pieces / 4;
    return std::min(kStartMaxLife + 4 * hearts, coop::host::kMostMaxLife);
}

Decision Decide(const HeartView& view) {
    Decision d;
    if (view.seed_served) {
        d.kind = Kind::refused;
        d.reason = "a randomizer seed is served (its placements may hold other items)";
        return d;
    }
    if (view.mod_list) {
        d.kind = Kind::refused;
        d.reason = "a mod's saved values list is served (its placements may hold other items)";
        return d;
    }
    if (!view.list) {
        // fix-one-time-list-missing-0144: without the list nothing is counted (expected: the start's MaxLife); a save
        // at or above it needs no raise, so no refusal (rows 1317-1356 refused saves with extra hearts). Only a raise
        // needs the list.
        if (!view.max_life) return d;  // wait
        if (*view.max_life >= Expected(view.taken)) {
            d.kind = Kind::ok;
            d.reason = "no one-time list: no raise needed";
            return d;
        }
        d.kind = Kind::refused;
        // (fix-local-coop-profile-files-0141: the why, not a guess: row 543's game WAS started from the kit)
        d.reason = "no one-time list with heart lines (" +
                   (view.list_why.empty() ? std::string("start the game from the kit again") : view.list_why) + ")";
        return d;
    }
    if (!view.max_life || !view.piece_count) {
        return d;  // wait
    }
    const std::int32_t expected = Expected(view.taken);
    if (expected <= *view.max_life) {
        d.kind = Kind::ok;
        return d;
    }
    if (*view.piece_count != view.taken.pieces % 4) {
        d.kind = Kind::refused;
        d.reason = "StockNum " + std::to_string(*view.piece_count) + " is not pieces " +
                   std::to_string(view.taken.pieces) + " % 4: a heart source is missing from the list";
        return d;
    }
    d.kind = Kind::raise;
    d.to = expected;
    return d;
}

std::string LogLine(const HeartView& view, const Decision& decision) {
    std::string out = "hearts: save check: MaxLife " + Num(view.max_life) + " expected " +
                      std::to_string(Expected(view.taken)) + " (start " + std::to_string(kStartMaxLife) +
                      ", containers " + std::to_string(view.taken.containers) + ", pieces " +
                      std::to_string(view.taken.pieces) +
                      (view.taken.chests != 0 || view.taken.rewards != 0
                           ? " (" + std::to_string(view.taken.chests) + " in chests, " +
                                 std::to_string(view.taken.rewards) + " rewards)"
                           : std::string()) +
                      " -> " + std::to_string(view.taken.pieces / 4) +
                      " hearts, StockNum " + Num(view.piece_count) +
                      (view.taken.unread != 0 ? ", " + std::to_string(view.taken.unread) + " keys unread" : std::string()) +
                      ") -> ";
    switch (decision.kind) {
    case Kind::raise: return out + "raised to " + std::to_string(decision.to);
    case Kind::ok: return out + "ok" + (decision.reason.empty() ? std::string() : " (" + decision.reason + ")");
    case Kind::refused: return out + "refused: " + decision.reason;
    case Kind::wait: break;
    }
    return out + "waits";
}

Check::Out Check::Frame(coop::host::FlagStore& game, std::optional<bool> seed_served, const CoopPickups::OneTime* list,
                        std::string_view list_why) {
    Out out;
    if (!armed_) return out;
    if (!seed_served) {
        // Design B3: the mods may never be hashed (no loader answer): wait silently after one line.
        if (!said_wait_) {
            said_wait_ = true;
            out.log = "hearts: save check waits: the mods are not hashed yet";
        }
        return out;
    }
    HeartView view;
    view.seed_served = *seed_served;
    view.mod_list = list != nullptr && !list->served.empty();
    view.list = list != nullptr && !list->hearts.empty();
    if (!view.list) view.list_why = std::string(list_why);
    view.max_life = ReadInt(game, kMaxLifeHash);
    view.piece_count = ReadInt(game, kPieceCountHash);
    if (view.list) view.taken = Count(game, list->hearts);
    const Decision d = Decide(view);
    if (d.kind == Kind::wait) return out;
    if (d.kind == Kind::raise) {
        if (!game.write(FlagEntry(FlagKey{kMaxLifeHash, 0}, FlagKind::int32, static_cast<std::uint32_t>(d.to)))) {
            if (!said_failed_) {  // (no Link to write into: the next frame tries again)
                said_failed_ = true;
                out.log = LogLine(view, d) + ": the write failed, tries again";
            }
            return out;
        }
        const std::int32_t from = *view.max_life;
        const std::int32_t given = (d.to - from + 3) / 4;
        out.chat = "Co-op gave back " + std::to_string(given) + (given == 1 ? " heart" : " hearts") +
                   " this save lost (max " + std::to_string(from / 4) + " -> " + std::to_string(d.to / 4) + ")";
    }
    armed_ = false;
    out.log = LogLine(view, d);
    return out;
}

}  // namespace CoopHeartRestore
