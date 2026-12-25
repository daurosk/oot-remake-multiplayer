// SPDX-License-Identifier: GPL-3.0-or-later
//
// "No new save on disk = no trip": the wait for our own game's save before something takes the player out of their file
// (Trial of Courage's Start run, trial-saves-trips-0144; a player's own Join with their file loaded,
// design-join-in-game-save-first-0153). The caller asks our game's autosave (CoopSave::AskOwnAutoSave), then steps a
// Wait each frame until a slot written since is there and whole, or the wait gives up.
#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <system_error>
#include <utility>

#include "coop/host/save_transfer.hpp"
#include "coop_save.h"

namespace CoopSaveFirst {

// Our autosave asked: waited for kSaveWaitMs with the pause menu shut (the game may write nothing under it), kSaveCapMs
// in all. build-trial-start-cooldown-0144 (rca-trial-no-enemies-0144 fault 2): right after a save (a load too) the
// game's gate refuses for its cooldown, ~15 s of play, and that cooldown does not count under the pause menu. While the
// gate refuses for it alone the time is not part of kSaveWaitMs or kSaveCapMs: waited at most kSaveCoolCapMs with the
// menu shut in all, the player told how long (once the hook has measured it, else after kCoolLineMs).
inline constexpr std::uint64_t kSaveWaitMs = 10000;
inline constexpr std::uint64_t kSaveCapMs = 60000;
inline constexpr std::uint64_t kSaveCoolCapMs = 90000;
inline constexpr std::uint64_t kSaveMenuCapMs = kSaveCoolCapMs;
inline constexpr std::uint64_t kCoolLineMs = 1000;
inline constexpr std::uint64_t kMenuLineMs = 1500;    // the menu still open this long after the ask: "close the menu"
inline constexpr std::uint64_t kSaveLookMs = 100;     // the save folder looked at this often
inline constexpr std::uint64_t kSaveSettleMs = 500;   // the new save's last write this old: whole (progress.sav, caption.sav)

// No new save yet: give up? elapsed = since the ask, waited = menu shut with the gate not cooling, cooled = menu shut
// while the gate refused for its cooldown alone, menu = the pause menu up (the game writes nothing under it, so none of
// it counts against kSaveCapMs; past kSaveMenuCapMs it is given up with the menu's own line). Pure.
enum class SaveWait { wait, refused, menu };
inline SaveWait Limit(std::uint64_t elapsed, std::uint64_t waited, std::uint64_t cooled, std::uint64_t menu) {
    if (waited > kSaveWaitMs || waited + cooled > kSaveCoolCapMs) return SaveWait::refused;
    if (menu > kSaveMenuCapMs) return SaveWait::menu;
    const std::uint64_t held = cooled + menu;
    return elapsed > held && elapsed - held > kSaveCapMs ? SaveWait::refused : SaveWait::wait;
}

// Each slot_NN of a save folder with a progress.sav, and when that was written.
using SlotTimes = std::map<std::string, std::filesystem::file_time_type>;
// A slot's folder, and when it was written.
using Slot = std::pair<std::string, std::filesystem::file_time_type>;

inline SlotTimes SlotsOf(const std::string& dir) {
    namespace fs = std::filesystem;
    SlotTimes out;
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        const std::string name = it->path().filename().string();
        if (name.size() != 7 || !name.starts_with("slot_")) continue;
        std::error_code tec;
        const auto t = fs::last_write_time(it->path() / std::string(coop::host::save::kSlotFiles[0]), tec);
        if (!tec) out[name] = t;
    }
    return out;
}

// The slot of `dir` written since `before` was taken (the last of them), and when. Told by the slots' own times, not by
// the newest of the folder: a save dated ahead (the PC's clock set back) never hides the new one. The game rotates its
// autosaves, so the new save is seldom in the slot played before.
inline std::optional<Slot> NewSlot(const std::string& dir, const SlotTimes& before) {
    std::optional<Slot> out;
    for (const auto& [name, t] : SlotsOf(dir)) {
        const auto was = before.find(name);
        if (was != before.end() && was->second == t) continue;
        if (!out || t > out->second) out.emplace((std::filesystem::path(dir) / name).string(), t);
    }
    return out;
}

// The wait, from our autosave's ask on. Pure: no game call, no file, no clock of its own. The caller asks the autosave
// (again too: Ask), reads the gate and the folder, and words the lines.
class Wait {
public:
    using Gate = CoopSave::OwnAutoSave::Gate;
    enum class What {
        wait,
        saved,          // `slot`: the new save, whole
        on_title,       // the player went to the title by hand: nothing is played that could be saved
        refused_off,    // the game's autosave is off
        refused_menu,   // the pause menu stayed up
        refused_held,   // the gate took the ask and still no save came
        refused_none,   // no save in time
    };
    enum class Line { none, close_menu, cooling };   // said once each
    enum class Ask { none, menu_shut, ended };       // ask the autosave again: the menu shut (the ask may be used up), its window ended

    struct In {
        std::uint64_t now = 0;
        bool menu_up = false;
        bool on_title = false;
        Gate gate = Gate::waiting;
        std::optional<std::uint64_t> left_us = std::nullopt;   // the cooldown's rest, once measured
    };
    struct Result {
        What what = What::wait;
        Line line = Line::none;
        Ask ask = Ask::none;
        std::optional<std::uint64_t> secs = std::nullopt;   // Line::cooling: about this long (none: not measured yet)
        std::string slot = {};                              // What::saved
    };

    // The autosave is asked now (`menu_up`: under the pause menu).
    void Start(std::uint64_t now, bool menu_up) {
        *this = Wait{};
        t0_ = last_ = now;
        menu_up_ = menu_up;
    }
    // A frame the caller holds its ask back itself (the Trial's form that ends first): only the menu's time and line.
    // Returns the frame's time; `close_menu`: that line is due now.
    std::uint64_t Hold(std::uint64_t now, bool menu_up, bool& close_menu) {
        const std::uint64_t dt = Since(now, last_);
        last_ = now;
        menu_up_ = menu_up;
        if (menu_up) menu_ms_ += dt;
        close_menu = MenuLine(now, menu_up);
        return dt;
    }
    // ... and it is asked now: the wait's clock from here, what was counted and said stays.
    void Asked(std::uint64_t now) { t0_ = last_ = now; }

    // `look()`: the slot written since the ask (NewSlot's answer), called only when a look is due.
    template <class Look>
    Result Step(const In& in, Look&& look) {
        Result r;
        if (in.on_title) return r.what = What::on_title, r;
        if (in.gate == Gate::off && !new_save_) return r.what = What::refused_off, r;
        const bool cooling = in.gate == Gate::cooldown && !new_save_;
        (in.menu_up ? menu_ms_ : cooling ? cooled_ : waited_) += Since(in.now, last_);
        last_ = in.now;
        if (MenuLine(in.now, in.menu_up)) r.line = Line::close_menu;
        if (cooling && !in.menu_up && !said_cool_ && (in.left_us || cooled_ > kCoolLineMs)) {
            said_cool_ = true;
            r.line = Line::cooling;
            if (in.left_us) r.secs = (*in.left_us + 999'999) / 1'000'000;
        }
        if (std::exchange(menu_up_, in.menu_up) && !in.menu_up && !new_save_) {
            r.ask = Ask::menu_shut;
        } else if (!in.menu_up && in.gate == Gate::ended && !new_save_) {
            r.ask = Ask::ended;
        }
        if (Since(in.now, looked_) < kSaveLookMs) return r;
        looked_ = in.now;
        const std::optional<Slot> slot = look();
        if (!slot) {
            const SaveWait w = Limit(Since(in.now, t0_), waited_, cooled_, menu_ms_);
            if (w == SaveWait::menu) r.what = What::refused_menu;
            if (w == SaveWait::refused) r.what = in.gate == Gate::taken ? What::refused_held : What::refused_none;
            return r;
        }
        if (new_save_ != slot->second) {
            new_save_ = slot->second;
            new_save_at_ = in.now;
        }
        if (Since(in.now, new_save_at_) < kSaveSettleMs) return r;
        r.what = What::saved;
        r.slot = slot->first;
        return r;
    }

    bool Seen() const { return new_save_.has_value(); }   // a new save is there (settling)
    bool SaidMenu() const { return said_menu_; }
    std::uint64_t MenuMs() const { return menu_ms_; }     // the time with the pause menu up

private:
    static std::uint64_t Since(std::uint64_t now, std::uint64_t then) { return now > then ? now - then : 0; }
    bool MenuLine(std::uint64_t now, bool menu_up) {
        if (!menu_up || said_menu_ || Since(now, t0_) <= kMenuLineMs) return false;
        return said_menu_ = true;
    }

    std::uint64_t t0_ = 0;       // the ask
    std::uint64_t last_ = 0;     // the last frame
    std::uint64_t looked_ = 0;   // the folder's last look
    std::uint64_t waited_ = 0;   // menu shut, the gate not cooling
    std::uint64_t cooled_ = 0;   // menu shut, the gate refusing for its cooldown alone
    std::uint64_t menu_ms_ = 0;
    bool menu_up_ = false;       // the pause menu at the last frame
    bool said_menu_ = false;
    bool said_cool_ = false;
    std::optional<std::filesystem::file_time_type> new_save_;   // a slot written since, its write time
    std::uint64_t new_save_at_ = 0;                             // ... and when that time was first seen
};

// ---- a Join after one whose save was refused (fix-rejoin-from-boss-room-0152) ----
// In a boss room the game's gate refuses for as long as the fight lasts (a player state it does not save in), so asking
// the save again at every Join never got the player back to their friends. The player's next Join asks them instead.

// Why the last Join's save was refused, as the next one takes it. passing: the menu stayed open, an enemy form (the
// player was told how to end that); place: the game does not save where Link is; off: the game's autosave is off.
enum class Refused { passing, place, off };
constexpr Refused RefusedBy(Wait::What what, bool formed) {
    if (what == Wait::What::refused_off) return Refused::off;
    return formed || what == Wait::What::refused_menu ? Refused::passing : Refused::place;
}

inline constexpr std::uint64_t kHandSaveMs = 120000;   // a save made by hand this lately is the one the player was told to make

// A refusal because of the place stands this long: later the fight may be won in the same room with no save since, so
// the save is tried again before the player is asked to go without it.
inline constexpr std::uint64_t kRefusalKeptMs = 120000;

// save: ask our autosave (again); saved: join, the player saved by hand; ask: the question page, Join without saving?
enum class NextJoin { save, saved, ask };
// `by_itself`: a join the player did not press never asks and never goes without. `new_save_ms`: how long ago a slot was
// written since that refusal (none: no slot was). `refused_ms`: how long ago the refusal was.
constexpr NextJoin AfterRefusal(Refused why, bool by_itself, std::optional<std::uint64_t> new_save_ms,
                                std::uint64_t refused_ms) {
    if (by_itself || why == Refused::passing) return NextJoin::save;
    if (why == Refused::off) return new_save_ms && *new_save_ms <= kHandSaveMs ? NextJoin::saved : NextJoin::ask;
    // (the game saved since: it saves again where Link is now)
    return new_save_ms || refused_ms > kRefusalKeptMs ? NextJoin::save : NextJoin::ask;
}

// How long ago the folder's newest slot was written (none: no slot, or dated ahead of the PC's clock).
struct LastSave {
    bool any = false;
    std::optional<std::uint64_t> age_ms = std::nullopt;
};
inline std::optional<std::uint64_t> AgeMs(std::filesystem::file_time_type t, std::filesystem::file_time_type now) {
    if (t > now) return std::nullopt;
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(now - t).count());
}
inline LastSave LastSaveOf(const SlotTimes& slots, std::filesystem::file_time_type now) {
    LastSave out;
    std::optional<std::filesystem::file_time_type> newest;
    for (const auto& [name, t] : slots) {
        if (!newest || t > *newest) newest = t;
    }
    out.any = newest.has_value();
    if (newest) out.age_ms = AgeMs(*newest, now);
    return out;
}

// The question's line about it ("" its age is not known).
inline std::string LastSaveWords(const LastSave& s) {
    if (!s.any) return "You have no save to go back to.";
    if (!s.age_ms) return {};
    const std::uint64_t min = *s.age_ms / 60000;
    if (min == 0) return "Your last save is under a minute old.";
    const auto old = [](std::uint64_t n, const char* unit) {
        return "Your last save is " + std::to_string(n) + " " + unit + (n == 1 ? "" : "s") + " old.";
    };
    if (min < 120) return old(min, "minute");
    return min < 48 * 60 ? old(min / 60, "hour") : old(min / (24 * 60), "day");
}

}  // namespace CoopSaveFirst
