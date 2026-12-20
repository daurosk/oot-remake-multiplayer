// SPDX-License-Identifier: GPL-3.0-or-later
//
// Shared item pickups, a host setting (design-shared-pickups-0143; docs/items.md "Rules").
//
// "Item pickups: Shared": a rupee, heart, magic jar or ammo drop one player picks up also raises every other player's
// own count of it, up to that player's own bags. Never a shared wallet: every count stays per player (game_items.cpp
// R::per_player); only the GAIN of a real pickup is told. The taker's game announces it (PICKUP_SHARE: kind + the
// drop's nominal amount from the game's own packs, coop_pickup_share_table.inc), every other game adds
// min(amount, its cap - its value). Not shared (the default, no line in coop-options.ini): nothing is read, sent or
// written.
//
// The rule, as the floor switch rule (coop_switch_stand_mode.h): the host's choice is saved in coop-options.ini
// (`pickups = shared`; no line: own) and read when this game starts hosting, so a change in a session
// takes effect at the next Host. It goes to the guests in the host's MOD_SETTINGS (491) as mod id "coop", key
// "pickups", value "shared" or "own"; the server keeps it for late joiners, and a host after a migration sends the
// setting in force. No entry (an older host): own. Race mode and Heroes vs Villains force it off (InForce).
//
// This file is the rule and the pure logic: no emulator code. P2: Share, the frame step (the sources are the drop
// sync's own pickups, CoopDrops::TakePicked; coop_hook.cpp gives it the game's store and sends what it returns).
#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "coop/host/flags.hpp"
#include "coop/protocol/messages/session.hpp"
#include "coop/protocol/messages/world.hpp"

namespace CoopPickupShare {

// --- The rule ---

inline constexpr std::string_view kModId = "coop";
inline constexpr std::string_view kKey = "pickups";

// This player's own choice for its next Host (the menu, coop-options.ini). Any thread.
void SetChoice(bool shared);
bool Choice();
// The connection events (CoopModShare, the network thread), as CoopSwitchStandMode's.
void OnWelcomed(bool hosting);
void OnHosting();
void OnHostSettings(const std::vector<coop::protocol::ModSetting>& settings);
// The host's rule for this session (own until told, or our own choice once we host). Any thread.
bool Setting();
// The rule in force: the host's rule, and neither race mode nor Heroes vs Villains on. Any thread.
bool InForce();
// The setting a host sends (always, "own" too): the host's rule, not what race mode makes of it.
coop::protocol::ModSetting AsSetting();
// The host's entry in `settings`, if it has one.
std::optional<bool> Of(const std::vector<coop::protocol::ModSetting>& settings);
// "coop: pickups: Shared (host)", "... Not shared (host)", "... Not shared (race mode)" / "(Heroes vs Villains)".
std::string ModeLine();

// --- What a pickup is ---

enum class Kind : std::uint8_t { rupee, life, magic, arrow, seed, stick, nut, bomb, bombchu };
inline constexpr std::size_t kKinds = 9;
inline constexpr std::size_t Index(Kind k) { return static_cast<std::size_t>(k); }
std::string_view Name(Kind kind);  // "rupee", "life", ...
std::optional<Kind> KindOf(std::uint8_t wire);

// A drop's kind and nominal amount (the game's own, coop_pickup_share_table.inc), by its actor name; nothing for a
// drop that is not shared (fairies, the silver rupee, Obj_Arrow_Fire, any other actor).
struct Pickup {
    Kind kind;
    std::uint16_t amount;
};
std::optional<Pickup> Lookup(std::string_view actor);

// The flags of a kind: our count, its cap (0 or missing: none of it), and a Bool that must be true (0: none).
struct KindFlags {
    std::uint32_t value;
    std::uint32_t cap;
    std::uint32_t needs;
};
const KindFlags& FlagsOf(Kind kind);

// Our own counts now (game thread): per kind, the value and the cap (a cap of 0 when `needs` is false); nothing for a
// kind whose flags the store does not have.
struct Count {
    std::int32_t value = 0;
    std::int32_t cap = 0;
};
using Counts = std::array<std::optional<Count>, kKinds>;
Counts Read(coop::host::FlagStore& store);

// --- The taker: confirm, then send ---

// A 2 s ring of our own counts (design 4.4 "Confirm rule"): a pickup the drop sync reports is shared only if our own
// count of that kind rose since the drop was last seen, or stood at its cap (the game took it for nothing); else it
// was a blink-out near our Link.
class Confirm {
public:
    static constexpr std::uint64_t kKeepUs = 2'000'000;
    void Sample(std::uint64_t now_us, const Counts& counts);
    // Our count of `kind` now minus its value at `since_us` (the last sample at or before it; the oldest kept if none).
    std::optional<std::int32_t> GainSince(Kind kind, std::uint64_t since_us) const;
    bool AtCap(Kind kind) const;
    bool Confirmed(Kind kind, std::uint64_t since_us) const;
    // Our counts at `since_us` (the last sample at or before it; the oldest kept if none).
    std::optional<Counts> At(std::uint64_t since_us) const;
    // The time of the sample At(since_us) uses.
    std::optional<std::uint64_t> SampleUs(std::uint64_t since_us) const;
    void Reset() { samples_.clear(); }

private:
    struct Sample_ {
        std::uint64_t at_us;
        Counts counts;
    };
    std::deque<Sample_> samples_;
};

// What the taker sends: confirmed pickups summed per kind, one PICKUP_SHARE per kind per 250 ms, seq + 1 each.
class Outbox {
public:
    static constexpr std::uint64_t kGapUs = 250'000;
    struct Sent {
        coop::protocol::PickupShare message;
        std::int32_t gave = 0;  // what our own game gave us of it (the run-time check of the table)
    };
    explicit Outbox(std::uint32_t epoch = 0) : epoch_(epoch) {}
    // A new connection: a new epoch, seq from 0, nothing kept.
    void Reset(std::uint32_t epoch);
    void Add(Kind kind, std::uint16_t amount, std::int32_t gave);
    std::vector<Sent> Due(std::uint64_t now_us);
    std::uint32_t epoch() const { return epoch_; }

private:
    struct Slot {
        std::uint32_t amount = 0;
        std::int32_t gave = 0;
        std::optional<std::uint64_t> last_us;
    };
    std::uint32_t epoch_ = 0;
    std::uint32_t seq_ = 0;
    std::array<Slot, kKinds> slots_{};
};
// "coop: pickup share: sent rupee x5 seq 3 (table 5, game gave 5)".
std::string SentLine(const Outbox::Sent& sent);
// A random epoch for a new connection (never 0).
std::uint32_t NewEpoch();

// --- The others: receive, then give ---

// Our own state when a gain is given (the game thread reads it).
struct Own {
    bool link = true;     // our Link is there (not loading, the title or a save load): else everything waits
    bool up = true;       // CoopDbnoGame::OurState() is up (not downed, spectating or out)
    bool formed = false;  // CoopEnemyFormsGame::OurFormOn(): our life is the form's
    bool event = false;   // our Link is in its own event (a chest's get scene; P2 part B)
};

struct Given {
    std::uint8_t from = 0;
    Kind kind = Kind::rupee;
    std::int32_t amount = 0;  // told
    std::int32_t given = 0;   // written
    std::int32_t capped = 0;  // lost to our cap (never banked)
    std::string_view dropped;  // not empty: none given, and why
};

// The messages of the others. Receive: the network thread; Apply: the game thread.
class Inbox {
public:
    static constexpr std::uint64_t kNoLinkUs = 30'000'000;  // a gain held longer for want of a Link is dropped
    // False: refused (rule off, bad kind or amount, our own, or a repeat of (epoch, seq) already taken).
    bool Receive(const coop::protocol::PickupShare& m, std::uint8_t our_number, bool in_force, std::uint64_t now_us);
    // Gives what is due (design 4.4 "Caps", "Hearts / magic", "No Link"); writes go to `store` (the hook: a
    // LinkBackedFlags over the game's store, so Life and MP reach Link's components).
    std::vector<Given> Apply(coop::host::FlagStore& store, const Own& own, std::uint64_t now_us);
    // A new connection: nothing held, nobody's seq known.
    void Reset();
    std::size_t held() const;

private:
    struct Held {
        std::uint8_t from;
        Kind kind;
        std::uint16_t amount;
        std::uint64_t at_us;
    };
    struct Seen {
        std::uint32_t epoch = 0;
        std::uint32_t seq = 0;
    };
    mutable std::mutex mutex_;
    std::vector<Held> held_;
    std::map<std::uint8_t, Seen> seen_;
};

// The receiver's log: given gains summed per (kind, sender), one line each at most once a second.
class GivenLog {
public:
    static constexpr std::uint64_t kEveryUs = 1'000'000;
    void Add(const Given& g);
    std::vector<std::string> Due(std::uint64_t now_us);

private:
    struct Sum {
        std::int32_t amount = 0, given = 0, capped = 0;
        std::uint64_t last_us = 0;
        bool logged = false;
    };
    std::map<std::pair<Kind, std::uint8_t>, Sum> sums_;
};
// "coop: pickup share: rupee x5 from player 2 dropped (no Link for 30 s)".
std::string DroppedLine(const Given& g);

// --- The frame step (P2) ---

// A drop our own Link picked up (CoopDrops::Sync::Picked): the drop actor's name and the last time it was seen lying.
struct Taken {
    std::string name;
    std::uint64_t seen_us = 0;
};

// One per game: the taker's confirm + outbox and the receiver's inbox, with the logs. Only ever run in a session with
// the rule in force (InForce); not shared = Frame never called = nothing read, sent or written.
class Share {
public:
    // N2 (design 2): after the first rupee gain given per connection, our wallet's live value (not a queued write) is
    // read this many frames later: "rupees held" or "did NOT hold".
    static constexpr int kRupeeCheckFrames = 10;

    // Network thread: another player's PICKUP_SHARE.
    bool Receive(const coop::protocol::PickupShare& m, std::uint8_t our_number, bool in_force, std::uint64_t now_us);
    // Any thread: a new connection (welcomed) or the session's end. Nothing held; the next Frame takes a new epoch.
    void Reset();

    struct Out {
        std::vector<coop::protocol::PickupShare> send;  // the session channel, as DROP_TAKE
        std::vector<std::string> log;
    };
    // Game thread, once per frame while the rule is in force. `game`: the game's store (our counts); `give`: where gains
    // are written (the hook: a LinkBackedFlags over `game`, so Life and MP reach Link). `taken`: our Link's pickups
    // since the last frame. `rupees_live`: our wallet's applied value (N2's read-back; called only while it waits).
    Out Frame(coop::host::FlagStore& game, coop::host::FlagStore& give, const std::vector<Taken>& taken, const Own& own,
              std::uint64_t now_us, const std::function<std::optional<std::int32_t>()>& rupees_live = {});
    // Game thread, a frame with the rule not in force (race mode or Heroes vs Villains came on): gains still held
    // are dropped, nothing is given.
    void Off();

    // P2 part B (design 4.4 "Chests"): a chest's opened flag rose in our game, not written there for another
    // player (the hook's poll). A window opens until our Link's get scene ends (kChestUs at most; none within
    // kChestNoEventUs: not our opening, nothing sent). At its end, each count (rupees, ammo; not life or magic) that
    // rose in it with its cap unchanged is sent as kind + what we gained (no table for chests): our gain, less what
    // the others' pickups gave us meanwhile. A rise with a new bag or quiver is the chest's key item and its grant
    // (the flag share's): not sent.
    static constexpr std::uint64_t kChestUs = 5'000'000;
    static constexpr std::uint64_t kChestNoEventUs = 1'000'000;
    static constexpr std::uint64_t kChestBeforeUs = 300'000;  // the base: our counts just before the poll saw it
    void ChestOpened(std::uint64_t now_us);

private:
    std::atomic<bool> reset_{true};  // (the first Frame takes an epoch too)
    Confirm confirm_;
    Outbox outbox_;
    Inbox inbox_;
    GivenLog given_log_;
    std::uint64_t last_us_ = 0;
    struct ChestWindow {
        std::uint64_t since_us = 0;
        bool event_seen = false;
        Counts base{};
        std::uint64_t base_us = 0;  // the time of the base sample
    };
    // Rises of our counts that are no chest's, by when they reached our game: the others' gains given to us (at
    // the give) and our own shared drop pickups (at the drop's last sighting). A chest's gain is less the ones
    // between its base sample and its end sample (else a friend's gift given just before the window opened would
    // be sent back as our chest's).
    struct NotChest_ {
        std::uint64_t at_us;
        std::size_t kind;
        std::int32_t amount;
    };
    std::deque<NotChest_> not_chest_;
    std::optional<ChestWindow> chest_;
    std::optional<std::uint64_t> chest_asked_;  // ChestOpened before the next Frame
    void ChestFrame(const Own& own, std::uint64_t now_us, Out& out);
    std::optional<std::int32_t> rupee_expect_;
    int rupee_frames_ = 0;
    bool rupee_checked_ = false;
};

}  // namespace CoopPickupShare
