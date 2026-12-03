// SPDX-License-Identifier: GPL-3.0-or-later
//
// lift-anim-0131 (row 312, owner 2026-12-01: "add the native hold animation" ... "just have it built like how the game
// holds Ruto"): our own carried Link's pose on our own screen.
//
// Cause (owner-final2 A log, rc 6ed24e5e6, 'carried: our own Link plays ...'): while a lift places our Link, its own
// action AI is in the air (the lifter's places keep it off the ground) and plays Fall / Slide on its AS slot 0, and with
// lift-hold-0131's gravity 0 it stays in Fall: the game has no "carried" action for a Player. Its copies on the other
// screens already play the carried pose (kCarriedPose, "Eaten": Ruto's Act_LiftRest_Wait on a _Carry twin, Link's own
// Eaten_F / Eaten_B, the Like Like's hold, on a plain copy).
// Fix, the way the downed adult's lying pose is held (coop_dbno_body.h, rows 44 + 190): while our Link is carried
// (CoopLiftPlayerGame::Carried: asked yes, held or flying, until the landed place) the game's own AS command "Eaten"
// is played on his slot 0 through the game's play call (main+0x2022a0, the puppets' kPlayAs), and the game's own
// slot-0 plays for him are answered "played" and skipped (the same two wraps: patch 0049/0057's play request,
// patch 0059's slot play), so his Fall / Slide / Land never draw over it: no flashing between two poses. His action
// AI still runs (input is off; gravity 0); only what it draws on slot 0 is held. At the lift's end the hold lets go at
// once: the game's next play (its Fall, then Land) goes through.
// Never while our downed Link is held in its lying pose (that hold wins: one held Link at a time), never in solo play
// (no lift exists), only our own Link (the copies are the director's).
// Flicker guard: the pose is played only when slot 0 shows something else. If the game still puts another command
// on slot 0 past the skips (a play path neither wrap sees), the pose is played again at most kMaxReplays times a
// carry, then left to the game for the rest of it (logged), so a missed path can never flash every frame; a pose the
// AS does not take (slot 0 never shows it after kMaxFirstTries plays) is left the same way.
#pragma once

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>

namespace CoopPuppet {
class Guest;
struct Call;
}

namespace CoopCarriedPose {

inline constexpr std::string_view kPose = "Eaten";  // = CoopLiftPlayer::kCarriedPose (static_assert in the .cpp)
// carry-fable-6 (owner 2026-12-03 on rc0130-cand 897ffd877: "carry animation is still Link lying face down for the
// player that's being carried", then: "instead of doing the Ruto pose, just have Link not do any pose: just have Link
// stand"). What a carried Link SHOWS, on its own Link and on every copy of it: the game's own stand. kPose stays the
// name a carried player SENDS (every game, and older builds, know a carried player by it: CopyBusy, the lift's
// freshness, CarryPose below); only what is played for it changed. The Like Like's own 'Eaten' is not a carry and is
// played as it is (ShownCommand: carried only).
inline constexpr std::string_view kHeld = "Wait";
// The command a copy's AS is told for its player's `command`; `carried`: that player is carried now (CoopPose::AsShown).
inline std::string_view ShownCommand(std::string_view command, bool carried) {
    return carried && command == kPose ? kHeld : command;
}
inline constexpr int kMaxFirstTries = 3;   // plays before slot 0 first shows the pose; then: not taken
inline constexpr int kMaxReplays = 20;     // plays after it was shown once, a carry; then: left to the game

// The pure rule, one frame of our Link (the tests run it without a game).
class Rule {
public:
    enum class Do : std::uint8_t {
        nothing,
        play,      // play kPose on our Link's slot 0
        release,   // the hold is over (the lift ended, another hold, a new Link): the game's plays go through again
        refused,   // the pose never showed after kMaxFirstTries plays: left to the game this carry (say it once)
        flicker,   // kMaxReplays replays this carry: left to the game this carry (say it once)
    };
    // `carried`: a lift places our Link now; `actor`: our Link (0 none); `other_hold`: our downed Link is held in its
    // lying pose (CoopDbno::Body::Crawl::HeldActor); `slot0`: our Link's slot-0 command (nothing: not read); `pose`:
    // the command to hold (order 2: a third game's carrier holds its player's sampled Lift* command, which changes
    // from LiftUp to LiftWait to LiftThrow: a new command is played at once, not counted as a replay).
    Do Frame(bool carried, std::uint64_t actor, bool other_hold, const std::optional<std::string>& slot0,
             std::string_view pose = kPose) {
        const bool want = carried && actor != 0 && !other_hold;
        if (!carried) {
            given_up_ = false;  // the next carry tries again
            first_tries_ = 0;
            replays_ = 0;
            shown_ = false;
        }
        if (!want || given_up_ || (held_ != 0 && actor != held_)) {
            const bool was = held_ != 0;
            held_ = 0;
            if (want && !given_up_) {  // a new Link actor mid-carry (a load): starts over on it next frame
                first_tries_ = 0;
                replays_ = 0;
                shown_ = false;
            }
            return was ? Do::release : Do::nothing;
        }
        held_ = actor;
        if (pose != pose_) {
            pose_ = pose;
            shown_ = false;
            first_tries_ = 0;
        }
        if (!slot0) return Do::nothing;  // not read: nothing played blind
        if (*slot0 == pose_) {
            shown_ = true;
            return Do::nothing;
        }
        if (!shown_) {
            if (first_tries_ >= kMaxFirstTries) return GiveUp(Do::refused);
            ++first_tries_;
            return Do::play;
        }
        if (replays_ >= kMaxReplays) return GiveUp(Do::flicker);
        ++replays_;
        return Do::play;
    }
    // The Link whose slot-0 plays are skipped now (0: none).
    std::uint64_t Held() const { return held_; }
    // Whether the game's play of `command` on `slot` of the held Link is skipped (the pose itself never is).
    bool Skips(std::int32_t slot, std::string_view command) const {
        return held_ != 0 && slot == 0 && command != pose_;
    }
    const std::string& Pose() const { return pose_; }
    int Replays() const { return replays_; }

private:
    Do GiveUp(Do why) {
        given_up_ = true;
        held_ = 0;
        return why;
    }
    std::uint64_t held_ = 0;
    std::string pose_{kPose};
    int first_tries_ = 0;
    int replays_ = 0;
    bool shown_ = false;
    bool given_up_ = false;
};

// The calc thread's caller (CoopCallerOrders::kCarriedPose) and the game threads' skips (hookshot's play wraps).
class Body {
public:
    std::optional<CoopPuppet::Call> Next(CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                         std::uint64_t main_base, bool carried, std::uint64_t actor, bool other_hold);
    // Game threads: lock-free unless `actor` / `controller` is the held one (one compare for every other play).
    std::uint64_t HeldActor() const noexcept { return held_actor_.load(std::memory_order_acquire); }
    std::uint64_t HeldController() const noexcept { return held_controller_.load(std::memory_order_acquire); }
    bool SkipPlay(std::uint64_t actor, std::int32_t slot, std::string_view command);
    bool SkipSlotPlay(std::uint64_t controller, std::int32_t slot, std::string_view command);

private:
    enum class Pending : std::uint8_t { none, malloc, play };
    std::optional<CoopPuppet::Call> Play(CoopPuppet::Guest& guest, std::uint64_t actor, std::uint64_t main_base);

    std::mutex mutex_;
    Rule rule_;
    Pending pending_ = Pending::none;
    std::uint64_t block_ = 0;
    std::uint64_t block_main_ = 0;  // the game process (main) block_ is of (lift-throw-0131-2 review)
    bool tried_ = false;         // this frame's step done
    bool skip_said_ = false;     // the first skip of a carry logged
    std::uint64_t skipped_ = 0;  // the game's plays skipped this carry
    std::string last_seen_;      // slot 0 when the hold began (logged)
    std::atomic<std::uint64_t> held_actor_{0};
    std::atomic<std::uint64_t> held_controller_{0};
};

Body& TheBody();

// Order 2 (B #216, lift-anim-0131-2): the carrier seen on a third game. There the carrier is its real Player (the
// planner's third_lifter: its Lifter holds the carried player's liftable donor, ThirdHold), which takes no bones
// (Director::PoseFrame skips native slots), and its own action AI is never asked the game's Lift (verb 43, the
// action that plays Lift_Up_Ruto / Pose_Ruto / Lift_Throw_Ruto on the carrier's own screen): ThirdHold only puts its
// Lifter into the carry (state 3). So it walked arms down under the held donor. While its Lifter holds the donor
// (Slot::third_carried + third_last_held) and the carrier's own sample names a Lift* command (its own screen's carry,
// PLAYER_SAMPLE slot 0), that command is played on the real Player's slot 0 (the game's play call, as a puppet's) and
// its AI's own slot-0 plays are skipped by the same wraps, with the same Rule (flicker guard included). An entry not
// renewed for kStaleMs (its slot deleted or no longer native) skips nothing: a reused actor address is never held.
// The AS root's Lift* commands (LiftReady, LiftUp, LiftWait, LiftPut, LiftThrow, LiftDrop).
inline bool CarrierCommand(std::string_view command) {
    return command.size() > 4 && command.substr(0, 4) == "Lift";
}
// The carry command of a real Player whose Lifter holds an OBJECT for its player (rows 435/436). Its player's sample
// is a Lift* command only for the pick-up, the put and the throw (played as sampled); in between it is a stand or a
// move (the game shows the carry there by the Lift sub action, which the sample does not carry), and then the command
// is the lift-up itself: played once, it ends arms up (the owner saw exactly this on 4f9b8f29c's second pick-up).
// Not holding: the sample as it is.
inline constexpr std::string_view kHeldObjectCommand = "LiftUp";
inline std::string_view HeldObjectCommand(std::string_view sample, bool lifter_holds_object) {
    return lifter_holds_object && !CarrierCommand(sample) ? kHeldObjectCommand : sample;
}

// Row 384 part 2 (owner rc4: after a carry, on the OTHER screen the carrier stays in the carry pose and the carried
// player in the carried pose for ever; both fine on their own screens). A copy's AS is told its player's command
// (Director::Animate) only on frames the pose copy does not drive it; while it drives, the director forgot what it
// told the AS (puppet-anim #36/#41) and the AS loops its last command under the bone writes. During a carry that last
// command is a carry pose: kPose on the carried player's copy (CoopPose::AsShown: no bones, its AS shows the pose;
// on a _Carry twin Ruto's clip retargeted) and a Lift* on the carrier's copy. The carry ends (thrown, put down,
// dropped on a hit, freed, the carried or the carrier leaving, dying or warping) and the pose copy drives again the
// very next frame, so the AS was never told the carry was over: it kept the carry pose. So a carry pose the AS was
// last told is remembered under the pose copy (keep), and the first frame its player's command is no carry pose any
// more, that command is played once (replay); every other command is forgotten as before (forget).
inline bool CarryPose(std::string_view command) {
    return command == kPose || CarrierCommand(command);
}
// Row 399 (owner rc5, 384 still broken: B's screen kept A in the carried pose after B's carry, rc5 B 7487/7622 show
// the replay was made): a play is ONE step of Director::Animate. Its play's Finish leaves the frame set and the
// partial slots' syncs (slots 1..n follow slot 0, kSyncAsSlot) for the next calls; under the pose copy the very next
// call came here again, forgot the name and returned, so those steps never ran and slots 1..n kept 'Eaten' (synced to
// them during the carry, when Animate ran in full). `replay_owed`: a replay's frame set or syncs are still owed
// (finish: Animate goes on until it has nothing left to do, then the name is forgotten as before).
// Row 400 (owner rc6: "now theyre stuck in a different pose for the person who threw them"; rc6 B 22770: the one
// replay was 'Slide', the thrown player's command at the let-go, and after it the name was forgotten, so the AS was
// never told the 'Fall', 'Land' and 'Wait' that followed (A 24330) and kept 'Slide' on every slot the bones do not
// cover; B 22828-22847: B's own Lifter then took the copy again, unasked, and let it go by its own drop, after which
// nothing told the AS anything). One replay is not enough: after a carry the copy's AS FOLLOWS its player's commands
// (row 400: for 6 s; row 402: for good) (`following`: each new command played, and finished, as when the pose copy does not drive),
// from the carry-over replay or from the frame our own Lifter lets go of the copy (the game's drop or throw). Then the
// name is forgotten as before, with the AS on the player's last command (a landing's 'Wait', not a carry clip).
// Row 402 (owner rc7: "they get frozen in the animation they were in when they got dropped"; rc7 A 9337 'Wait' ->
// 'DamageS', A 9347 'carry over 1: its AS stays on DamageS'): the window's end left the AS on whatever it played then,
// and nothing told it a command again. No window now: once carried, the copy follows for good (Slot::carry_follow,
// cleared only with the slot).
enum class UnderPoseCopy { forget, keep, replay, finish };
inline UnderPoseCopy UnderPose(std::string_view told, std::string_view now, bool replay_owed = false,
                               bool following = false) {
    if (replay_owed) return UnderPoseCopy::finish;
    if (following) return now.empty() || now == told ? UnderPoseCopy::keep : UnderPoseCopy::replay;
    if (!CarryPose(told)) return UnderPoseCopy::forget;
    if (CarryPose(now)) return UnderPoseCopy::keep;  // still in the carry (or its last frames in the show delay)
    return UnderPoseCopy::replay;
}
// carry-fable-5, the carry walk layer (coord reports/carry-walk-layer.md; owner rc0130 0931c9bff: "Carry animation
// still sliding"). On its player's own screen a carried OBJECT shows as the game's 'LiftWait' on the Player's partial
// upper-body AS slot (the Lift sub action plays it) over the ordinary stand or move on slot 0; the sample carries
// slot 0 only. A real Player that holds an object for its player got one clip pinned on slot 0 ('LiftUp'), so under
// the pose copy, or with the pose copy overwritten by its own animation, its legs stood still while it was moved.
// The layer: 'LiftWait' asked on the upper slot U (the game's play call with the request's slot index U), and once U
// shows it, slot 0 follows its player's sampled command (its legs walk) instead of the pinned clip. It runs UNDER
// the pose copy at all times (nothing to detect): poses that take cover it, poses the game overwrites leave it
// showing. U is never guessed: it is read from our own Link's slots (the slot playing 'LiftWait', else a command
// whose name holds 'Upper': 'LiftWait' and 'ItemEmptyUpper' are the same command class in the AS file). No U: the
// pinned clip as before.
// carry-walk-fable-4 (owner rc0130 cd044db67: "gliding while carrying persists"; A 12223-12439: 'LiftWait' asked 17
// times on slot 1, never shown). The command was the wrong one. The game's own lift code (main+0x26b4fe8-0x26b50dc)
// asks 'LiftWait' on slots 0-3 (mask 0xf) only when the held thing's LiftableType is 1 (RockM: the command's whole
// tree is the one clip Lift_Wait_RockM, root node 8923); for every other thing it asks 'CommonUpper' on slots 1-3
// (mask 0xe: Upper, RightArm, LeftArm) over 'Wait' on slot 0. CommonUpper's tree picks Pose_<Type> / _Run by the AS
// variable LiftableType (coop::protocol::kAsVarIntNames; coord reports/asb-walk). So: CommonUpper on the three
// slots, LiftableType written, and slot 0 follows its player's sampled stand or move from the first frame (no
// pinned 'LiftUp', which was the glide: b1965401a).
inline constexpr std::string_view kWalkCommand = "CommonUpper";
// UsingItem's value under every 'Wait' path to a carry pose (coord reports/asb-walk/lt.out.txt: the UsingItem
// switches 201, 299, 710, 812, 909, 1714, case 3).
inline constexpr std::int32_t kUsingItemCarry = 3;
inline constexpr std::int32_t kUpperSlots = 3;  // kUpperSlot and the two after it (the game's mask 0xe)
// carry-walk-fable-2 (owner rc0130 3d547c248: "Walking around while carrying still glides"): U was looked for only on
// our own Link, as the slot playing 'LiftWait' or an '...Upper' command. The held player's Link never carries, so on
// the held game U stayed 0 for the whole session (B 16248, the one walk-layer line: slots 0 'Wait', 1 '', 4 'Wait',
// 6 voice), the layer never ran and the carrier's legs stayed on the pinned 'LiftUp' while its player's stick and
// places moved it (B: 'copy moves by their stick' 240, 519, 813 during the carries). The slot is the AS file's own:
// Player_Child.root.asb's slot table (header +0x24 = 9 slots, +0x28 = the table, 0x10 an entry; the adult file has
// the same layout) lists 0 Lower, 1 Upper, 2 RightArm, 3 LeftArm, 4 Face, 5 Finger, 6 Mouth, 7 MaskChange,
// 8 MaskEquip, and the game's name-to-slot lookup (main+0xacd6d0) returns the position in that list. So 'Upper' is
// slot 1 on every Player (slot 4, which follows slot 0 on our Link, is the face). A slot of our Link seen playing
// 'LiftWait' still overrides it (Director::UpperSlot).
inline constexpr std::int32_t kUpperSlot = 1;
inline bool UpperCommand(std::string_view command) {
    return command == kWalkCommand || command.find("Upper") != std::string_view::npos;
}
class WalkLayer {
public:
    enum class Do : std::uint8_t {
        nothing,
        play_upper,  // play kWalkCommand on slot Upper() of the real Player
        sync_upper,  // the layer is over: slot Upper() follows slot 0 again (the game's own slot sync), once
    };
    static constexpr std::uint64_t kAskGapFrames = 2;  // between two asks (a play shows from the next frame on)
    static constexpr int kMaxAsks = 90;                // asks a carry; then left as it is (said once: GaveUp)
    // One director frame. `want`: its Lifter holds an object, its sample is no Lift* command and its carry clip is
    // held; `upper`: the upper slot (0 or less: not known); `shows`: slot `upper` plays kWalkCommand now.
    Do Frame(bool want, std::int32_t upper, bool shows, std::uint64_t frame) {
        if (!want || upper <= 0) {
            if (asks_ > 0) sync_left_ = kUpperSlots;  // every slot asked goes back to following slot 0, one a frame
            asks_ = 0;
            shows_ = false;
            gave_up_said_ = false;
            if (sync_left_ <= 0) return Do::nothing;
            sync_slot_ = upper_ + (kUpperSlots - sync_left_);  // (upper_ kept for the sync)
            --sync_left_;
            return Do::sync_upper;
        }
        upper_ = upper;
        shows_ = shows;
        if (shows) return Do::nothing;
        if (asks_ >= kMaxAsks) return Do::nothing;
        if (asks_ > 0 && frame - asked_frame_ < kAskGapFrames) return Do::nothing;
        ++asks_;
        asked_frame_ = frame;
        return Do::play_upper;
    }
    bool Shows() const { return shows_; }  // slot 0 may follow the sample: the arms are up on the upper slot
    std::int32_t Upper() const { return upper_; }
    // The slot of the ask Frame just gave (play_upper): Upper(), +1, +2 in turn, so all kUpperSlots get the command.
    std::int32_t AskSlot() const { return upper_ + (asks_ > 0 ? (asks_ - 1) % kUpperSlots : 0); }
    std::int32_t SyncSlot() const { return sync_slot_; }  // the slot of the sync Frame just gave (sync_upper)
    bool Syncing() const { return sync_left_ > 0; }       // syncs still owed after the carry
    int Asks() const { return asks_; }
    bool GaveUp() {  // true once a carry, when the asks ran out without the slot showing it
        if (asks_ < kMaxAsks || shows_ || gave_up_said_) return false;
        gave_up_said_ = true;
        return true;
    }

private:
    std::int32_t upper_ = -1;
    std::int32_t sync_slot_ = -1;
    int sync_left_ = 0;
    int asks_ = 0;
    std::uint64_t asked_frame_ = 0;
    bool shows_ = false;
    bool gave_up_said_ = false;
};
inline std::uint64_t SteadyMs() {
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
            .count());
}
class Carriers {
public:
    static constexpr std::size_t kNumbers = 32;
    static constexpr std::uint64_t kStaleMs = 250;
    // The calc thread (Director), one frame of player `number`'s real Player: `frame` the director's frame count
    // (Director::Frames); `carrying`: its Lifter holds a donor and its sample is a Lift* `command`; `actor` /
    // `controller`: the real Player and its AS controller; `slot0`: what its slot 0 plays (nothing: not read).
    // Once a frame (review-b212-1): the director calls Next for a slot again after each call in a frame, and a play
    // shows on slot 0 only from the next frame, so a second step in the same frame would count the play just made
    // as a miss (three of them: 'refused' on the first frame of every carry). Later steps of a frame do nothing.
    Rule::Do Frame(std::uint8_t number, std::uint64_t frame, bool carrying, std::uint64_t actor,
                   std::uint64_t controller, const std::optional<std::string>& slot0, std::string_view command,
                   std::uint64_t now_ms) {
        if (number >= kNumbers) return Rule::Do::nothing;
        std::lock_guard lock(mutex_);
        Entry& e = e_[number];
        if (e.stepped && e.frame == frame) return Rule::Do::nothing;
        e.stepped = true;
        e.frame = frame;
        const Rule::Do d = e.rule.Frame(carrying && controller != 0, actor, false, slot0, command);
        const std::uint64_t held = e.rule.Held();
        if (held == 0) e.skipped = 0;
        e.controller.store(held != 0 ? controller : 0, std::memory_order_release);
        e.actor.store(held, std::memory_order_release);
        e.until_ms.store(held != 0 ? now_ms + kStaleMs : 0, std::memory_order_release);
        std::uint32_t mask = any_.load(std::memory_order_relaxed);
        mask = held != 0 ? (mask | (1u << number)) : (mask & ~(1u << number));
        any_.store(mask, std::memory_order_release);
        return d;
    }
    // Whether player `number`'s entry already stepped in director frame `frame` (the director's cheap path).
    bool SteppedIn(std::uint8_t number, std::uint64_t frame) {
        if (number >= kNumbers) return true;
        std::lock_guard lock(mutex_);
        return e_[number].stepped && e_[number].frame == frame;
    }
    // Whether player `number`'s entry holds now (the director's cheap path: nothing to read when false).
    bool Held(std::uint8_t number) const {
        return number < kNumbers && (any_.load(std::memory_order_acquire) & (1u << number)) != 0;
    }
    // Game threads: the game's play of `command` on `slot` of `actor` (by request) or `controller` (slot play):
    // skipped when a fresh entry holds it and `command` is not its pose. Lock-free while no carrier is held.
    bool SkipPlay(std::uint64_t actor, std::int32_t slot, std::string_view command, std::uint64_t now_ms) {
        return Skip(&Entry::actor, actor, slot, command, now_ms);
    }
    bool SkipSlotPlay(std::uint64_t controller, std::int32_t slot, std::string_view command, std::uint64_t now_ms) {
        return Skip(&Entry::controller, controller, slot, command, now_ms);
    }
    bool Any() const { return any_.load(std::memory_order_acquire) != 0; }
    // carry-fable-5 (WalkLayer): the upper slot of player `number`'s held real Player whose own plays are skipped too
    // (every command but kWalkCommand), -1 none. Only while its entry holds (Skip checks the entry first).
    void SetUpper(std::uint8_t number, std::int32_t slot) {
        if (number < kNumbers) e_[number].upper.store(slot, std::memory_order_release);
    }
    std::uint64_t Skipped(std::uint8_t number) {
        if (number >= kNumbers) return 0;
        std::lock_guard lock(mutex_);
        return e_[number].skipped;
    }

private:
    struct Entry {
        std::atomic<std::uint64_t> actor{0};
        std::atomic<std::uint64_t> controller{0};
        std::atomic<std::uint64_t> until_ms{0};
        std::atomic<std::int32_t> upper{-1};  // carry-fable-5: SetUpper
        Rule rule;
        std::uint64_t skipped = 0;
        std::uint64_t frame = 0;  // the director frame of its last step
        bool stepped = false;     // ... set once it stepped
    };
    bool Skip(std::atomic<std::uint64_t> Entry::*key, std::uint64_t value, std::int32_t slot, std::string_view command,
              std::uint64_t now_ms) {
        std::uint32_t mask = any_.load(std::memory_order_acquire);
        if (mask == 0 || value == 0 || slot < 0) return false;
        for (std::size_t n = 0; n < kNumbers && mask != 0; ++n, mask >>= 1) {
            if ((mask & 1u) == 0 || (e_[n].*key).load(std::memory_order_acquire) != value) continue;
            if (now_ms >= e_[n].until_ms.load(std::memory_order_acquire)) return false;  // stale: not ours any more
            if (slot != 0) {  // carry-fable-5: its upper slot keeps kWalkCommand; every other slot is its own
                const std::int32_t up = e_[n].upper.load(std::memory_order_acquire);
                if (up <= 0 || slot < up || slot >= up + kUpperSlots || command == kWalkCommand) return false;
                std::lock_guard lock(mutex_);
                ++e_[n].skipped;
                return true;
            }
            std::lock_guard lock(mutex_);
            if (!e_[n].rule.Skips(slot, command)) return false;
            ++e_[n].skipped;
            return true;
        }
        return false;
    }
    std::mutex mutex_;
    std::array<Entry, kNumbers> e_{};
    std::atomic<std::uint32_t> any_{0};
};

// (inline, no log: the director's test build links coop_puppet.cpp without this file's .cpp)
inline Carriers& TheCarriers() {
    static Carriers carriers;
    return carriers;
}

}  // namespace CoopCarriedPose
