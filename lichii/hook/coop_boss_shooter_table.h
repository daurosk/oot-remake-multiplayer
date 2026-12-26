// SPDX-License-Identifier: GPL-3.0-or-later
//
// The owner's game decides a boss's shots (rows 222, 286): the part with game memory. coop_boss_shooter.h says what
// is sent and why; this table holds it per boss part, answers the wrap of the game's three Shooter verbs and makes
// the owner's shots on our copies through the same verbs, called by our caller on the game's thread.
//
// - Ours (owner): each call the game took (prepare: a record, shoot and sleep: true) is added to the part's list and
//   goes out in its samples. A shot stays in the list kKeepMs, then only its count is sent.
// - A copy: until the owner's first list comes (an older owner) its own AI's calls run, as before. From then on
//   they are answered "nothing free" and not run, and the owner's are made here, in order, each once.
// - A copy's own AI goes on with the owner's shots (rows 222, 286, twinrova-fix-222). Its Prepare node
//   (ExecuteShooterPrepareWithTarget, main+0x28500cc) stores the record only when prepare answers >= 0, and the
//   attack's Shoot node comes after it. Answered "nothing free" every frame, a copy's sister held her attack pose and
//   never reached her Shoot node, so no shoot block was kept and the owner's shoots were not made (no template).
//   Now its own prepare is answered with a record we prepared for the owner (each once); its own shoot carries the
//   owner's next shoot of that key in its own call (the owner's key, our record, the owner's place written into the
//   node's own params: no template needed), or is answered true when we already shot that record for the owner.
// - Every call of a part's own AI (owner or copy) leaves its params block here (Template), so a copy has the block
//   of the node that would have shot. An owner's shot whose block this game's AI has not built yet waits kWaitMs
//   for it, then is counted as missed (nothing is guessed).
// - Hand-over, a new owner, or a gap in the owner's list: the records this game prepared for the old owner and did
//   not shoot are put back with the game's own sleep, and the copy goes on from the owner's newest shot.
//   Who still holds a record decides (twinrova-222, main+0x2850170): a Prepare node that has a record waits until the
//   game's ready check (main+0x2eb4460 -> main+0x3036770: the record's state +0xde == 1) is true and never asks
//   again, and the sleep ends that state. So a record our own AI was given stays with it when the part is made ours
//   (its node goes on and its own Shoot node shoots it; put back, the sister held her attack pose for good: row 222
//   after a hand-over), and is then counted as our own. Ours handed to another player: what our own AI
//   prepared and did not shoot or sleep waits as an orphan for the new owner's prepare of that key, and is put back
//   when unclaimed (boss-3p G3 below; kept awake for good, they used up the part's records, so the owner's
//   prepares found none free later).
// - Twinrova-286 (attacks not seen on a copy, with or without a hand-over):
//   - A copy that starts again (its first list, a new owner, a gap) makes the owner's open prepares (Plan): the
//     owner's next shoot is of a record held awake since before, and without our prepare of it that shoot found no
//     record here (not prepared) and was never shown. A new owner's list from its first shot on is made whole.
//   - Made ours with a record our own AI holds: the old owner's prepare of it goes into our first list (our record,
//     the old owner's place), so the copies make it and our own AI's shoot of it is shown there too.
//   - A copy's own prepare carries the owner's queued prepare of that key (the owner's asked record and place
//     written into the node's own params, the game's prepare runs, the node holds the answer): no block needed, and
//     the queue is not held up kWaitMs behind it.
//   - An owner's shoot with no shoot block here, of a record we hold: after kWaitMs it waits off the queue (parked,
//     kKeepMs more) for our own AI's Shoot node to carry it, so later shots of the part are not held up behind it.
// - boss-3p G3 (3+ players; also a gap in the owner's list, and ours handed on): a record our own AI's Prepare node
//   holds is never slept while we stay or become a copy. Slept, the node waited for good (nothing re-enters it: the
//   native re-choice sets the SAME brain verb, which makes no phase transition, crash-325), and a later "made ours"
//   whose plan is resume went on with it stuck: row 222's hang, after A->B then B leaves or goes down and C gets it.
//   Such a record (a `given` one at a new owner or a gap; our own AI's open one when ours is handed on) stays awake
//   as an orphan: the owner's next prepare of that key takes it (no prepare call: the owner's shoot of that record
//   is then carried by our node's own shoot, as any given record), made ours it is kept for our AI as before. It is
//   put back with the game's sleep only when our own AI asks prepare of that key again (its node holds no record
//   any more) or after kOrphanMs unclaimed (so no record stays awake for good).
// - Row 1005 (Ganon, Ganondorf, Phantom Ganon, Barinade: a copy's prepare refused from the owner's seq 1 on): what a
//   copy's own AI prepares before the owner's first list came is tracked (own_open) and, when the list comes, a
//   record its node still holds is kept awake as an orphan (boss-3p G3: the owner's prepare of that key takes it, else
//   it goes back). Untracked, it stayed awake for good (our AI's own sleep is not run from then on) and used up the
//   key's records. A refused call's note says the asked record, the game's answer and what of the key is held.
// - design-ganon-copy-shots-0144: the owner also sends what differs in each prepare's and shoot's params (Body,
//   component 39, for kBodyMs). A copy that has it builds the whole block itself: our AI need not have reached that
//   node (no template, no kWaitMs), and the shot goes the owner's way (a template's own vector was our AI's last). A
//   shoot our own AI carries gets the owner's plain words when its node's class is the same. Without one (an older
//   owner, a class we do not know, LICHII_COOP_BOSS_SHOT_BODY=0): the template path above.
//   A prepare's name is kept by the game's record, so it lies in our block's name area, written once, never changed.
// - Row 2207 (Barinade; also Ganon, Ganondorf, Phantom Ganon, Koume, Kotake, King Dodongo): "the game refused our
//   prepare". The game takes a prepare only when a record's bullet is asleep with nothing asked of it
//   (main+0x3036610). A key has few records (Barinade's beam 3, one made at first; the light ball 1).
//   - A Prepare node that is refused asks again each frame. Our caller asked once, often in the same frame as the
//     owner's sleep of that very record (its bullet goes to sleep in a later frame). Now it asks again, once a frame,
//     for kRetryMs (AskAgain); the part's calls for other records go on meanwhile. The same for a prepare our own
//     AI's node carried.
//   - An attack that is left puts every prepared record of its boss back with one call (OneShotPrapreShooterSleep,
//     main+0x2eb2850), not through the sleep verb we wrap. The owner's list never said it, so a copy held that
//     record for good; the copy's own AI does it to what we hold for the owner. Now the records themselves are looked
//     at once a frame (Follow): ours put back is listed as a sleep; a copy's is prepared again (once), as the owner
//     still holds it. An owner that prepares a record we still hold for it has freed it (an owner without this):
//     ours goes back first.
// - Row 2297 (Ganondorf's light ball, one record; the same for every key above): refused for all of kRetryMs with
//   nothing held, the key's record "shot" (state 2). A shot ball ends by itself in each game (a hit, a wall, its time:
//   main+0x3036530), which is no sleep call, so the owner's list does not say it. The owner's ball had ended, ours
//   still flew, and a flying ball's record takes no prepare: the owner's next ball was not made here. The owner's
//   prepare of a record is the proof that its last shot of it is over: ours is put to sleep then (EndOldShot; the
//   game's sleep takes any state but 5, main+0x2eb2760). Not said earlier: a ball aimed at our Link may still come at
//   them here after it ended in the owner's game.
// Solo, or a maker that is no synced boss part: nothing is read, kept or skipped.
#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "coop_boss_shooter.h"
#include "coop_caller_orders.h"
#include "coop_puppet.h"

namespace CoopBossShooter {

namespace addr {
inline constexpr std::uint64_t kMalloc = 0x14c6c90;         // main+, as coop_boss_orders.h
inline constexpr std::uint64_t kActorComponents = 0x270;    // an actor's shooter: [[actor + 0x270] + 0x3d8]
inline constexpr std::uint64_t kComponentShooter = 0x3d8;   // (coop_shooter_probe.h)
inline constexpr std::uint64_t kShooterOwner = 0x18;        // the shooter's actor (main+0x2eb1ef4)
inline constexpr std::uint64_t kActorPosition = 0x31c;      // 3 x f32 (coop_boss_aim.h)
}  // namespace addr

// Our block in guest memory (the game's malloc, once; the game only reads it and never frees it): the prepare params,
// the shoot params (room for the larger class), then the prepares' names.
inline constexpr std::size_t kNameRoom = coop::protocol::kMaxShooterBodyName + 1;
inline constexpr std::size_t kMaxNames = 16;
inline constexpr std::size_t kNamesAt = addr::kPrepareSize + addr::kShootSize;
inline constexpr std::size_t kBlockSize = kNamesAt + kMaxNames * kNameRoom;

// Guest memory on the wrap's thread; false: not read / not written.
using Reader = std::function<bool(std::uint64_t address, void* out, std::size_t size)>;
using Writer = std::function<bool(std::uint64_t address, const void* in, std::size_t size)>;

// A boss part the walk saw this round (coop_objects.cpp, with the native boss list). role: owner or copy.
struct Member {
    std::uint64_t actor = 0;
    Role role = Role::owner;
    std::uint8_t owner = 0;
    std::string name;
    // fix-shield-nut-not-back-0152: a plain enemy whose shot a shield sends back (CoopEnemyShots::FiresGuardBall). The
    // returner's game decides the hit: their own ball flies on into their copy of the enemy, whose hit goes to the
    // owner as any hit of theirs. Every other game's, the owner's too, ends just before the enemy, so one return is
    // one hit (the Deku Scrub brothers count them).
    bool guard = false;
};

struct Counts {
    std::uint64_t owner_kept = 0;     // our parts' calls the game took (sent)
    std::uint64_t owner_refused = 0;  // our parts' calls the game refused (not sent)
    std::uint64_t copy_skipped = 0;   // a copy's own AI calls not run (the owner's come)
    std::uint64_t copy_own_ran = 0;   // a copy's own calls run before the owner's first list came
    std::uint64_t made = 0;           // owner's calls made on a copy and taken by the game
    std::uint64_t refused = 0;        // made, and the game refused
    std::uint64_t no_template = 0;    // not made: this game's AI never built that key's block
    std::uint64_t not_prepared = 0;   // not made: a shoot or sleep of a record we never prepared
    std::uint64_t dropped = 0;        // not made: too many queued, or the part's shooter is gone
    std::uint64_t restarts = 0;       // a copy went on from the owner's newest (new owner, or a gap)
    std::uint64_t put_back = 0;       // prepared and never shot records put back with the game's sleep
    std::uint64_t own_given = 0;      // a copy's own prepare answered with a record we prepared for the owner
    std::uint64_t own_carried = 0;    // a copy's own shoot that carried the owner's (taken by the game)
    std::uint64_t own_shot = 0;       // a copy's own shoot answered true: we shot that record for the owner
    std::uint64_t kept_given = 0;     // made ours: a record our own AI holds kept for it, not put back
    std::uint64_t own_put_back = 0;   // handed on: our own AI's prepared, never shot records put back
    std::uint64_t session_end_put_back = 0;  // boss-3p G2: records put back as the session ended
    std::uint64_t open_made = 0;      // started again: the owner's open prepares queued (twinrova-286)
    std::uint64_t kept_sent = 0;      // made ours: a kept record's prepare put in our first list
    std::uint64_t prepare_carried = 0;  // a copy's own prepare that carried the owner's (taken by the game)
    std::uint64_t parked = 0;         // an owner's shoot with no block here waiting for our own AI's shoot
    std::uint64_t orphan_kept = 0;    // boss-3p G3: a record our node holds kept awake at a copy change
    std::uint64_t orphan_taken = 0;   // boss-3p G3: an owner's prepare that took such a record (no call made)
    std::uint64_t orphan_put_back = 0;  // boss-3p G3: such a record put back (our AI asked again, or unclaimed)
    std::uint64_t before_list_kept = 0;  // a copy's own record from before the owner's list, kept awake as an orphan
    std::uint64_t body_made = 0;      // of `made`: built from the owner's body (component 39)
    std::uint64_t body_carried = 0;   // of `own_carried`: with the owner's plain words (its way)
    // design-boss-rally-0151 P-A (rally balls: one ball, the owner's).
    std::uint64_t reflect_made = 0;      // a copy: the owner's reflect made here (RequestChangeStateReflected took)
    std::uint64_t reflect_refused = 0;   // made, and the game refused (the ball is gone or not in flight here)
    // fix-phantom-only-flies-r4-0152: not asked at all, its record's ball was asleep or only prepared (NotFlying).
    std::uint64_t reflect_not_flying = 0;
    std::uint64_t reflect_ended = 0;     // a copy: a reflected ball ended at its boss (within kEndM, our sleep)
    std::uint64_t own_reflected_refused = 0;  // a copy's own sleep or shoot of a reflected record, not run (PA-3)
    std::uint64_t returns_sent = 0;      // a copy: our Link sent the ball back, said to the owner
    std::uint64_t returns_unsent = 0;    // a copy: not said (the ball was reflected by the owner's call, a repeat, unknown)
    std::uint64_t returns_applied = 0;   // the owner: a return made (another player's, or our own Link's listed)
    std::uint64_t returns_held = 0;      // the owner: of those, the ball ended before the boss (the final volley)
    std::uint64_t returns_refused = 0;   // the owner: a return refused (repeat, too soon, too far, stale)
    // Row 2207.
    std::uint64_t asked_again = 0;     // the owner's prepares refused at first and asked again
    std::uint64_t prepare_over = 0;    // such a prepare the owner put back meanwhile: not made
    std::uint64_t owner_put_back = 0;  // the owner: its game put a prepared record back unseen, listed as a sleep
    std::uint64_t remade = 0;          // a copy: a record we held was put back here, prepared again
    std::uint64_t reclaimed = 0;       // a copy: the owner prepares a record we still held for it
    std::uint64_t old_shot_ended = 0;  // a copy: a shot the owner's game has ended, still flying here, ended (row 2297)
    // fix-rally-ball-origin-0152.
    std::uint64_t placed = 0;      // a copy: an owner's prepare with no place of its own given one here
    std::uint64_t not_placed = 0;  // such a prepare not made: no place was read here either
};

// A game's own call as phase 0 saw it, for phase 1 (same thread).
struct Seen {
    bool valid = false;
    Kind kind = Kind::prepare;
    std::uint64_t actor = 0;
    std::uint32_t key = 0;
    std::int32_t asked = -1;
    std::array<std::uint8_t, kTailSize> tail{};
    // A copy's own shoot that carries the owner's (the owner's seq; local: our record it shoots).
    bool carry = false;
    // A copy's own call before the owner's first list came (it ran): its records are tracked (own_open), so the one
    // its node still holds when the list comes waits as an orphan instead of using up the key's records for good.
    bool before_list = false;
    Shot owner{};
    std::int32_t local = -1;
    std::optional<Body> body;  // the owner's: what its copies need to build this block (component 39)
    std::string no_body;       // the owner's: why there is none
    bool carry_body = false;   // a carried shoot got the owner's plain words too
    std::uint64_t refused_ms = 0;  // a carried prepare: Todo's
    bool remade = false;           // a carried prepare: Todo's
};

class Table {
public:
    static constexpr int kCallerOrder = CoopCallerOrders::kBossShooter;
    static constexpr std::size_t kMaxQueued = 16;
    static constexpr std::uint64_t kKeepMs = 3000;  // an owner's shot stays in its list this long
    static constexpr std::uint64_t kBodyMs = 400;   // a shot's body is sent this long (component 39)
    static constexpr std::uint64_t kWaitMs = 1500;  // a copy waits this long for its own AI's block
    static constexpr std::uint64_t kRetryMs = 1500;  // a refused prepare of the owner's is asked again this long
    // Row 2297: a shot no owner's record names is ended for a refused prepare only after it was refused this long.
    static constexpr std::uint64_t kUnnamedMs = 300;
    static constexpr std::uint64_t kOrphanMs = 5000;  // boss-3p G3: an orphan waits this long for the owner's prepare

    void SetOn(bool on);
    bool On() const;
    // LICHII_COOP_BOSS_SHOT_BODY=0: no body is read, sent or used (the template path only).
    void SetBodies(bool on);

    // now_ms: when (a kept record's prepare put in our first list is timed by it).
    void Publish(std::span<const Member> members, std::uint64_t now_ms = 0);
    // boss-3p G2: the session ended with our game still in its scene. Each copy part is made ours as a hand-over to
    // us would (Restart): a record our own AI's Prepare node holds is kept for it, every other record prepared for
    // the old owner goes back by the game's own sleep (awake for good, they used up the part's records: our own AI
    // found none free and the boss stopped shooting). The part stays a put-back-only leftover (no synced shooter any
    // more: OnCall leaves its calls to the game) until those sleeps are made; Publish keeps it meanwhile.
    void EndSession();

    // The wrap, phase 0, of prepare (x1 the params), shoot (x1 the params) and sleep (x1 the key, x2 the index):
    // x0 is the shooter. `module_call`: the thread runs one of the module's game calls. skip: the game's function
    // does not run and answers x0. `seen` is for OnDone when the function runs. `write` (a copy's shoot that
    // carries the owner's) writes the owner's fields into the node's own params at x1; empty: never carried.
    // `main_base`: names a shoot's class by its vtable (0: no bodies of shoots).
    Answer OnCall(const Reader& read, Kind kind, std::uint64_t x0, std::uint64_t x1, std::uint64_t x2,
                  bool module_call, Seen* seen, const Writer& write = {}, std::uint64_t main_base = 0);
    // Phase 1: what the game answered a call that ran.
    void OnDone(const Seen& seen, std::uint64_t x0, std::uint64_t now_ms);

    // Ours: the part's list for its samples (nothing: not ours). A list with seq 0 is sent too.
    std::optional<Shots> OwnerShots(std::uint64_t actor, std::uint64_t now_ms) const;
    // Ours: the bodies of its newest shots (nothing: none to send).
    std::optional<Bodies> OwnerBodies(std::uint64_t actor, std::uint64_t now_ms) const;
    // A copy's record for the owner's record `index` of `key` (nothing: not a copy's, or not known).
    std::optional<std::int32_t> LocalRecord(std::uint64_t actor, std::uint32_t key, std::int32_t index) const;
    // A copy's: the owner's list from its samples, then the bodies that came (joined by seq, in any order).
    void Receive(std::uint64_t actor, const Shots& shots);
    void ReceiveBodies(std::uint64_t actor, const Bodies& bodies);

    // design-boss-rally-0151 P-A: a rally ball (IsRallyBall) sent back by a player's Link.
    static constexpr std::uint64_t kReturnGuardMs = 300;  // the owner: one return per record in this long
    // The owner: a held return whose sleep the game refused is asked again this often, this long at most.
    static constexpr std::uint64_t kHeldAgainMs = 30;
    static constexpr std::uint64_t kHeldKeepMs = 2000;
    // The owner: a player not the ball's target counts only this near it (PA-6). The distance is read on the walk after
    // the hit (every two frames), from Link's feet: an estimated 1.5 to 2 m at the hit (not measured), and the ball flies on at 7.2 to 19.2 m/s
    // (the bosses' LightBallSpeed, LightBallSpeedAtStrongParry): up to 1.3 m more at 30 fps, 1.9 m at 20 fps.
    static constexpr float kNearM = 4.0f;
    static constexpr float kEndM = 1.5f;    // a copy: a reflected ball ends this near its boss (PA-5)
    // fix/boss-rally-fable-0152: the ball flies at his body, not at his root: Phantom Ganon's ball passed 2 m over his
    // root and never came within kEndM, so it flew through him and out of the arena. It has reached him too when it is
    // over or under his root (kEndM sideways, kEndDownM below to kEndUpM above), or when it was within kPassM of him and
    // is kPassGrowM farther again (it flies past him).
    static constexpr float kEndUpM = 5.0f;
    static constexpr float kEndDownM = 1.0f;
    static constexpr float kPassM = 6.0f;
    static constexpr float kPassGrowM = 0.5f;
    // `nearest`: the least distance seen so far (start it far; kept by the caller between frames).
    static bool AtBoss(const std::array<float, 3>& ball, const std::array<float, 3>& boss, float& nearest);
    static constexpr std::uint64_t kReflectedKeepMs = 5000;  // a copy: a reflected ball not ended is let go
    // design-boss-rally-0151 P-C (R2): the owner's reflect of another player's return waits this long at most for
    // the next pick to be in its target slot 0 (Picked), so the boss's parry goes at the next player.
    static constexpr std::uint64_t kPickWaitMs = 250;
    enum class Verdict : std::uint8_t { applied, not_owner, repeat, too_soon, too_far, stale };
    static const char* NameOf(Verdict v);
    // The owner: another player's return (DAMAGE cause rally_return). `target`: the player the boss aims at now
    // (nothing: not known, any player counts). The first return of the owner's shoot seq wins; made by our caller
    // with RequestChangeStateReflected, then listed as a reflect for the copies.
    // `hold` (the final volley, CoopBossRally::Rally::Hold): the return is taken, but the ball ends here with the
    // game's sleep in place of the reflect, so it never reaches the boss; listed as a sleep, so every copy's ends too.
    Verdict ApplyReturn(std::uint64_t actor, const coop::protocol::RallyReturn& r, std::uint8_t from,
                        std::optional<std::uint8_t> target, std::uint64_t now_ms, bool hold = false);
    // R2: the next pick of `actor`'s rally is in its target slot 0 (CoopBossRally, Steer): its waiting reflects go.
    void Picked(std::uint64_t actor);
    // fix-phantom-ganon-rally-0152: a copy's ball that flies back because its owner's reflect was made here (not our
    // Link's return). A guard shot of ours another player sent back is such a ball too. False for any other.
    // fix-shield-nut-r3-0152: also while our caller's reflect of it is asked and its answer is not read yet.
    bool SentBackByOwner(CoopPuppet::Guest& guest, std::uint64_t ball) const;
    // fix-shield-nut-r3-0152: the copy whose guard shot `ball` is (0: a boss's, an enemy of ours, a
    // Scrub Brother's, not known).
    std::uint64_t GuardCopyOf(CoopPuppet::Guest& guest, std::uint64_t ball) const;
    // fix-rally-ball-waits-for-player-0152, the owner: another game says the ball of `r` ended there with no return
    // (rally_over) -> our ball of that shoot. 0: it is another shoot's, or it was sent back already.
    std::uint64_t OverBall(CoopPuppet::Guest& guest, std::uint64_t actor, const coop::protocol::RallyReturn& r) const;
    // A ball of record `index` of `key` of `actor` is in flight now (shot or sent back).
    static bool Flies(CoopPuppet::Guest& guest, std::uint64_t actor, std::uint32_t key, std::int32_t index);
    // fix-rally-ball-dies-on-copy-0152: the shot actor in record `index` of `key` of our boss `actor` (0: none).
    static std::uint64_t BallOf(CoopPuppet::Guest& guest, std::uint64_t actor, std::uint32_t key, std::int32_t index);
    // Our Link sent back `ball` (the walk: its Shootable state went to Reflected, or our Link's hit is in its lists).
    // Its record is looked up in each part's shooter (CoopShotReflect::FindRecord). The owner: the game did it,
    // listed as a reflect (once per shoot). A copy: said to the owner (TakeReturns), with the owner's record and
    // seq; never for a ball our caller reflected for the owner. True: listed or said.
    // `hold` (the owner only): as ApplyReturn's; the ball our game sent back is put to sleep on its way to the boss.
    bool OurReturn(CoopPuppet::Guest& guest, std::uint64_t ball, float link_distance, std::uint64_t now_ms,
                   bool hold = false);
    struct Return {
        std::uint64_t actor = 0;
        coop::protocol::RallyReturn rally;
        bool over = false;       // fix-rally-ball-waits-for-player-0152: not sent back: the ball ended here (SayOver)
        std::uint64_t ball = 0;  // (over) the shot actor: the caller says it for a rally ball only
    };
    std::vector<Return> TakeReturns();
    // The owner: held returns the game never let us end (kHeldKeepMs): the ball flies on, so the shoot may be returned
    // again, and the final volley must not count this one (CoopBossRally::Rally::NotHeld). `from`: 0 our own Link.
    struct Unheld {
        std::uint64_t actor = 0;
        std::uint8_t from = 0;
    };
    std::vector<Unheld> TakeUnheld();

    // The caller (coop_callers.h contract).
    std::optional<CoopPuppet::Call> Step(CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                         std::uint64_t main_base, std::uint64_t now_ms);

    void Reset();
    Counts GetCounts() const;
    std::vector<std::string> TakeNotes();

private:
    struct Todo {
        Shot shot;
        bool put_back = false;      // our own sleep of a record prepared for an old owner (local is the record)
        std::int32_t local = -1;
        std::uint64_t since_ms = 0;  // waiting for a template since (0: not yet)
        bool by_body = false;        // our caller's call was built from the owner's body
        bool end = false;            // a copy: our sleep of a reflected ball that reached its boss (local)
                                     // the owner: our sleep of a held return
        std::uint64_t wait_until = 0;  // R2: the owner's reflect waits for Picked until then (0: goes now)
        std::uint64_t refused_ms = 0;  // a prepare the game refused first then (0: not refused; AskAgain)
        bool asked_now = false;        // refused this frame: asked again in the next
        bool remade = false;           // a prepare made again because our game put the record back (Follow)
        std::uint8_t from = 0;         // a held return: whose (0: our own Link's)
    };
    struct Reflected {
        std::int32_t local = -1;     // our record
        std::uint64_t since_ms = 0;
        bool ending = false;         // our end of it is queued
        // fix/boss-rally-fable-0152: our own Link sent it back here (the owner's reflect has not come, or never comes:
        // its ball was gone). It ends at our boss all the same; SentBackByOwner does not count it.
        bool own = false;
        float nearest = 1.0e9f;      // AtBoss
    };
    struct Returned {
        std::uint32_t seq = 0;       // the owner's shoot seq of the ball
        std::uint64_t at_ms = 0;
        bool slept = false;          // the owner: its own AI has put the ball to sleep since
    };
    struct Kept {
        Template block;
        std::uint64_t shooter = 0;  // the shooter it was built for
    };
    using RecordKey = std::pair<std::uint32_t, std::int32_t>;  // key, the owner's index
    struct Held {
        std::int32_t local = -1;  // our record
        Shot prepare{};           // the owner's prepare of it (its place: sent again if the part is made ours)
        bool remade = false;      // made again once already (Follow)
    };
    // boss-3p G3: a record our own AI's Prepare node holds, kept awake at a copy change (header).
    struct Orphan {
        std::uint32_t key = 0;
        std::int32_t local = -1;
        std::optional<Shot> prepare;  // its prepare's place (sent again if the part is made ours)
        bool own = false;             // our own AI's open record (ours handed on), else a given one
        std::uint64_t since_ms = 0;   // (0: not yet stamped by Step)
    };
    struct Entry {
        Member member;
        Shots mine;                           // ours
        std::deque<std::uint64_t> mine_at;    // when each of mine.recent was taken
        std::deque<std::pair<std::uint64_t, Body>> mine_bodies;  // ours: when taken, what copies need to build it
        std::map<std::uint32_t, Body> bodies;  // a copy: the owner's, by seq
        bool started = false;                 // a copy: the owner's list has come
        std::uint32_t planned = 0;            // a copy: the newest owner seq queued
        std::deque<Todo> queue;
        std::deque<Todo> parked;              // a copy: owner's shoots waiting for our own AI's shoot to carry them
        IndexMap records;                     // a copy: the owner's records -> ours
        std::map<RecordKey, Held> held;       // prepared for the owner and not shot yet -> our record
        std::set<std::int32_t> given;         // records of `held` already answered to our own AI's prepare
        std::set<RecordKey> own_open;         // ours: (key, record) our own AI prepared and has not shot or slept
        std::map<std::pair<std::uint32_t, std::int32_t>, std::uint64_t> shot_for_owner;  // (key, our record) -> ms
        std::map<std::pair<Kind, std::uint32_t>, Kept> templates;  // by kind and key, the newest
        std::vector<Orphan> orphans;          // boss-3p G3: a copy: records our node holds, no owner's yet
        // design-boss-rally-0151 P-A, by the owner's record (key, the owner's index):
        std::map<RecordKey, std::uint32_t> shoot_seq;  // the owner's seq of its newest shoot of the record
        std::map<RecordKey, Reflected> reflected;      // a copy: reflected by our caller, not slept yet
        std::set<RecordKey> ended;                     // a copy: ended at its boss by us; the owner's sleep is not made
        // review-fable-boss-rally-0152: a copy: the owner's last prepare of a record. His parry shoots the same ball
        // again with no prepare, so one we ended at our boss is prepared again first (Step).
        std::map<RecordKey, Shot> last_prepare;
        // fix-rally-ball-origin-0152: a copy: where a ball that flies here was last seen at our boss (KeepPlaces).
        std::map<RecordKey, std::array<float, 3>> last_place;
        std::map<RecordKey, Returned> returned;        // the owner: returns made; a copy: returns said
        std::map<RecordKey, std::uint32_t> over_said;  // a copy: the shoot whose end here was looked at (SayOver)
        bool leftover = false;  // boss-3p G2: the session ended: only its put-backs are left to make (EndSession)
    };
    // fix-phantom-only-flies-r4-0152: the record's state when no ball of it flies (asleep 0 or prepared 1, read from
    // the game), else nothing. The game's Shooter::RequestChangeStateReflected (main+0x2eb3bd0 -> main+0x3036470)
    // writes the asked state 4 into ANY record, whatever its own state: asked of a ball that had gone to sleep
    // already (581b5f208 B owner: '- ...LightBall' at 21038, 'a return ... made' at 21072) it leaves his one LightBall
    // record (MaxActors 1) asked "reflected" with no flight to end it, and his attack is picked only while that ball
    // is at rest (ActionVerbContainerSelector FlyingBattle: PickConditionShootableRest LightBall 1), else Fly.
    static std::optional<std::uint8_t> NotFlying(CoopPuppet::Guest& guest, std::uint64_t shooter, std::uint32_t key,
                                                 std::int32_t index);
    void Note(std::string text);   // (mutex_ held)
    // `next`: the part's role from now on (a gap in the owner's list: still a copy). Made ours: the kept records'
    // prepares, for our first list (Publish adds them after the list is emptied).
    std::vector<Shot> Restart(Entry& e, Role next);  // (mutex_ held)
    void EraseHeld(Entry& e, RecordKey record);      // shot or slept (mutex_ held)
    // boss-3p G3 (mutex_ held): a copy's orphans each Step (taken by the owner's prepare, or put back unclaimed).
    void TakeOrphans(Entry& e, std::uint64_t now_ms);
    void PutBackOrphan(Entry& e, const Orphan& o);
    // Row 2207 (mutex_ held). Follow: once a frame, what the game itself did to the records we count as prepared.
    // AskAgain: puts the owner's refused prepare back in the queue, before the next call of its record; the calls of
    // other keys go on before both. True: it
    // waits there (or the owner put it back meanwhile: over); false: refused for kRetryMs.
    void Follow(CoopPuppet::Guest& guest, Entry& e, std::uint64_t now_ms);
    // fix-rally-ball-origin-0152 (mutex_ held): a copy, before an owner's prepare that names no bone or socket is made
    // here. One with no place of its own (PlaceUnset: the owner's bullet was awake, his parry of a returned ball) gets
    // the place the ball was last seen at our boss, else our boss's own place: ours may be asleep (ended at our boss,
    // burst here, never made here), and the game would wake it at 0 0 0. False: no place was read: it is not made.
    bool GivePlace(Entry& e, Shot& shot, const Reader& read);
    // review-fix-rally-ball-origin-0152 (mutex_ held): once a frame, a copy: where each ball in flight is while within
    // kPassM of our boss: where it left him, then the newest on its way back. A ball that bursts here at the player
    // (late against the owner's) still has a place on its line: his root is 2 m under it, and a leg shot from there
    // goes into the floor before the player.
    void KeepPlaces(CoopPuppet::Guest& guest, Entry& e);
    // fix-rally-ball-waits-for-player-0152 (mutex_ held): once a frame, a copy: a shot of the owner's that flies here no
    // more and that nobody sent back is over (it hit our Link, or missed): listed once for the owner (TakeReturns).
    void SayOver(CoopPuppet::Guest& guest, Entry& e);
    bool AskAgain(Entry& e, Todo t, std::uint64_t now_ms, bool front_in_flight);
    // Row 2297 (mutex_ held): once a frame, a copy: the shot that keeps a refused prepare's key full is put to sleep.
    void EndOldShot(CoopPuppet::Guest& guest, Entry& e, std::uint64_t now_ms);
    // The owner's prepare made in our `local` is a new ball: nothing said of the one before counts for it.
    static void NewBall(Entry& e, RecordKey record, std::int32_t local);
    // A held return's ball is still the one that was sent back: not slept, not shot or prepared anew (mutex_ held).
    static bool HeldFlies(const Entry& e, const Todo& t);
    void DropGame();               // (mutex_ held)
    const Body* BodyOf(const Entry& e, const Shot& shot) const;  // (mutex_ held)
    // Where a prepare's name lies: main's own "" or our name area (written once). 0: the area is full (mutex_ held).
    std::uint64_t NameAt(CoopPuppet::Guest& guest, std::uint64_t main_base, const std::string& name);

    mutable std::mutex mutex_;
    bool on_ = false;
    bool bodies_on_ = true;
    std::vector<std::string> names_;                        // in the name area, in order
    bool names_full_ = false;                               // said once
    std::set<std::pair<Kind, std::uint32_t>> no_body_said_;  // ours: calls with no body, noted once each
    std::map<std::uint64_t, Entry> entries_;  // by actor
    Counts counts_{};
    std::vector<std::string> notes_;
    std::vector<Return> returns_;  // a copy's returns for the owners
    std::vector<Unheld> unheld_;
    std::uint64_t main_base_ = 0;
    std::uint64_t block_ = 0;
    bool allocating_ = false;
    bool malloc_failed_ = false;
    enum class Pending : std::uint8_t { none, malloc, call } pending_ = Pending::none;
    std::uint64_t pending_actor_ = 0;
    std::uint64_t in_flight_ = 0;  // the shooter our caller's call is for (0: none): that call runs
};

Table& TheTable();

}  // namespace CoopBossShooter
