// SPDX-License-Identifier: GPL-3.0-or-later
// Local co-op's game side (docs/local-coop.md, step 2): CoopLocal::Game for
// a game whose Players read their pads through the wraps of patch 0017 (pads: patch 0016).
//
// Local player k (1 to 3) is the game's own Player_<Age>, made by the puppet
// Director as it makes another player's (coop_native_player.h: made, then
// left to the game's player code), with the number LocalNumber(k). Its pad is
// taken from player 1's merged pad and is Npad No.(k+1) (Hookshot's exports,
// patch 0016), and the Player's reads ask for that controller
// (coop_local_input.h). Views (step 3) and the session (step 4) come later.
//
// Everything outside (the pads, the Director's slots, guest memory) comes in
// through Deps, so the tests run it with no game.
#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "coop_local.h"
#include "coop_local_input.h"
#include "coop_local_view.h"
#include "coop_puppet.h"

namespace CoopLocalGame {

// The Device slot of the keyboard and mouse: player 1's only (v1: they stay
// in player 1's merged pad).
inline constexpr int kKeyboardSlot = 100;
// Npad No.(k+1) for local player k.
inline constexpr int NpadFor(int player) { return player; }
// Local player k's number in the puppet Director: past every session number
// (1 to kMaxPlayers), so it never meets a remote player's, and the same
// offline and online (the session's number for it is only on the wire,
// coop_local_net.h). The Director's live mask has a bit for each (< 32).
constexpr std::uint8_t LocalNumber(int player) {
    return static_cast<std::uint8_t>(coop::protocol::kMaxPlayers + player);
}
static_assert(coop::protocol::kMaxPlayers + CoopLocalInput::kMostExtra < 32);
// How far beside the first Link an extra player is made, world units, by seat.
inline constexpr std::array<CoopPuppet::Vec3, CoopLocalInput::kMostExtra> kBeside{{
    {1.0f, 0.0f, 0.0f}, {-1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}}};

// An extra local player in play, for the session (coop_local_net.h).
struct SeatNow {
    int player = 0;              // 1 to 3
    std::uint64_t actor = 0;     // its Player, 0 while it is being made
    std::string name;            // "Player <n>" unless the menu named it
    std::optional<std::uint32_t> color;
    bool operator==(const SeatNow&) const = default;
};

struct Pad {
    int slot = 0;
    std::uint32_t serial = 0;
    std::string name;
    int npad = 0;   // taken as Npad No.(npad+1); 0: in player 1's pad
};

struct Deps {
    // The exe's pads (hos_coop_pad_info / hos_coop_pad_take). Unset: no local co-op.
    std::function<std::vector<Pad>()> pads;
    std::function<bool(int slot, std::uint32_t serial, int npad)> take;
    // Whether the Player's wraps 16, 17 and 19 are in this game build.
    std::function<bool()> wraps;
    // The Director's slots (CoopPuppet::TheDirector().Slots()), the calc thread.
    std::function<std::vector<CoopPuppet::Director::SlotView>()> slots;
    // main's guest address (CoopRuntime::MainBase), for the controller manager.
    std::function<std::uint64_t()> main_base;
    // Guest memory, any thread.
    std::function<bool(std::uint64_t address, void* out, std::size_t size)> read;
    // Guest memory writes (the calc thread): the world layer's viewport (coop_local_view.h). Unset: no views.
    std::function<bool(std::uint64_t address, const void* in, std::size_t size)> write;
    std::function<void(const std::string&)> log;
};

// What the hook knows of the first Link this frame (calc thread).
struct Facts {
    bool game = false;                          // a game is running and its scene is known
    std::optional<CoopPuppet::Vec3> position;   // the first Link's
    bool adult = false;
};

// The proof that pad k drives local player k (coop_seen.h LocalPad, "coop: seen: local p<n> moved by pad <k>"): its
// Player's place when first seen, then one line once its reads were turned to its own controller (Redirected) and it
// has moved more than kMoved across the ground from there (up and down are not counted: a fall is not a pad).
// Once per pad pick (Pick); a new Player (a new scene) starts from its own first place. Pure: the calc thread.
class PadProof {
public:
    static constexpr float kMoved = 0.5f;   // metres (the game's units)
    // A new pad was picked for the player: everything again.
    void Pick() { *this = PadProof{}; }
    // Its Player this frame (0: none). True when it is another than last frame: the caller forgets its
    // "redirected" too, so only the new Player's own reads count.
    bool Actor(std::uint64_t actor) {
        if (actor == actor_) return false;
        actor_ = actor;
        start_.reset();
        return true;
    }
    // Its place this frame (nullopt: not read) and whether its reads were turned to its controller. True once.
    bool Saw(const std::optional<CoopPuppet::Vec3>& at, bool redirected) {
        if (said_ || actor_ == 0 || !at) return false;
        if (!start_) {
            start_ = at;
            return false;
        }
        if (!redirected) return false;
        const float dx = (*at)[0] - (*start_)[0], dz = (*at)[2] - (*start_)[2];
        if (!(dx * dx + dz * dz > kMoved * kMoved)) return false;   // (a NaN never counts)
        said_ = true;
        return true;
    }

private:
    std::uint64_t actor_ = 0;
    std::optional<CoopPuppet::Vec3> start_;
    bool said_ = false;
};

class Game final : public CoopLocal::Game {
public:
    explicit Game(Deps deps)
        : deps_(std::move(deps)),
          views_(CoopLocalView::Memory{deps_.main_base, deps_.read, deps_.write, deps_.log}),
          others_(CoopLocalView::Memory{deps_.main_base, deps_.read, deps_.write, deps_.log}) {}

    bool Supported() const override;
    std::vector<CoopLocal::Device> Devices() const override;
    bool InPlay() const override;
    bool Add(int player, const CoopLocal::Seat& seat) override;
    Made Added(int player) override;
    bool Remove(int player) override;
    void Apply(const CoopLocal::Status& status) override;

    // The calc thread, each frame before the puppets are planned.
    void See(const Facts& facts);
    // The puppet Director's targets for the local players (calc thread, from CoopPuppet::Publish).
    void AddTargets(CoopPuppet::Input& input) const;
    // A wrapped function (hos_coop_wrap): 16 and 17 open and close a Player's
    // read, 19 is getController (x0 manager, w1 index): x1 is turned to
    // controller k while an extra player's Player reads. 18 is the Player's
    // input-off check: answered "off" (1, the game's check not run) for an
    // extra player's Player whose controller the game does not have, so it
    // never reads player 1's pad. Returns hos_coop_wrap's value.
    int Wrap(std::uint32_t id, int phase, std::uint64_t* x) const;
    // Rows 368/369 (PadOf): a pad site gave extra player `player`'s Player its controller; noted for the proof line
    // (PadProof) once the game has that controller. Any thread.
    void PadRead(int player) const;
    // design-trial-seats-0145 S1: extra player `player`'s Seat is not up (downed in a run): wrap 18 answers "off" for
    // its Player whether the game has its controller or not, so nothing of its pad reaches its Link. Any thread.
    void SetStill(int player, bool still);
    // design-trial-seats-0145 S2: the buttons extra player `player` holds on its own controller (NpadOfHeld), read
    // from the game's controller manager (no pad hook); 0 with no such controller. Any thread (the seats' frame).
    std::uint64_t HeldButtons(int player) const;

    const CoopLocalInput::Players& Players() const { return players_; }
    // The extra players asked for (calc thread).
    std::vector<SeatNow> Seats() const;
    bool HasSeats() const;   // Seats() is not empty
    void Note(const std::string& line) const { Say(line); }
    // Tests (LICHII_COOP_LOCAL_VIEWS=<2 to 4>): the views split for that many players with no second player.
    void ForceViews(int players) { forced_views_ = players; }
    // Split screen (coop_local_layer.h SetUp, any thread): the game's Main scene has `views` views, the extra players'
    // layers `layers` (player 2 first). From the next frame the screen is split for that many players, in play or
    // not, each extra layer shows its player's Link (player 1's camera until that player is in).
    void UseSplit(int views, std::vector<std::uint64_t> layers);
    int SplitViews() const { return others_.Any() ? split_views_ : 0; }
    std::optional<CoopPuppet::Vec3> FirstLink() const { return facts_.game ? facts_.position : std::nullopt; }

private:
    struct Extra {
        bool wanted = false;
        std::string name;
        int device = -1;            // its pad's place now (it moves when an earlier pad leaves)
        int asked = -1;             // the device the menu asked for (a change of it is a new pick)
        std::uint32_t serial = 0;   // the pad's opening when it was taken: the seat follows this
        std::string pad;            // its name, to know it again when it comes back as a new opening
        bool lost = false;          // its pad is gone: waiting for it (said once)
        bool retake_failed = false; // a take in See failed (said once until it works)
        std::vector<std::uint32_t> known;   // the openings seen while it had its pad: never taken for it
        std::optional<CoopPuppet::Vec3> spot;   // where it is made: beside the first Link when asked
        std::optional<std::uint32_t> color;
    };
    static std::size_t Index(int player) { return static_cast<std::size_t>(player - 1); }
    std::optional<Pad> FindPad(int slot) const;
    void Follow(int player, const std::vector<Pad>& pads);
    bool TakePad(int player, int slot);
    void GivePad(int player);
    std::uint64_t ActorOf(int player) const;   // its Player once live, else 0
    std::uint64_t ReadingActor(std::uint64_t node) const;
    bool HasController(std::uint64_t manager, std::uint32_t index) const;
    void SayNoController(int player) const;
    void Say(const std::string& line) const {
        if (deps_.log) deps_.log("local co-op: " + line);
    }

    Deps deps_;
    CoopLocalView::Views views_;
    CoopLocalView::Others others_;
    int split_views_ = 0;
    std::mutex split_mutex_;
    std::optional<std::pair<int, std::vector<std::uint64_t>>> split_pending_;
    CoopLocalView::Want want_;   // from the last Apply
    int forced_views_ = 0;
    Facts facts_;
    std::array<Extra, CoopLocalInput::kMostExtra> extra_{};
    CoopLocalInput::Players players_;
    mutable std::array<std::atomic<bool>, CoopLocalInput::kMostExtra> no_controller_said_{};
    // The pad proof (PadProof): set on the game's threads when a read of player k was turned to its controller.
    mutable std::array<std::atomic<bool>, CoopLocalInput::kMostExtra> pad_redirected_{};
    std::array<PadProof, CoopLocalInput::kMostExtra> pad_proof_{};
    std::array<std::atomic<bool>, CoopLocalInput::kMostExtra> still_{};   // SetStill
};

// The one game side, made at module start (Hookshot). Install also installs
// its CoopLocal::Core. Null until then: the free functions do nothing.
void Install(Deps deps);
Game* Installed();
// The calc thread: Facts, then the Core's frame.
void Frame(const Facts& facts);
// CoopPuppet::Publish: the local players' targets.
void AddTargets(CoopPuppet::Input& input);
// The extra players asked for (calc thread); none before Install.
std::vector<SeatNow> Seats();
// The hook's local co-op step on a frame with co-op off (no session; docs/local-coop.md): split screen
// still runs then. Pure, so tests cover it; coop_hook.cpp's LocalFrameOff does the reads and calls.
class OffFrame {
public:
    // Whether the step runs: only with no session, and never while co-op is refused for a code mod
    // (issue 136: local co-op and the puppet Director then stay off too).
    static constexpr bool Runs(bool session, bool refused) { return !session && !refused; }
    // Whether this frame needs the full player read (scene, event, animation: what Publish uses): while
    // extra players are in play and on the frame after they all left (the last publish). Otherwise only
    // the first Link's position and age are read (all InPlay and Facts need), so solo play stays cheap.
    bool FullRead(bool seats) const { return seats || had_seats_; }
    // After the frame step: whether to publish the Director's targets. While there are extra players, and
    // once more on the frame they turn empty, so the Director gets no targets and deletes their Players.
    bool Publish(bool seats) {
        const bool publish = seats || had_seats_;
        had_seats_ = seats;
        return publish;
    }

private:
    bool had_seats_ = false;
};
// Whether any extra player is asked for (calc thread): Seats() without its list.
bool HasSeats();
// Game::SetStill (design-trial-seats-0145 S1); nothing before Install.
void SetStill(int player, bool still);
// design-trial-seats-0145 S2: a controller's held word (+0x114, CoopPlayerInput::addr::kPadHeld) as Switch NpadButton
// bits, A and B only (the revive's B, CoopDbno::pad::revive). The Player's own read takes the word in the game's
// button order, whose first two are controller bits 0 and 1 (coop_player_input.h, the out block's bit list), the same
// places as NpadButton A (1 << 0) and B (1 << 1). Not yet seen in a run: the seats' line 'local seat N: holds the
// revive' proves it in one.
inline constexpr std::uint32_t kHeldA = 1u << 0;
inline constexpr std::uint32_t kHeldB = 1u << 1;
constexpr std::uint64_t NpadOfHeld(std::uint32_t held) {
    return ((held & kHeldA) != 0 ? 1ull << 0 : 0) | ((held & kHeldB) != 0 ? 1ull << 1 : 0);
}
// Game::HeldButtons; 0 before Install.
std::uint64_t HeldButtons(int player);

// hos_coop_wrap; its return value.
int Wrap(std::uint32_t id, int phase, std::uint64_t* x);
// Rows 368/369 (the Player's real pad read, patch 0017 r2): the controller index an extra local player's Player
// reads (1-3), 0 for every other actor. Any thread.
int PadOf(std::uint64_t actor);
// Tests (LICHII_COOP_LOCAL=<slot>): at the first frame in play, local co-op
// starts with the keyboard for player 1 and pad `slot` for player 2.
void AutoStart(int slot);
// Tests: the views split for 2 to 4 players with no second player (LICHII_COOP_LOCAL_VIEWS).
void ForceViews(int players);
// Split screen's start (LICHII_COOP_LOCAL_SPLIT=<2 to 4>, the kit's local co-op): at the first frame in play local
// co-op starts by itself, player 1 with the keyboard (and the first controller when there is one for every player), players
// 2 to N with the next connected controllers (as many as are connected, at least one: it waits for one). SplitSeats
// is the choice, pure for the tests.
std::vector<CoopLocal::Seat> SplitSeats(int players, const std::vector<CoopLocal::Device>& devices);
// Asks for that start (the hook, once at module start from LICHII_COOP_LOCAL_SPLIT); tried each frame in play until
// it starts.
void SplitStart(int players);
// The game's Main scene was set up with `views` views (coop_local_layer.h SetUp): Game::UseSplit. Any thread.
void UseSplit(int views, std::vector<std::uint64_t> layers);
// The first Link's place this frame when in play (calc thread).
std::optional<CoopPuppet::Vec3> FirstLink();

}  // namespace CoopLocalGame
