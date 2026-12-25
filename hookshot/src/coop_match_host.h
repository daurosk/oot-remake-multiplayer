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
inline constexpr std::uint64_t kNoticeMs = 8500;                 // the notice before the switches are asked ...
inline constexpr std::uint64_t kRestartMs = 1500;                // ... and then the restart (coop.ini written meanwhile)
// (10 s in all: some 20 words on a line the player has to notice first; 5 s were too short to find and read it)
inline constexpr std::uint64_t kNoticeSeconds = (kNoticeMs + kRestartMs) / 1000;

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

// The title shows no chat: what its own hint line says of a match (coop_title.cpp StepMenu). One line, never wrapped:
// each of these keeps within kTitleLetters (CoopTitleNative::kHintLetters), long names cut and many mods counted.
inline constexpr std::size_t kTitleLetters = 100;
struct Restarting {
    std::vector<std::string> off, on;   // the mods switched, as the Mods tab names them
    bool refused = false;               // (Facts::refused: the player joins again by hand)
    bool builds = false;                // (Facts::builds)
};
// "To match the host: Hard Mode off. Squadala restarts in 9 s and joins again."; left_ms 0: "restarts now".
std::string TitleRestart(const Restarting& r, std::uint64_t left_ms);
// PlanLines in one line; empty with none.
std::string TitlePlan(const coop::protocol::MatchPlan& plan);
inline constexpr const char* kNotTaken = "Your mods could not be matched to the host's: switch them in Squadala's Mods tab.";
inline constexpr const char* kNotSaved = "Your own mod choices could not be saved: nothing was switched.";
inline constexpr const char* kRestartByHand = "Restart Squadala to finish matching the host's mods.";
inline constexpr const char* kTitleLeft =
    "Mods switched off in your last co-op game are still off: they come back at the next start.";

// What the title's line says now. The countdown has the line alone; an outcome has it alone until it could be read
// (kReadMs, the host's save waits for that), then takes turns with what the line says else (the host's save).
class TitleNote {
public:
    static constexpr std::uint64_t kReadMs = 6000, kElseMs = 4000;
    static constexpr std::uint64_t kRefusedMs = 30000;   // an outcome with no session to end it
    enum class For { guest, refused, host };             // whose: gone with that session (refused: with the next one)
    struct Look {
        std::string line;
        bool now = false;     // it has the line (else only where nothing else is said)
        bool holds = false;   // the host's save must not load by itself yet
    };
    void Count(Restarting r, std::uint64_t restart_at_ms);
    void StopCount() { counting_ = false; }
    // Empty: nothing to say any more. `read_first`: said at the title, where no chat shows it.
    void Outcome(std::string line, For who, std::uint64_t now_ms, bool read_first);
    Look Tick(std::uint64_t now_ms, bool guest, bool hosting);

private:
    bool counting_ = false;
    Restarting restarting_;
    std::uint64_t restart_at_ = 0;
    std::string outcome_;
    For who_ = For::guest;
    std::uint64_t from_ = 0;
    bool read_first_ = false;
};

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
    std::uint64_t restart_at_ms = 0;  // the countdown at the title runs: when it ends (TitleNote::Count); 0: none
    std::optional<std::string> outcome;   // the title's line for a plan just told (TitleNote::Outcome); empty: none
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
