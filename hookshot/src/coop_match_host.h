// SPDX-License-Identifier: GPL-3.0-or-later
// Match the host (design-mods-match-host-0144, docs/mods.md "Mods in co-op"): a guest's needed-alike mods become the
// host's for the session, and the player's own switches come back when they host or play alone.
//
// The guest's game plans from the host's MOD_LIST (coop::protocol::match_plan). At the title it records the player's
// own value of each mod it is about to switch (<profile>/squadala/coop-match-host.txt, the first value of an id kept,
// so a second match never loses the player's choice), asks each switch with CoopMods::Loader::AskOn (the Squadala
// window now, else profile.json at the next boot: CoopStartMerge::BootSwitches), marks coop.ini rejoin_once and
// restarts. At a later start with no join coming (JoinPending), the boot asks the recorded values back
// (CoopProfileMods::AskAtStart, made by the same BootSwitches) and removes the record.
// coop-options.ini `match_host_mods = off` turns the switching off (the Mods tab still says what differs).
// No game, no network here: the module glue is in coop_mods_runtime.cpp and coop_start_merge_module.cpp.
#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "coop/protocol/mod_world.hpp"
#include "coop_profile_mods.h"

namespace CoopMatchHost {

inline constexpr const char* kFile = "coop-match-host.txt";      // in CoopStartMerge::SavedHome(profile)
inline constexpr const char* kOptionKey = "match_host_mods";     // coop-options.ini; on unless off
inline constexpr std::uint64_t kNoticeMs = 5000;                 // the notice before the restart

// The player's own values of the mods a match switched, and whose game it matched.
struct Record {
    std::string host;                                  // the host's name as last matched (log and lines only)
    std::vector<CoopProfileMods::Switch> own;          // id, "mods/<folder>", the player's own on/off
    // the start right after a match keeps the matched set whatever it joins (a public game's player joins again by
    // hand); set by each match, cleared by that start's BootRestore
    bool keep_next_start = false;
    // this run was in somebody's game with the record there (set by the module, cleared by every BootRestore): an
    // Auto-rejoin start keeps the matched set only after such a run, so a host that is gone costs one start, not all
    bool joined = false;
    // the switches the last match asked for (SwitchKey), kept through the start right after it: still to make then, they
    // did not take, and another restart would not either
    std::string asked;
};
// "coop-match-host 1", "host <name>", "keep 1" (keep_next_start), "joined 1" (joined), "asked <key>" (asked), then
// "own<TAB>on|off<TAB><id><TAB><path>" lines.
// Parse: nullopt when not one.
std::string Text(const Record& r);
std::optional<Record> Parse(std::string_view text);
// The record written whole or not at all (a temp file renamed over it): a crash mid-write never loses own values.
bool WriteRecord(const std::filesystem::path& file, const Record& r);
// `before` added to the record: an id already in it keeps its first (the player's own) value.
void Remember(Record& r, std::string_view host, const std::vector<CoopProfileMods::Switch>& before);

// coop-options.ini: the switching is on unless match_host_mods = off (0, no, false).
bool OnIn(std::string_view options_ini);
// coop-options.ini auto_rejoin is on.
bool AutoRejoinIn(std::string_view options_ini);
// Whether the start joins a game the matched set is kept for: coop.ini rejoin_once = 1, or Auto-rejoin on with a
// coop.ini last_invite kept, when the run before was in a game (`joined`, Record::joined). Any other start gets the own
// set back.
bool JoinPending(std::string_view coop_ini, std::string_view options_ini, bool joined);

// The boot step (hos_coop_before_mods, before BootSwitches): the first start after a match keeps the matched set (and
// clears keep_next_start); later, with a record and no join coming, every own value is asked for this start
// (coop-switch.txt) and the record removed. Each one clears `joined`. Log lines ("coop: mods: match host: ...").
std::vector<std::string> BootRestore(const std::filesystem::path& profile, const std::filesystem::path& home,
                                     std::string_view coop_ini, std::string_view options_ini);

// The plan's switches as one word ("-id;+id;"); empty: none.
std::string SwitchKey(const coop::protocol::MatchPlan& plan);
// The plan's lines for the chat: what the player must do by hand.
std::vector<std::string> PlanLines(const coop::protocol::MatchPlan& plan, std::string_view host);
// The line that names the mods the match switches off, why, and when they come back (`names`: as the Mods tab shows
// them; at most 4 are named). Empty with none.
std::string OffLine(const std::vector<std::string>& names, std::string_view host);

// When to act (the module's frame): a connected guest whose host's list and own hashes are known, with the switching
// on. At the title the notice runs kNoticeMs, then act once; in a played file one line says it waits for the title.
// A plan is told once (the same plan again says nothing); a new plan (the host changed its mods) is told again.
struct Facts {
    bool guest = false;          // connected, not hosting
    bool lists_known = false;    // the host's MOD_LIST and this game's own hashes are in
    bool at_title = false;
    bool option_on = true;
    // the public game's server closed this game for its mods (REFUSED mods_differ): `guest` stands for that last
    // session; after the restart the player joins again by hand (a refusal plans no join by itself)
    bool refused = false;
    bool asked_before = false;   // the match before this start asked for these very switches (Record::asked): no restart
    std::uint64_t now_ms = 0;
    std::string host;                    // the host's name; empty: "the host"
    std::vector<std::string> off_names;  // plan.off as the Mods tab names them
    bool builds = false;                 // a mod to switch has code patches: the next start may build the game again
    std::size_t differences = 0;         // what the Mods tab lists as differing (for why_not)
};
struct Out {
    std::vector<std::string> lines;   // for the chat, each once
    bool act = false;                 // record, AskOn each switch, rejoin_once, restart: now
    bool holds_load = false;          // a match is on its way: the host's save must not load by itself before it
    std::string why_not;              // for the log: why a guest's mods are not matched now, once per change
};
class Matcher {
public:
    Out Tick(const Facts& f, const coop::protocol::MatchPlan& plan);

private:
    Out Decide(const Facts& f, const coop::protocol::MatchPlan& plan);
    std::string why_not_;             // as last said
    std::string told_;                // the plan last told (its key)
    std::string told_off_;            // the plan whose OffLine was said (a notice started again does not repeat it)
    bool told_waiting_ = false;       // its "at the title" line said
    std::uint64_t notice_from_ = 0;   // the countdown's start; 0: none
    std::string acted_;               // the plan acted on (never twice)
};

// Mods a match switched off are still off while the player is nobody's guest (hosting, or in a file alone): said once a
// run, when the next start does put them back.
struct LeftFacts {
    const Record* record = nullptr;   // the record now; nullptr: none
    bool still_off = false;           // a mod it has as the player's on is off
    bool connected = false;
    bool hosting = false;             // (with connected)
    bool in_file = false;             // a played file, not the title
    bool auto_rejoin = false;         // AutoRejoinIn
    std::uint64_t now_ms = 0;
};
inline constexpr std::uint64_t kAloneMs = 30000;   // in a file alone this long: not a join or a dropped link on its way
class Leftover {
public:
    std::string Tick(const LeftFacts& f);   // the line, or empty

private:
    bool told_ = false;
    std::uint64_t alone_from_ = 0;    // 0: not alone in a file
};

}  // namespace CoopMatchHost
