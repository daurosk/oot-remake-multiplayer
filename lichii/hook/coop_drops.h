// SPDX-License-Identifier: GPL-3.0-or-later
//
// Shared drops (docs/objects.md, "Drops"): the rupees, hearts and ammo that
// an enemy, a pot, grass or a rock leaves are the same in every game, and one
// player picking one up takes it away in all of them. On unless
// LICHII_COOP_DROPS=0; needs the svc cave (puppets or spawn on).
//
// Every game's own game still rolls its own drop when the thing dies or
// breaks there. Nothing in the game is patched; the list of actors is watched:
//
// - A drop actor that turns up is announced with DROP_SPAWN (its own id).
// - Two announcements from different games, near in place and time, are the
//   rolls for the same thing. One stays: the one whose maker owns what
//   dropped it, then the one from the lower player number. Every game works
//   that out from the announcements alone, so all agree whatever order they
//   came in.
// - A game holding a losing roll deletes that actor, or keeps it as the
//   winner's when it is the same kind of drop. A game with no actor for the
//   winner creates one through the spawn director.
// - A drop that leaves our list while our Link stands on it was picked up, one
//   that leaves with Link near blinked out: DROP_TAKE, and every game deletes
//   its own. Further away it was only unloaded here.
// - A game that enters a scene sends DROP_ASK; the others tell the drops they
//   still have again.
//
// Sync and Remover need no emulator code and are tested in
// tests/lichii/drops_test.cpp.
#pragma once

#include <chrono>
#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "coop/protocol/messages.hpp"
#include "coop_puppet.h"

namespace Core {
class System;
}
namespace coop::host {
class Session;
}
namespace coop::net {
struct Event;
}

namespace CoopDrops {

using coop::protocol::Vec3;

// The actors that are drops: rupees, recovery hearts, magic jars, arrows,
// bombs, nuts, seeds and sticks to pick up. Ones the game made (no placement
// hash) are rolled per game and matched; placed ones (a bush's or a grass
// tuft's fixed loot, #102) lie in every game with the same hash and only
// their pickup is shared.
bool IsDrop(std::string_view name);

// A placed drop whose pickup this file shares (bush and grass loot). Not a
// placed silver rupee: the dungeon key path removes that one (docs/items.md).
bool SharesPlacedPickup(std::string_view name);

// Row 168: a drop the game rolls from its OWN player's stock (the game's
// GameParameter/DropGlobalParam: DepletedInfoData raises an item's chance
// while that player runs low, with a bad-luck count per player): recovery
// hearts, magic jars, arrows, bombs, bombchus, nuts, seeds and sticks. Two
// games' rolls for the same pot differ by what each player has. So when two
// rolls for the same thing are of different kinds and one (or both) is a
// supply kind, that supply roll is its own player's: kept in its maker's game
// only, never made in another game (nobody else can take it), and out of the
// contest; the other roll is decided between the games as before. A stick for
// the torches when that player has none stays theirs whoever won the pot.
bool IsSupply(std::string_view name);

// design-drop-owner-roll-0142 phase 1: the owner's roll is the drop. A thing's common drop (IsDrop, not IsSupply:
// rupees, fairies) is rolled in ONE game, its roller: the game where it really dies. In every other game the copy's
// own drop create is stopped at the game's create request (hookshot's create wrap), keyed on WHO MADE it, never on how
// it died. Kill switch LICHII_COOP_DROPS_OWNER_ROLL=0: nothing stopped or sourced, every roll told with no source and
// paired by place and time as in v0.14.3 (Sync::Matches; fix-regress-lichii-0144). A roll whose maker the create wrap
// does not find is paired the same way with the switch on.
bool OwnerRollOn();
// One shared thing, as the present thread's last walk saw it (the verdict's inputs).
struct MakerRow {
    coop::protocol::ObjectId id;
    bool owned = false;           // our game owns it
    bool lifeless = false;        // an enemy whose life is not read (not a boss or a boss part): LifelessKillHere's set
    bool moved_by_us = false;     // our Link moves it live (WorldSync MovesHere)
    bool moved_by_other = false;  // another game's live moves placed it within kQuietUs (WorldSync MovedByOther)
    bool died_by_word = false;    // its roller's word said it dead first: an owner's OBJECT_REMOVE dead, a mover's break
    std::string name;             // its actor kind (design-child-ids-0142 P2: a copy maker's own fill, CoopChildProbe)
    std::uint8_t awaited = 0;     // design-child-ids-0142 P2: the owner's slot words for its children not yet bound here
    bool operator==(const MakerRow&) const = default;
};
// The roller verdict at a create, first match wins (design section 2, rules 1-7).
enum class Verdict : std::uint8_t {
    unshared,        // 1: the maker is no shared thing (solo, an unshared actor): pass, nothing sent
    by_word,         // 2: its roller's word said it dead before its death here: stop
    moved_here,      // 3: our Link moves it: pass, we roll
    moved_elsewhere, // 4: another game's Link moves it: stop, even when we own it
    owned,           // 5: we own it: pass, we roll
    lifeless,        // 6: a copy of a lifeless kind dies by our hand: pass, we roll
    copy,            // 7: any other copy: stop
};
inline Verdict VerdictOf(const MakerRow* row) {
    if (row == nullptr) return Verdict::unshared;
    if (row->died_by_word) return Verdict::by_word;
    if (row->moved_by_us) return Verdict::moved_here;
    if (row->moved_by_other) return Verdict::moved_elsewhere;
    if (row->owned) return Verdict::owned;
    if (row->lifeless) return Verdict::lifeless;
    return Verdict::copy;
}
inline bool Stops(Verdict v) { return v == Verdict::by_word || v == Verdict::moved_elsewhere || v == Verdict::copy; }
inline const char* VerdictName(Verdict v) {
    switch (v) {
        case Verdict::unshared: return "unshared";
        case Verdict::by_word: return "dead by its roller's word";
        case Verdict::moved_here: return "moved by our Link";
        case Verdict::moved_elsewhere: return "moved by another game's Link";
        case Verdict::owned: return "ours";
        case Verdict::lifeless: return "a lifeless copy killed here";
        case Verdict::copy: return "a copy";
    }
    return "?";
}
// Our game's own roll that passed, with the shared thing that rolled it (its source), for Sync's DROP_SPAWN.
struct RollSource {
    std::string name;
    Vec3 at{};
    coop::protocol::ObjectId source;
    std::uint64_t steady_ms = 0;
    bool roller = true;  // phase 2: false for a supply roll the verdict would stop (another game is the roller)
    bool owned = false;  // the verdict was 'ours' (DROP_SPAWN flag owned)
};
// The present thread publishes the rows each walk (address -> row); the create wrap (another thread) reads them.
class Makers {
public:
    // How far around the create's argument (a stack address in the caller's frame) the maker is looked for.
    static constexpr std::uint64_t kFrameReach = 0x200;
    static constexpr std::size_t kMaxRolls = 64;
    static constexpr std::uint64_t kRollKeepMs = 2000;

    void Publish(std::map<std::uint64_t, MakerRow> rows) {
        std::lock_guard lock(mutex_);
        rows_ = std::move(rows);
    }
    void Clear() {
        std::lock_guard lock(mutex_);
        rows_.clear();
        rolls_.clear();
    }
    bool Empty() const {
        std::lock_guard lock(mutex_);
        return rows_.empty();
    }
    // Guess (design N2, until the phase 0 'dropprobe' lines are read): the dying thing's actor address is a word in
    // the drop create's caller frame, kFrameReach either side of the create argument. The word nearest the argument
    // that is a shared thing of the last walk is the maker; `offset` says where (for the log). nullopt: none there.
    struct Found {
        std::uint64_t address = 0;
        MakerRow row;
        std::int64_t offset = 0;
    };
    template <typename Read>
    std::optional<Found> InFrame(Read&& read, std::uint64_t arg) const {
        if (arg < kFrameReach || (arg & 7) != 0) return std::nullopt;
        std::uint64_t words[(2 * kFrameReach) / 8] = {};
        if (!read(arg - kFrameReach, words, sizeof(words))) return std::nullopt;
        std::lock_guard lock(mutex_);
        if (rows_.empty()) return std::nullopt;
        constexpr std::size_t kMid = kFrameReach / 8;
        constexpr std::size_t kCount = (2 * kFrameReach) / 8;
        for (std::size_t step = 0; step < kCount; ++step) {  // the argument's word, then +8, -8, +16, -16 ...
            const std::size_t i = step % 2 == 0 ? kMid + step / 2 : kMid - (step + 1) / 2;
            const auto it = rows_.find(words[i]);
            if (it != rows_.end()) {
                return Found{it->first, it->second,
                             static_cast<std::int64_t>(i * 8) - static_cast<std::int64_t>(kFrameReach)};
            }
        }
        return std::nullopt;
    }
    void NoteRoll(RollSource s) {
        std::lock_guard lock(mutex_);
        if (rolls_.size() >= kMaxRolls) rolls_.pop_front();
        rolls_.push_back(std::move(s));
    }
    // The rolls noted since the last call, younger than kRollKeepMs.
    std::vector<RollSource> TakeRolls(std::uint64_t steady_ms) {
        std::lock_guard lock(mutex_);
        std::vector<RollSource> out;
        for (auto& r : rolls_) {
            if (steady_ms - r.steady_ms <= kRollKeepMs) out.push_back(std::move(r));
        }
        rolls_.clear();
        return out;
    }

private:
    mutable std::mutex mutex_;
    std::map<std::uint64_t, MakerRow> rows_;
    std::deque<RollSource> rolls_;
};
// Verdict rule 2 for a WORLD_BREAK written into one of our actors: is it the roller's word? Decided once, in the walk
// it is written. Not for a thing we own that nobody else moves: that is a copy's break told to its owner, the
// breaker's own roll was stopped (rule 7) and ours is the only one (rule 5; without this neither game rolled and a pot
// or a palm fruit broken by a player whose game does not own it left no rupee). Kept until the actor goes: an owner
// that broke its own thing may hand us the id before our copy is done breaking (a crate takes seconds).
class BreakWords {
public:
    bool IsWord(std::uint64_t address, bool written, bool owned, bool moved_by_other) {
        if (!written) {
            words_.erase(address);
            return false;
        }
        return words_.emplace(address, !owned || moved_by_other).first->second;
    }
    // Forgets the actors that are no longer in the walk's rows.
    void Keep(const std::map<std::uint64_t, MakerRow>& rows) {
        std::erase_if(words_, [&rows](const auto& w) { return !rows.contains(w.first); });
    }

private:
    std::map<std::uint64_t, bool> words_;
};
inline Makers& TheMakers() {
    static Makers makers;
    return makers;
}
// The clock RollSource::steady_ms is on (the create wrap's thread and the present thread).
inline std::uint64_t SteadyMs() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                          std::chrono::steady_clock::now().time_since_epoch())
                                          .count());
}

// One drop actor of one walk.
struct Seen {
    std::uint64_t address = 0;
    std::string name;
    Vec3 position{};
    // The placement hash of a placed drop (bush and grass loot: every game
    // has its own, same hash); 0 for one the game made.
    std::uint64_t hash = 0;
};

// A pickup our game makes for our own player alone (a Trial of Courage supply, coop_rogue_prop_game.h). address: its
// actor, 0 while the director still makes it (then: this name, near this place).
struct LocalPickup {
    std::uint64_t address = 0;
    std::string name;
    Vec3 position{};
};

// A copy for the spawn director to make. `release`: it is made and known;
// the director lets go of its slot and leaves the actor alone.
struct Create {
    std::uint64_t key = 0;  // unique for this run
    std::string name;
    Vec3 position{};
    bool release = false;
};

// An actor of ours to delete.
struct Remove {
    std::uint64_t address = 0;
    std::string name;
    bool operator==(const Remove&) const = default;
};

class Sync {
public:
    // An actor this near a drop's place is that drop (a copy the director made, one unloaded and listed again).
    static constexpr float kMatchM = 3.0f;
    // fix-regress-lichii-0144 (v0.14.3's pairing, kept for a roll with no source): two games' rolls this near in place
    // and time (kMatchM) are the same thing's; the better one (Beats) is shown in every game, the other goes.
    static constexpr std::uint64_t kMatchUs = 3'000'000;
    // Gone from the list with our Link this near: picked up; this near: it
    // blinked out; further: unloaded here only.
    static constexpr float kTakeM = 2.5f;
    static constexpr float kNearM = 15.0f;
    static constexpr unsigned kGoneWalks = 2;
    // This many of our drops gone in one walk: the area was unloaded.
    static constexpr std::size_t kUnloadCount = 3;
    // design-drop-owner-roll-0142 phase 2: our supply roll for a thing another game rolls waits this long for the
    // roller's drop of the same kind for that source (then it is that drop), else it stays our player's own.
    static constexpr std::uint64_t kAdoptWaitUs = 500'000;
    // How long a called-off create's ghost is kept (its late actor is the director's, deleted). design-copy-giveup-
    // retry-0141 phase 2: a create is no longer given up on a clock of ours; only when the director gave it up
    // (SetGivenUp).
    static constexpr std::uint64_t kCreateWaitUs = 5'000'000;
    static constexpr std::uint64_t kDeleteWaitUs = 3'000'000;  // a delete that never came true
    static constexpr std::uint64_t kKeepUs = 60'000'000;       // a gone drop is remembered
    static constexpr std::uint64_t kTellAfterUs = 500'000;     // after a DROP_ASK
    // A pickup or blink-out is told this late, so that leaving the scene (or
    // more drops going: an unload) in the meantime can still call it off.
    static constexpr std::uint64_t kTakeHoldUs = 500'000;
    static constexpr unsigned kSendsPerSecond = 20;
    static constexpr std::size_t kMaxDrops = 256;
    // Network thread: DROP_SPAWN, DROP_TAKE, DROP_ASK. Applied on the next Tick.
    void Receive(const coop::protocol::Message& message);

    // Present thread, once per walk. `player` is our Link's place when the
    // walk saw it, `made` the copies the director holds (key to actor).
    void Tick(const std::string& scene, std::uint8_t self, std::uint64_t now_us,
              const std::vector<Seen>& seen, const std::optional<Vec3>& player,
              const std::map<std::uint64_t, std::uint64_t>& made,
              std::vector<coop::protocol::Message>& send, std::vector<Create>& creates,
              std::vector<Remove>& removes);

    // Out of the session: everything forgotten, the server's clock too.
    void Reset();

    // design-drop-owner-roll-0142 P1: our game's own rolls that passed the create wrap's verdict (Makers::TakeRolls),
    // before Tick: a fresh own drop of that name at that place (kRollAtM) is announced sourced.
    void AddRolls(std::vector<RollSource> rolls);
    static constexpr float kRollAtM = 1.0f;
    static constexpr std::uint64_t kRollKeepUs = 2'000'000;
    std::size_t Sourced() const { return sourced_; }  // own rolls announced with their source (we are the roller)
    // fix-regress-lichii-0144: own rolls whose maker the create wrap did not find (or the drops switch is off), told
    // with no source and paired by place and time as in v0.14.3 (Matches, Beats).
    std::size_t Paired() const { return paired_; }

    // How near our Link must be for a drop that left the list to count as
    // blinked out (kNearM; 0: never, only pickups are told).
    void SetNear(float metres) { near_m_ = metres; }
    // design-copy-giveup-retry-0141 phase 2: our create keys (Create::key) the spawn director gave up (its
    // CreateState given_up), told before each Tick. Such a drop is away here (a ghost kept for its late actor).
    void SetGivenUp(std::set<std::uint64_t> keys) { given_up_ = std::move(keys); }
    // fix-trial-prop-base-run-faults-0152, before each Tick: such an actor is no roll of our game: never told, its
    // pickup neither.
    void SetLocalPickups(std::vector<LocalPickup> pickups) { local_pickups_ = std::move(pickups); }
    static constexpr float kLocalPickupM = 2.0f;  // one still being made, on the list before its maker knows it

    // For tests and logs.
    std::size_t Live() const;       // drops this game shows or is making
    std::size_t Known() const { return drops_.size(); }
    std::size_t Refused() const { return refused_; }  // own rolls deleted (the roller's came first)
    std::size_t KeptOwn() const { return kept_own_; }  // own supply rolls kept here only (another kind won)
    std::size_t Adopted() const { return adopted_; }  // own rolls kept as another game's drop for the same thing
    std::optional<coop::protocol::ObjectId> IdOf(std::uint64_t address) const;
    std::vector<std::string> TakeNotes() { return std::exchange(notes_, {}); }
    // design-shared-pickups-0143 P2: the drops our own Link picked up, by the name of the drop actor and the last time
    // it was seen lying (CoopPickupShare's confirm). Only the fresh takes, when their DROP_TAKE is told (after
    // kTakeHoldUs; an unload calls them off first): a made drop gone beside our Link (reason picked_up), a placed drop
    // our Link stood on. Never the re-tell of placed takes for a player who came into the scene (an old pickup), never
    // a blink-out (reason gone), never another game's take.
    struct Picked {
        std::string name;
        std::uint64_t seen_us = 0;
        bool operator==(const Picked&) const = default;
    };
    std::vector<Picked> TakePicked() { return std::exchange(picked_, {}); }

private:
    enum class State : std::uint8_t {
        live,   // lies in every game
        lost,   // another roll for the same thing stayed
        taken,  // picked up or blinked out
        away,   // not in our game (unloaded, or the create failed)
    };
    struct Drop {
        coop::protocol::ObjectId id;
        std::string name;
        Vec3 origin{};    // where it was announced
        Vec3 position{};  // where it is now
        std::uint64_t time_us = 0;  // its maker's first sight
        bool owned = false;         // its maker owns what dropped it
        // design-drop-owner-roll-0142: the shared thing that rolled it, as its roller announced it.
        std::optional<coop::protocol::ObjectId> source;
        // Phase 2: another game's supply roll (IsSupply): its player's own, never made here; our own supply roll of
        // that kind for the same source is kept as it (then it is no longer personal).
        bool personal = false;
        State state = State::live;
        std::uint64_t address = 0;  // our actor of it
        std::uint64_t got_us = 0;   // when we learned of it
        std::uint64_t wait_us = 0;  // before a create
        std::uint64_t key = 0;      // the director's, once a create was asked
        bool made = false;          // the director reported it
        unsigned missed = 0;
        std::uint64_t seen_us = 0;  // the last walk our actor of it was on the list
        std::uint64_t done_us = 0;  // when it stopped being live
    };

    void Apply(std::uint8_t self, std::uint64_t now_us, std::vector<Remove>& removes);
    // fix-regress-lichii-0144: v0.14.3's pairing for rolls with no source (a maker the create wrap did not find, or the
    // drops switch off). Two rolls of two games are the same thing's when near in place and time, and at least one of
    // them has no source (two sourced ones are decided by their source, never by place). The better one: a sourced
    // roll, then the owner's, then the lower player number; every game decides the same from the same two messages.
    static bool Matches(const Drop& a, const Drop& b);
    static bool Beats(const Drop& a, const Drop& b);
    bool Beaten(const Drop& d) const;
    // Row 168: two rolls for the same thing (Matches) of another kind, one or both a supply kind: the supply roll is
    // its own player's (Personal), never made elsewhere.
    static bool Clash(const Drop& a, const Drop& b);
    void Sort(Drop& x, std::uint64_t now_us, std::vector<Remove>& removes);
    void Personal(Drop& d, std::uint64_t now_us, std::vector<Remove>& removes);
    void ForgetScene();  // another scene: its drops and waits, not the clock
    // Our own roll with no source (TakeSource none): adopted as another game's drop for the same thing, kept as our
    // player's own supply, deleted (beaten), or told unsourced.
    void Unsourced(const Seen& s, std::uint64_t now_us, std::vector<Remove>& removes);
    void Learn(const coop::protocol::DropSpawn& spawn, std::uint64_t now_us,
               std::vector<Remove>& removes);
    // `d` lost to `winner` (or was taken, with no winner): its actor goes to
    // the winner when that fits, else it is deleted.
    void Lose(Drop& d, Drop* winner, State state, std::uint64_t now_us,
              std::vector<Remove>& removes);
    void Delete(std::uint64_t address, const std::string& name, std::uint64_t now_us,
                std::vector<Remove>& removes);
    void Bind(Drop& d, std::uint64_t address);
    void Queue(coop::protocol::Message message);
    void Note(std::string text);
    // Placed drops (Seen::hash): a pickup here is told as a DROP_TAKE with a
    // placed id; one taken anywhere is deleted here whenever it shows up
    // while we stay in the scene.
    void TickPlaced(const std::vector<Seen>& seen, const std::optional<Vec3>& player,
                    std::uint64_t now_us, std::vector<Remove>& removes);
    struct PlacedDrop {
        std::uint64_t address = 0;
        std::string name;
        Vec3 position{};
        unsigned missed = 0;
        std::uint64_t seen_us = 0;  // the last walk it was on the list
    };
    std::map<std::uint64_t, PlacedDrop> placed_;               // hash: our actor of it
    std::set<std::uint64_t> placed_taken_;                     // hashes taken in this scene
    std::map<std::uint64_t, std::uint64_t> placed_deleting_;  // actor: when its delete was asked

    // A create that was called off before the director reported its actor.
    struct Ghost {
        std::string name;
        Vec3 position{};
        std::uint64_t since_us = 0;
    };

    std::string scene_;
    std::uint8_t self_ = 0;
    float near_m_ = kNearM;
    std::vector<Ghost> ghosts_;
    std::set<std::uint64_t> given_up_;  // SetGivenUp
    // Takes not told yet (kTakeHoldUs), with when the drop left the list.
    struct HeldTake {
        coop::protocol::DropTake take;
        std::uint64_t since_us = 0;
        Picked picked;  // (name empty: not a pickup of ours)
    };
    std::vector<HeldTake> held_;
    std::uint64_t last_now_ = 0;  // `now` never goes back inside Tick
    bool first_walk_ = true;
    std::set<std::uint64_t> old_;  // on the list at the first walk of a scene
    // Our own rolls left alone while listed, never told: our player's own supply roll (row 168, phase 2).
    std::set<std::uint64_t> own_;
    std::vector<LocalPickup> local_pickups_;
    // design-drop-owner-roll-0142 phase 2: our supply rolls for a thing another game rolls, waiting (kAdoptWaitUs)
    // for the roller's drop of the same kind for that source.
    struct Waiting {
        std::uint64_t address = 0;
        std::string name;
        coop::protocol::ObjectId source;
        std::uint64_t since_us = 0;
    };
    std::vector<Waiting> waiting_;
    std::map<coop::protocol::ObjectId, Drop> drops_;
    std::map<std::uint64_t, coop::protocol::ObjectId> bound_;  // actor to drop
    std::map<std::uint64_t, std::pair<std::string, std::uint64_t>> deleting_;  // actor: name, since
    std::map<coop::protocol::ObjectId, std::uint64_t> gone_unknown_;  // taken before we knew it
    // Our actors of drops that left the list far from Link (unloaded here), by address, until the scene
    // changes (player report 40, the rupee flood): one that is listed again is that drop again (bound back,
    // or deleted when it was taken or lost meanwhile), never a new roll told with a new id, which made every
    // other game make one more copy, whose own unload and return did the same.
    struct Unloaded {
        coop::protocol::ObjectId id;
        std::string name;
        Vec3 position{};
    };
    std::map<std::uint64_t, Unloaded> unloaded_;
    static constexpr std::size_t kMaxUnloaded = 1024;
    std::uint64_t counter_ = 0;
    std::uint64_t next_key_ = 1;
    std::uint64_t tell_at_ = 0;  // answer a DROP_ASK then
    std::deque<coop::protocol::Message> outbox_;
    double tokens_ = 0.0;
    std::uint64_t tokens_at_ = 0;
    std::size_t refused_ = 0;
    std::size_t kept_own_ = 0;
    std::size_t adopted_ = 0;
    std::vector<std::string> notes_;
    std::vector<Picked> picked_;  // TakePicked
    // design-drop-owner-roll-0142 P1: AddRolls, stamped with the Tick that took them (0: not yet).
    std::vector<std::pair<RollSource, std::uint64_t>> rolls_;
    std::size_t sourced_ = 0;
    std::size_t paired_ = 0;
    // The sourced roll our game made for a fresh own drop `name` at `at` (taken off the list), or none.
    std::optional<RollSource> TakeSource(const std::string& name, const Vec3& at);

    mutable std::mutex inbox_mutex_;
    std::vector<coop::protocol::Message> inbox_;
};

// The calc thread's side: deletes actors with the game's own delete request
// (0xa6490), each once, after checking that the address still holds a live
// actor of that name. Same cave contract as CoopPuppet::Director::Step.
class Remover {
public:
    static constexpr int kMaxCallsPerFrame = 8;

    // Present thread.
    void Want(std::uint64_t main_base, std::vector<Remove> removes);
    std::size_t TakeCount();  // deletes asked since the last call

    std::optional<CoopPuppet::Call> Step(CoopPuppet::Guest& guest, bool after_call,
                                         std::uint64_t result, std::uint64_t now_ms);

private:
    bool Alive(CoopPuppet::Guest& guest, const Remove& r) const;

    std::mutex mutex_;
    std::uint64_t base_ = 0;         // guarded
    std::vector<Remove> removes_;    // guarded
    std::size_t count_ = 0;          // guarded
    std::set<std::uint64_t> asked_;  // calc thread
    std::vector<Remove> work_;
    std::size_t next_ = 0;
    int calls_ = 0;
    std::uint64_t work_base_ = 0;
};

// The hook: present thread, once per frame after the session's frame.
void Frame(Core::System& system, coop::host::Session* session,
           const std::optional<std::string>& scene, std::uint64_t server_now_us);
// Network thread, from the session's on_event.
void OnEvent(const coop::net::Event& event);
// Present thread, after Frame: our own Link's pickups since the last call (Sync::TakePicked; design-shared-pickups-0143).
std::vector<Sync::Picked> TakePicked();
// Any thread, whenever they change (each walk that has any): the pickups made for our own player alone.
void SetLocalPickups(std::vector<LocalPickup> pickups);

} // namespace CoopDrops
