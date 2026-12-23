// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// design-boss-event-flag-0142 phases 1-3: a scene a boss asks for itself (BossCommon.StartEvent's IsRequestEvent,
// docs/boss-multiplayer.md "Who asks which scene") plays in a copy's game at its OWNER's ask, never because the copy
// ran ahead. Pure rules (tests/lichii/boss_ask_test.cpp); the glue (coop_boss_game.cpp Asks) feeds them:
// - the owner's game: its boss's flag rose -> OwnerRose; the boss's samples carry the mark (object component 36,
//   ObjectComponent::ask: the owner's rise count) for kMarkUs (OutFor);
// - a copy's game: the mark came (MarkIn); its copy's own request of one of that boss's scenes passes our event
//   request wrap (hookshot wrap 3, Gate) only if its owner asked within kOwnerAskUs, else it is answered "not taken"
//   (the game's own node asks again every frame) for at most kHoldMaxUs; when its owner asked and the copy's flag has
//   not risen within kForceAfterUs, the copy's flag is set (Due -> CoopBrainState::Table::ForceAsk) so its own AI
//   starts the same scene.
// No session (Solo): nothing is fed, the gate has no copy listed and lets every request through.

#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace CoopBossAsk {

inline constexpr std::uint64_t kOwnerAskUs = 10'000'000;   // an owner's ask lets its copies' requests through this long
inline constexpr std::uint64_t kForceAfterUs = 1'500'000;  // its copy's flag is set when it has not risen by then
inline constexpr std::uint64_t kSameAskUs = 1'000'000;     // a flag's rise this soon after Gate's mark is the same ask
inline constexpr std::uint64_t kHoldMaxUs = 90'000'000;    // a held copy request is let through after this (never stuck)
// fix-boss-end-hold-0144: shorter backstops. A copy whose death is said (its owner's life 0 or dead remove: the owner's
// boss IS dead) holds its own Die / Death ask at most kHoldDeadUs. An Appear or
// MiddleDemo of a live copy (and a live copy's death) keeps kHoldMaxUs; a dead copy's MiddleDemo (the sisters' merge,
// fix-twinrova-merge-0144) kHoldDeadUs.
inline constexpr std::uint64_t kHoldDeadUs = 5'000'000;
// boss-start-ask: a Gerudo thief's Arrest is not here: she caught ONE Link (IsRequestArrestEvent, set in his own game),
// so it is never held, never told and never a mark for the other games.
inline constexpr std::uint64_t kPassUs = 4'000'000;      // C1: one owner ask lets its copy's request through this long
// (past the requester's 3 s wait for a free moment: a request still waiting is the same ask)
// boss-start-ask: a live copy's Appear held here is told to its owner's game (AskOwner) at once and again this often
// while it is held (a lost message, another owner, an owner who was busy); held: asked by our game within kHeldNowUs.
inline constexpr std::uint64_t kTellOwnerUs = 3'000'000;
inline constexpr std::uint64_t kHeldNowUs = 500'000;
// A start let through without its owner (kHoldMaxUs): its owner's own ask this soon after it is not played here again.
inline constexpr std::uint64_t kPlayedAloneUs = 60'000'000;
// gohma-start-2: a boss's own start taken in our game is not played here again this long while that actor stays (an
// owner change, the owner's mark again). Longer than the owner answers a late ask (Director::kOwnStartUs, 60 s).
inline constexpr std::uint64_t kStartPlayedUs = 90'000'000;
inline constexpr std::uint64_t kMarkUs = kOwnerAskUs;      // the owner's mark rides the boss's samples this long

// One boss of the walk in our game (the glue's Publish, every frame).
struct Boss {
    std::uint64_t key = 0;  // its actor
    std::string actor;      // its name
    bool copy = false;      // another player's
    bool dead = false;      // fix-boss-end-hold-0144: its death is said (CoopBossWatch::Read::dead)
};

enum class Verdict : std::uint8_t {
    pass,         // not a boss-asked scene, or no copy of its boss here, or ours: the game decides
    owner_asked,  // a copy's request, its owner asked within kOwnerAskUs: let through
    hold,         // a copy's request before its owner's ask: "not taken"
    held_too_long, // held its backstop (kHoldMaxUs, kHoldDeadUs): let through (the line says so)
    glue_asked,    // our scene glue asks it (another game started that scene: its owner asked): let through
    trial_refused  // design-rogue-bosses: a scene of a Trial run's mini-boss kind while one is live: "not taken"
};
inline constexpr std::uint64_t kGlueAskUs = 30'000'000;  // a scene our glue asks passes the gate this long
std::string_view VerdictName(Verdict v);

class Book {
public:
    // Every frame (the walk's bosses, owner and copy, dead ones too: the death is asked by a dead boss).
    void Publish(std::span<const Boss> bosses);
    // The owner's side: our boss's flag rose. (Not a boss with a per-player scene, the Gerudo thieves: the flag does not
    // say which scene it asks; Gate raises the mark when her death is asked.)
    void OwnerRose(std::uint64_t key, std::uint64_t now_us);
    // The mark for its next sample (nothing: none within kMarkUs). fresh: another mark than the last asked.
    std::optional<std::uint32_t> OutFor(std::uint64_t key, std::uint64_t now_us, bool* fresh);
    // A copy's side: the owner's mark on the samples of our copy at `key` (a new seq = a new ask).
    // `owner`: the player whose sample carried it (each owner game counts its own asks: another owner's seq is new).
    void MarkIn(std::uint64_t key, std::uint32_t seq, std::uint64_t now_us, std::uint8_t owner = 0);
    // Our copy's own flag rose.
    void CopyRose(std::uint64_t key, std::uint64_t now_us);
    // The copies whose flag is to be set now (each owner ask at most once), with their names.
    std::vector<Boss> Due(std::uint64_t now_us);
    // boss-start-ask: the start scenes (Appear) our copies ask and we hold, to be told to their owner's game now.
    std::vector<std::string> AskOwner(std::uint64_t now_us);
    // boss-start-ask: the live copies whose flag was set (Due) kForceAfterUs ago and whose game still asked nothing
    // (each owner ask at most once): the glue asks a waiting boss's start through its own body's performer.
    std::vector<Boss> Late(std::uint64_t now_us);
    // boss-start-ask: our own (not a copy) live boss of this name (nothing: none).
    std::optional<std::uint64_t> OursNamed(std::string_view actor) const;
    // gohma-start-2: our game's event manager took `request`. A boss's own start (Appear): it is never played here again
    // for kStartPlayedUs, and the others hear of it whoever owns her: played by a copy without its owner's ask, or lost
    // to another owner within kMarkUs, it is told (AskOwner); made ours within kMarkUs, our samples carry the mark.
    // Another scene (a death, a stage change) taken for a copy: a mark that comes within kMarkUs does not force it again.
    void StartTaken(std::string_view request, std::uint64_t now_us);
    // gohma-start-2: our game loaded a scene or a save (Game Over's Try Again): every boss is a new one, so no start
    // counts as played here (a new body can stand at the old one's address with no walk between).
    void Reloaded();
    // gohma-start-2: a copy asks the start our game played moments ago: our living boss of this name carries a new mark
    // (nothing when one is still out, or she is not ours). The games that played it keep it at that.
    void MarkAgain(std::string_view actor, std::uint64_t now_us);
    // gohma-start-2: every frame an event runs in our game: an owner's mark of a start we have not played waits for its
    // end (our own shut-in intro may end long after the others'), kHoldMaxUs at most.
    void Busy(std::uint64_t now_us);
    // Our scene glue asks for `request` itself now (coop_boss_scenes.h Actions::play: another game started it).
    void Allow(std::string_view request, std::uint64_t now_us);
    // The wrap (any game thread): our game asks for the event `request`. fix-boss-end-hold-0144: OUR boss's own request
    // of one of its scenes passes and counts as its owner's ask (as OwnerRose, at most once per kOwnerAskUs): the mark
    // then rides its samples even when its ask flag's rise was never read (Nabooru's Iron Knuckle, the thieves).
    Verdict Gate(std::string_view request, std::uint64_t now_us);
    // The gate's lines since the last take ("boss ask: ...").
    std::vector<std::string> TakeLines();
    void Forget();

private:
    struct Copy {
        std::uint32_t seq = 0;
        std::uint64_t asked_at = 0;  // the owner's last ask came (0: none)
        std::uint64_t rose_at = 0;   // our copy's own flag rose (0: never)
        bool forced = false;         // set for this ask already
        std::uint8_t owner = 0;      // whose seqs `seq` counts
        // The design (boss cutscenes together, C1): one pass per owner ask. The seq whose ask let our copy's request
        // through, and when it first did (repeats within kPassUs are the same ask: the game asks each frame until its
        // manager takes it); a later request of that ask is refused.
        std::uint32_t passed_seq = 0;
        std::uint64_t passed_at = 0;
        std::uint64_t forced_at = 0;  // boss-start-ask: when Due set its flag (0: not for this ask, or Late took it)
        std::uint64_t marked_at = 0;  // gohma-start-2: when `seq` came (asked_at moves on while our game is busy)
        std::uint64_t taken_at = 0;  // gohma-start-2: our game took its death or stage change then (StartTaken; 0: not)
        std::uint64_t played_alone_at = 0;  // boss-start-ask: its start was let through without its owner (0: not)
    };
    struct Owned {
        std::uint32_t seq = 0;
        std::uint64_t rose_at = 0;
        std::uint32_t sent = 0;
    };
    mutable std::mutex mutex_;
    std::vector<Boss> bosses_;
    std::map<std::uint64_t, Copy> copies_;
    std::map<std::uint64_t, Owned> owned_;
    struct Held {
        std::uint64_t since = 0;
        bool let = false;  // its "waited" line was said (once per hold)
    };
    std::map<std::string, Held, std::less<>> held_since_;  // by setting
    struct Start {
        std::uint64_t held_at = 0;  // our copy's game asked it last, and was held
        std::uint64_t told_at = 0;  // AskOwner gave it last (0: never)
        bool tell = false;          // gohma-start-2: played here, its owner may not have it: told once
    };
    std::map<std::string, Start, std::less<>> starts_;  // boss-start-ask: by setting
    std::map<std::uint64_t, std::uint64_t> played_;  // gohma-start-2: by actor: its own start was taken here then
    bool PlayedHere(std::uint64_t key, std::uint64_t now_us, std::uint64_t within_us) const;  // (lock held)
    std::map<std::string, std::uint64_t, std::less<>> allowed_;     // by setting: our glue asked it then
    std::map<std::string, std::uint32_t, std::less<>> said_;        // lines per setting and verdict (bounded)
    std::vector<std::string> lines_;
    // Owner ask seqs rise across every boss and never restart in this game (an Owned entry is dropped when its
    // boss is a copy a moment, and a count from 1 again could equal the copies' last seq: that ask would be lost).
    std::uint32_t next_seq_ = 0;
    void Say(std::string line);
    // A held setting is let through: its one "waited N s" line (lock held); drop: its hold is over.
    void Waited(std::string_view setting, Verdict v, std::uint64_t now_us, bool drop);
};
Book& TheBook();

// LICHII_COOP_BOSS_ASK=0: no gate, no mark, no forcing (the phase 0 lines stay).
bool On();

}  // namespace CoopBossAsk
