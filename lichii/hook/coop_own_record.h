// SPDX-License-Identifier: GPL-3.0-or-later
//
// design-join-host-items-0143 phase 2: each player's own values (rupees, ammo, bottle contents, life, magic and
// Character Select's extras) kept per GAME id (CoopGoldMode::kGameKey: which host save the session plays) on the
// player's own PC, in gold-race/own-values/<id>.txt (save::save_own_record). Written from the LIVE game, at most once
// a second and only when a value changed, while the game plays the save bound to that id:
//  - a guest (or a host after a migration): the co-op slot written with that id (OnWritten), once a load has ended
//    after that write in that folder (OnLoadEnd); a new id's slot takes over only once IT is loaded;
//  - a host of its own session: its own playthrough's id (follows the save it plays).
// Never between a load's start and end, at the title, at Life 0, while formed (an enemy form's life is not Link's:
// paused until proven), in the Boss Rush hall (the rush's lent pouch, not ours), or in Race mode (own saves). The binding is dropped at the title only, so a player who keeps
// playing after a disconnect keeps his record current. Solo / co-op idle: nothing is bound, nothing read or written.
// write_coop_save reads the record at the next join: none = a first join (the host's values), else his own.
#pragma once

#include <cstdint>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>

#include "coop/host/save_transfer.hpp"

namespace CoopOwnRecord {

// Which record a frame writes: the id (16 lower hex, or "" = an older host's host-unknown record) in records_dir.
struct Binding {
    std::string dir;   // the co-op folder the slot was written into ("" for a host's own playthrough)
    std::string id;
    std::filesystem::path records;
    bool operator==(const Binding&) const = default;
};

// What the hook knows this frame.
struct Input {
    bool host_own = false;          // CoopGoldMode::HostsOwn() while connected as the host
    std::string host_id;            // the session's id then (CoopGoldMode::RaceId)
    std::filesystem::path records;  // gold-race/own-values
    bool in_game = false;           // a file is played (not the title)
    bool formed = false;            // our Link is an enemy form now
    bool hall = false;              // in the Boss Rush hall: the game holds the rush's lent pouch (design-rush-no-end-0144)
    bool race_mode = false;         // Race mode: own saves, no co-op save
    std::int64_t now_ms = 0;
};

inline constexpr std::int64_t kEveryMs = 1000;

class Writer {
public:
    // The host's save written into co-op folder `dir` with game id `id` (WriteSlotTo).
    void OnWritten(std::string dir, std::string id, std::filesystem::path records);
    void OnLoadStart();
    // A save load ended; `dir_now`: the folder the game plays from now.
    void OnLoadEnd(const std::string& dir_now);
    void OnTitle();
    // The binding this frame writes for, or nothing (pure: no read, no write).
    std::optional<Binding> Due(const Input& in) const;
    // Due, then the game read through `read` and its record written when it changed. Returns a line to log (or "").
    std::string Frame(const Input& in, const coop::host::save::OwnReader& read);
    // design-join-load-place-0142 phase 3 (own place): the co-op slot the game plays now as a guest (never a host's own
    // playthrough; nothing during a load): the place record is written for it.
    std::optional<Binding> Guest() const;
    // The come-back of a rejoin: armed at the title (and at the start), taken once by the first load that ends bound to
    // a co-op slot. Any load ends the arming, so a host's reload mid-play (no title between) never brings one.
    std::optional<Binding> TakeComeBack();

private:
    std::optional<Binding> written_;   // the last co-op slot written (and its id)
    std::optional<Binding> active_;    // the one the game plays (loaded after its write)
    bool loading_ = false;
    std::int64_t last_ms_ = 0;
    bool read_once_ = false;
    std::optional<Binding> last_bound_;
    std::optional<coop::host::save::OwnRecord> last_;
    bool said_fail_ = false;
    bool from_title_ = true;              // no load has ended since the title (or the start)
    std::optional<Binding> come_back_;    // armed by that first load, until taken or the title
};

// The game's one writer (any thread: a mutex inside).
void OnWritten(std::string dir, std::string id, std::filesystem::path records);
void OnLoadStart();
void OnLoadEnd(const std::string& dir_now);
void OnTitle();
std::string Frame(const Input& in, const coop::host::save::OwnReader& read);
std::optional<Binding> Guest();
std::optional<Binding> TakeComeBack();

}  // namespace CoopOwnRecord
