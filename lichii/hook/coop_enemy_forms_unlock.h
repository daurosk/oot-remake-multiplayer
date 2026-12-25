// SPDX-License-Identifier: GPL-3.0-or-later
//
// Enemy forms (row 342, docs/enemy-forms.md): the kill gate. A form is offered only for an enemy kind the player has
// killed enough times on this save (design-form-unlock-counts: its kind's number, coop_form_thresholds.inc). The game
// keeps that record itself, per save and solo, for its enemy book: a saved Int
// `DefeatedEnemyNum.<actor>` (GameDataList, 134 of them; `HaveDefeatedEnemy_<actor>` is the game's own "that Int > 0").
// Each enemy names the counter it raises in its own EnemyCommonParam (DefeatedNumGameDataHash with
// IsIncrementDefeatedNumOnDeath), and variants name their base kind's (Enemy_Stalchild_Big and the Stalchild both raise
// DefeatedEnemyNum.Enemy_Stalchild): coop_enemy_defeat_counters.inc, written from the romfs by
// tools/puppet_pack/defeat_counters.py. A kind is unlocked while its counter in the loaded save is at or above the
// kind's number (NeededFor: Stalchild 50 .. Iron Knuckle 3, generated from how common the kind is in the game's
// placement files by tools/puppet_pack/form_thresholds.py), and another save has its own. The only save change of ours
// is a credited kill (below).
//
// Kill credit. The game raises the counter in its death procedure (main+0x2de8210 -> 0xf06de0 sets the pending bit
// 0x800 -> 0x94ba80 adds 1 to the param's hash through main+0x1100a00), and no step there checks who killed the enemy.
// So a kill made while in a form counts as the player's with no help (the form's hit takes the enemy's life, the
// enemy's own death runs in our game). A kill that lands in another game (an enemy that game owns, killed by our hit)
// runs the death there, not here: that game tells ours (forms-sync-342's KILL_CREDIT) and Credit() adds 1 here the
// game's own way (the Int's queued set, coop::host::GameFlags::set_int: read n, write n + 1; design-form-unlock-counts
// phase 2b). The count gate (coop_kill_gate.h, Hookshot) refuses a copy's own death here and the owner game's own
// count of a kill credited away, so a credit is the only count of that death. Without the gate (Lichii) a credit
// writes 1 only while the counter is 0, as before (CountGate).
//
// Threads: Frame runs on the module frame (present thread); Unlocked, UnlockedKinds, Generation and Credit may be
// called from any thread.
#pragma once

#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace CoopEnemyFormsUnlock {

// Every form open or the kill count gate (design-form-kill-gate-on-0143): the player's (in co-op the host's) choice in
// Mods > Enemy forms > "Unlock forms" (CoopEnemyForms::AllOpenTab: All open / By kills), live. Before it, the choice
// was this variable alone, read once, which no player could set and no host could share (0.14.0: locked for everyone;
// fix-forms-locked-0140: open for everyone). LICHII_COOP_FORMS_ALL is now only the lanes' / emulator's override over
// the tab. Either way it writes nothing to the save (the game's DefeatedEnemyNum counters stay the player's own) and
// needs the forms on; with the forms off nothing changes. Ignored while CoopEnemyForms::kBuilt is false
// (CoopEnemyFormsGame::AllUnlocked is false).
inline constexpr const char* kAllSwitch = "LICHII_COOP_FORMS_ALL";
// The variable's word: "0" / "off" (any case shown) = by kills, "1" / "on" = all open; unset, empty or anything else:
// none (the tab's choice counts).
constexpr std::optional<bool> AllOverride(const char* value) {
    if (value == nullptr) {
        return std::nullopt;
    }
    const std::string_view v(value);
    if (v == "0" || v == "off" || v == "OFF" || v == "Off") {
        return false;
    }
    if (v == "1" || v == "on" || v == "ON" || v == "On") {
        return true;
    }
    return std::nullopt;
}
// Every form open: the variable's word when it has one, else the tab's choice.
constexpr bool AllOpen(const char* env, bool tab) {
    const auto o = AllOverride(env);
    return o ? *o : tab;
}

// One actor and the game's kill counter it raises on death.
struct Counter {
    std::string_view actor;
    std::string_view counter;  // the counter's actor: the Int is "DefeatedEnemyNum." + counter
    std::uint32_t hash;        // murmur3 of that Int's name (the param's DefeatedNumGameDataHash)
};
// The counter `actor` raises; none: the game counts no kill of it (no counter, or IsIncrementDefeatedNumOnDeath false).
std::optional<Counter> CounterFor(std::string_view actor);
// Whether `hash` is a counter some enemy raises (what Credit accepts).
bool IsCounter(std::uint32_t hash);
// Every row of coop_enemy_defeat_counters.inc, sorted by actor (tests).
const std::vector<Counter>& Counters();

// design-form-unlock-counts phase 1: how many kills of a counter unlock its form (coop_form_thresholds.inc, written by
// tools/puppet_pack/form_thresholds.py from the game's placement files; appendix E.2's rule: endless maker 50,
// supply >= 60: 30, 30-59: 20, 20-29: 12, 12-19: 8, 6-11: 5, 3-5: 4, 1-2: 3; a NoRespawn kind at most its supply).
struct Threshold {
    std::string_view counter;  // the counter's actor (DefeatedEnemyNum.<it>)
    std::uint32_t hash;
    std::int32_t supply;  // placed in one pass of one save (the larger age's view + the dungeons)
    bool endless;         // a placed maker keeps making it (the Stalchild areas, the Guay spawners)
    bool once;            // every placement is NoRespawn (met `supply` times on one save)
    std::int32_t needed;
};
// Every row of coop_form_thresholds.inc, sorted by counter (tests).
const std::vector<Threshold>& Thresholds();
// A kind with no row (never for a form kind: the tests hold every one to a row).
inline constexpr std::int32_t kNeededDefault = 3;
// design-form-unlock-counts phase 2b (any thread): whether the count gate (coop_kill_gate.h) decides our game's own
// kill counts: Hookshot sets it when its hookshot.exe wraps the game's add (patch 0070). False (the Lichii emulator,
// an older hookshot.exe): a copy's death here counts by itself, so a credit writes 1 only while the counter is 0.
void SetCountGate(bool on);
bool CountGate();
// design-form-unlock-counts phase 2b, the SHARED KILL: a boss or mini-boss the game keeps dead (its name starts
// `Enemy_DungeonBoss_` or `Enemy_MiddleBoss_`, its counter's row is `once` and not `endless`): every player in the
// owner game's scene gets the kill when a player's hit killed it. Everything else (Stalchild, the mini-bosses that come
// back, Enemy_Guay_Boss): the last hitter only, but for kSharedKills.
// fix-seed-tracker-marks-0153: and every dungeon boss (its counter is an `Enemy_DungeonBoss_` one). Their rows are not
// `once` (their placements are not marked NoRespawn), so only the last hitter's save had the boss beaten, though bosses
// count for everyone in the area; OOTRR's tracker marks the boss and its heart by that counter.
bool SharedKill(std::string_view actor);
// The same by the counter: one of a shared kill's.
bool SharedCounter(std::uint32_t hash);
// design-forms-missing-kinds-0152 phase 4: enemies fought as a mini-boss whose name does not say so; their kill is shared
// too. (An owner question, built on the design's recommendation: drop a name to give its kill to the last hitter only.)
inline constexpr std::string_view kSharedKills[] = {"Enemy_DeadHand"};
// The kills that unlock `kind` (an actor: its counter's row); kNeededDefault when it has no counter or no row.
std::int32_t NeededFor(std::string_view kind);
// design-forms-missing-kinds-0152 R-alias: an enemy that is no kind of its own but looks like one has its kills count
// for that kind. The game keeps its own counter for each (Enemy_Stalfos_Weak asks the Stalfos' moves and its name label is
// "Stalfos"; the plain Lizalfos and the withered Deku Baba have no name label of their own), so a kind's kills are its own
// counter plus its aliases' counters, against the kind's own number (NeededFor(kind)); Earned, the unlock notice and
// the menu's count use that sum. Who gets a kill is the counter's own rule, unchanged (last hitter; SharedKill). One row
// per alias here; drop a row to stop it counting.
struct Alias {
    std::string_view actor;  // the alias enemy (its own counter, CounterFor(actor))
    std::string_view kind;   // the forms kind its kills count for
};
inline constexpr Alias kAliases[] = {
    {"Enemy_Dekubaba_Withered", "Enemy_Dekubaba"},
    {"Enemy_Lizalfos", "Enemy_MiddleBoss_Lizalfos"},
    {"Enemy_Stalfos_Weak", "Enemy_Stalfos"},
};
// The counters whose kills count for `kind`: its own first, then its aliases' (each once); empty when it has no counter.
std::vector<Counter> CountersOf(std::string_view kind);
// A kind's kills on the loaded save (the last value read) and the kills it needs.
struct Progress {
    std::int32_t kills = 0;
    std::int32_t needed = kNeededDefault;
};

using ReadInt = std::function<std::optional<std::int32_t>(std::uint32_t hash)>;
using WriteInt = std::function<bool(std::uint32_t hash, std::int32_t value)>;

// The unlocked kinds, from the counters (pure: the game's reads come in).
class Book {
public:
    // Reads the counter of each of `kinds` (the form kinds, in their order). A kind with no counter is never unlocked;
    // a read that fails (none) keeps that kind as it was. True when the unlocked set changed (Generation goes up).
    // `all` (Unlock forms: All open, AllOpen): every one of `kinds` is unlocked, counter or not (the counters are still
    // read, for the counts the strip shows).
    // design-form-unlock-banner: a kind is EARNED while its own counter passes the gate (at or above NeededFor: the
    // design-form-unlock-counts gate), `all` or not. A kind
    // is KNOWN after its first successful read since Clear / Rebase (that read is the baseline: nothing announced). A
    // known kind that goes earned false -> true with `all` OFF is NEW (TakeNew). With `all` ON nothing is new (every
    // form is open already: design-form-kill-gate-on-0143 took out the playtest kit's "a rise announces"); a rise above
    // the gate is nothing. A failed read changes nothing.
    bool Read(const std::vector<std::string_view>& kinds, const ReadInt& read, bool all = false);
    // No game (the title, a load): nothing unlocked. True when that changed the set.
    bool Clear();
    // A load may have come (no player reading): forget which kinds are known, so the next read is a baseline and the
    // forms a loaded save already has are never announced. The unlocked set stays as it is.
    void Rebase();
    bool Unlocked(std::string_view kind) const;
    // The unlocked kinds in the order Read had them.
    std::vector<std::string> Kinds() const;
    std::uint64_t Generation() const { return generation_; }
    // The kinds whose own counter passes the gate (any `all`).
    std::size_t Earned() const;
    // The kinds that became new since the last call, in the order they came (each once).
    std::vector<std::string> TakeNew();
    // True once after the first read that knew a kind since Clear / Rebase (a baseline was taken).
    bool TakeBaseline() { return std::exchange(baseline_taken_, false); }
    // design-form-unlock-counts: the kind's kills (its last read) and needed; none before its first read since Clear.
    std::optional<Progress> ProgressOf(std::string_view kind) const;
    // The listed kinds read at least once whose kills are below their number, in the order Read had them.
    std::vector<std::pair<std::string, Progress>> OnTheWay() const;

private:
    std::vector<std::string> order_;
    std::map<std::string, bool, std::less<>> unlocked_;
    std::uint64_t generation_ = 0;
    std::map<std::string, bool, std::less<>> earned_;          // the counter passes the gate
    std::map<std::string, std::int32_t, std::less<>> last_;    // the last value read (known kinds)
    std::set<std::string, std::less<>> known_;                 // read once since Clear / Rebase
    std::vector<std::string> new_;
    bool baseline_taken_ = false;
};

// Kills another game landed for us, waiting to be added to our counters.
class Credits {
public:
    static constexpr std::size_t kMax = 64;
    // False (dropped): not a counter, or kMax already wait.
    bool Add(std::uint32_t hash);
    // One counter written: its value before and after.
    struct Added {
        std::uint32_t hash = 0;
        std::int32_t from = 0;
        std::int32_t to = 0;
        bool operator==(const Added&) const = default;
    };
    // `gate` (CountGate(): the count gate is wrapped in): each waiting credit adds 1 to its counter (read n, write
    // n + 1; k credits of one counter: one write of n + k). No gate (the Lichii emulator): a counter still at 0 (or
    // below) is set to 1, one above 0 is left as it is (a copy's own death here counted it). A read or write that
    // fails keeps them for the next call (the game's queue was full). Returns the counters written.
    std::vector<Added> Apply(const ReadInt& read, const WriteInt& write, bool gate);
    std::size_t Waiting() const { return waiting_.size(); }
    // Drops the waiting credits that are no shared kill's (SharedCounter): the forms are off. Returns how many.
    std::size_t KeepShared();
    // The save left (title, load): its waiting credits are dropped, never written into the next save.
    void Clear() { waiting_.clear(); }

private:
    std::deque<std::uint32_t> waiting_;
};

// The counters are read again this often (a kill shows in the list within this; a load changes the whole set).
inline constexpr std::uint64_t kReadMs = 500;

// The module frame (present thread), every frame. `switch_on`: forms on (LICHII_COOP_ENEMY_FORMS, CoopEnemyForms::
// SwitchOn); off: nothing unlocked, and only a shared kill's credit is written (fix-seed-tracker-marks-0153: a boss
// another player's hit killed is beaten in our save too; the count gate is off then, so a copy's own death here may
// have counted: a counter at 0 becomes 1, one above 0 stays). `in_play`: a save is loaded and the game runs
// (main_base != 0 and the flags are readable); not: nothing unlocked, waiting credits dropped. `kinds`: the form kinds.
// `all_unlocked` (CoopEnemyFormsGame::AllUnlocked: Unlock forms, live): in play, every one of `kinds` is unlocked
// (Book::Read `all`); credits are still written as without it. When it differs from the last in-play frame's, the
// Book is rebased (the next read is a baseline: a flip announces nothing) and one line "unlock rule: by kills|all open"
// is logged. Returns the lines to log (a kind unlocked or locked, a credit added, the rule changed); none most frames.
std::vector<std::string> Frame(bool switch_on, bool in_play, const std::vector<std::string_view>& kinds,
                               const ReadInt& read, const WriteInt& write, std::uint64_t now_ms, bool all_unlocked);

// For forms-ui-342 and the start rules (any thread).
bool Unlocked(std::string_view kind);
std::vector<std::string> UnlockedKinds();
// Goes up each time the unlocked set changes (a kill of a new kind, another save loaded, back to the title).
std::uint64_t Generation();
// design-form-unlock-counts (any thread): Book::ProgressOf of the module's book (for the swap menu's "Wolfos  2/8").
std::optional<Progress> ProgressOf(std::string_view kind);
// For forms-sync-342 (any thread): another game landed a kill for us; `counter_hash` is CounterFor(the dead enemy's
// actor)->hash in that game. False: not a counter (dropped) or too many waiting.
bool Credit(std::uint32_t counter_hash);
// (any thread) The last Frame had the forms on and a save in play: a credit now is written, not dropped.
bool InPlay();
// (any thread) The last Frame had a save in play, forms on or off: a shared kill's credit now is written.
bool SaveInPlay();

// design-form-unlock-banner (any thread): a frame with no player reading (a reload, a death, a load): Book::Rebase.
void Loading();
// The kinds earned during play since the last call (Book::TakeNew), for the unlock notice (coop_form_unlock_notice.h).
std::vector<std::string> TakeNewlyEarned();
// One log line after a baseline read whose counts differ from the last one said since the title: "form unlock notice:
// baseline (N kinds on, E earned)" (E: kinds whose own counter passes the gate). With every form open (All open) the line
// also lists each kind on the way: "; would unlock at: Enemy_Wolfos 2/8, ..." (design-form-unlock-counts: the
// owner's playtest kit shows his counts). None most frames.
std::optional<std::string> TakeBaselineLine();

}  // namespace CoopEnemyFormsUnlock
