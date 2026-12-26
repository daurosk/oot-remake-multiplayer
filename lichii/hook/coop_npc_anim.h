// SPDX-License-Identifier: GPL-3.0-or-later
//
// Townspeople that walk and run on every player's screen (docs/objects.md,
// "Walking townspeople"). No emulator or game types here: the frame
// arithmetic and the Mover's book of aliases, unit tested in
// tests/lichii/npc_anim_test.cpp.
//
// What was wrong (kak-gate run, 2026-11-12, B's log): a copy's own AI asks
// for its own animation every game frame, the Mover put the owner's back
// every game frame (over 100 plays in 5 s for one copy), and started it at
// "the owner's frame" read from AS slot +0xe8, which is not the playing
// frame (the game's own getter 0x37b5e70 reads +0x10c). So a copy slid along
// the owner's path frozen in one pose.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace CoopNpcAnim {

// The playing frame of an AS slot (f32): what 0x37b5e70 (controller, slot)
// returns and the game compares with the frame count for "has it ended".
inline constexpr std::uint64_t kSlotPlayFrame = 0x10c;

// Frames a copy may be off before its frame is set.
inline constexpr float kFrameSlack = 3.0f;

// A drop of the owner's frame by more than this within one animation is the
// loop starting again (or the animation played again).
inline constexpr float kLoopDrop = 2.0f;

// The owner's animation speed in frames per game frame, measured between
// its last two samples of the same animation: a walk whose speed the game
// scales, or an animation standing on its last frame, is forecast as it
// really runs. `nominal` (the slot's rate) when the samples do not tell: too
// close, too far apart, or the frame went back (the loop began again).
float SeenRate(float before_frame, std::uint64_t before_us, float last_frame,
               std::uint64_t last_us, float nominal);

// The loop of the animation an owner plays, learned from its samples.
class Loop {
public:
    void See(std::string_view name, float frame);
    // Frames in one loop; 0 while no loop was seen end.
    float Length() const { return length_; }

private:
    std::string name_;
    float last_ = 0.0f;
    float top_ = 0.0f;
    float length_ = 0.0f;
};

// design-boss-copy-smooth-0151 S1: the owner side's play count of one AS slot, sent with its samples (component 41).
// It moves when the slot plays: another name, or the same name again (its playing frame, the timer since its play,
// fell back by more than kLoopDrop). A copy plays when (name, count) moves, never on a frame drift alone.
class PlayCount {
public:
    std::uint8_t See(std::string_view name, float frame);
    std::uint8_t Count() const { return count_; }

private:
    std::string name_;
    float last_ = 0.0f;
    std::uint8_t count_ = 0;
};

// `frame` inside a loop of `length` frames (unchanged when length is 0).
float Wrapped(float frame, float length);

// How many frames `now` is from `want`, the short way round the loop.
float FrameGap(float now, float want, float length);

// Row 413 (owner rc9: "moving NPCs can still get stuck in a frozen frame while moving and jitter like crazy").
// +0x10c is the slot's timer since its animation was played, not a place in the animation: the game never wraps
// it for a looping walk or run (rc9 game-out-A: 'copied from P1 ... plays 'Walk' frame 1247.3', 'plays 'Run' at
// frame 2221.5'), and the frame set (0x37b5d70) seeks the slot's animation player and never writes it
// (epona-npc-proof-b). So with no loop learned (Loop: the timer never dropped) a copy was set to the owner's
// timer, past its animation's end: one frozen pose while it slid along, set again each second (the pose jumping)
// until 'its frame sets do not take' (45 copies in rc9 game-out-A, 'Walk' 667.7 and 789.1 frames off). Only the
// cucco escaped: its owner changes animation every few steps, so its timer stays small.
// A copy's frame is put only where it is a place in the animation: inside a loop learned from the samples, or
// near the animation's start (at most kStartWindow frames in: a one-shot such as 'Lifted' starts with its
// owner's, row 386). Past that with no loop known, the copy runs its own playback from where it began.
inline constexpr float kStartWindow = 20.0f;
std::optional<float> FrameToSet(float frame, float loop);

// How far a copy whose slot timer reads `now` is from `want` (FrameToSet's), the short way round the loop. Its own
// timer is unbounded too: taken inside the loop first.
float CopyGap(float now, float want, float loop);

// The Mover's book for the copies that play the owner's animation while
// their slot names the one their own AI asked for. The game's play request
// skips a name the slot already shows, so the AI's request of every frame
// does nothing and the owner's animation plays on.
class Aliases {
public:
    struct Entry {
        std::string played;        // the owner's animation, playing
        std::uint64_t name_at = 0; // what the slot's name pointer is set to
        std::string name;          // the AI's own name, as the slot shows it
    };

    // Whether the copy plays `wanted`: its slot names it, or names the alias
    // written over our play of it. Anything else (the AI changed its mind,
    // the owner plays another one) is to be played again.
    bool Shows(std::uint64_t actor, std::string_view wanted, std::uint64_t slot_name_at,
               std::string_view slot_name);

    // Our play of `wanted` was made and the slot's name set back to the AI's.
    void Played(std::uint64_t actor, std::string_view wanted, std::uint64_t alias_at,
                std::string_view alias);

    // The copy is ours now, or gone: its entry, taken out (to tell the slot
    // the truth again, so its AI plays its own animation).
    std::optional<Entry> Drop(std::uint64_t actor);

    // The copies no longer among `wished` (the owner fell silent, the actor
    // left): their entries, taken out.
    std::vector<std::pair<std::uint64_t, Entry>> DropAllBut(
        const std::unordered_set<std::uint64_t>& wished);

    // The copy's entry, if its slot names the AI's animation over ours.
    const Entry* Find(std::uint64_t actor) const {
        const auto it = entries_.find(actor);
        return it == entries_.end() ? nullptr : &it->second;
    }

    std::size_t Size() const { return entries_.size(); }

private:
    std::unordered_map<std::uint64_t, Entry> entries_;
};

// jitter-b (0.11 playtest: townspeople "extremely jittery and choppy"). A copy's frame was set
// each time a new owner sample found it more than kFrameSlack off: about 13 sets a second
// ("67 frames set" in 5 s, walk 20261114-094808), and for a walking child the copy stayed
// ~383 frames off the whole time, so the sets never took and only made its pose jump. Now:
// a set at most once in kResyncMs per copy, and after kMaxMisses sets that left it about as
// far off as before, none for that animation: the game's own playback runs it.
inline constexpr std::uint64_t kResyncMs = 1000;
inline constexpr int kMaxMisses = 2;

class Resync {
public:
    enum class Verdict {
        in_step,   // within kFrameSlack: nothing to do
        set,       // set its frame now
        wait,      // off, but set less than kResyncMs ago
        give_up,   // this check gave up on it (log once)
        given_up,  // its sets did not take: left to its own playback
    };
    // Copy `key` plays `name` and is `gap` frames off its owner (FrameGap; infinity when its
    // frame cannot be read), at game frame time `now_ms`.
    // `slack`: how far off it may be.
    Verdict Check(std::uint64_t key, std::string_view name, float gap, std::uint64_t now_ms,
                  float slack = kFrameSlack);

    // design-boss-copies-0152 P3: a frame set seeks the slot's animation and leaves its timer (+0x10c) as it was, so
    // read from the timer alone a set that took looked refused: set again, then given up, and a loop stayed out of
    // step ('Rolling_Loop' "39.0 frames off"). What a set (or the set after a play) moved the animation by is kept
    // per slot until its next play; the copy's place in its animation is its timer plus that.
    // Where slot `key`, playing `name` with its timer at `timer`, is in its animation. A timer that fell back is
    // another play (what was kept is gone); one found at the set frame was written by the set after all (0 kept).
    float Place(std::uint64_t key, std::string_view name, float timer, std::uint64_t now_ms, float run);
    // Check said `set`: the slot, its timer at `timer`, is put at `frame` (`run`: frames a game frame).
    void NoteSet(std::uint64_t key, float frame, float timer, std::uint64_t now_ms, float run);
    // We play `name` on the slot from its start and then set it at `frame` (0: not set). Starts afresh.
    void Played(std::uint64_t key, std::string_view name, float frame, std::uint64_t now_ms, float run);
    // Only these copies are kept (the rest left or are ours).
    void Keep(const std::unordered_set<std::uint64_t>& keys);
    std::size_t Size() const { return entries_.size(); }

private:
    struct Entry {
        std::string name;
        std::uint64_t set_ms = 0;  // the last set; 0 none
        float gap_at_set = 0.0f;
        int misses = 0;
        bool given_up = false;
        float bias = 0.0f;         // P3: its animation's frame less its timer
        float last_timer = 0.0f;
        bool set_unread = false;   // no timer read since the last set: whether the set wrote it is not known yet
        float set_frame = 0.0f;
        float set_timer = 0.0f;
        std::uint64_t set_at = 0;
        float set_run = 1.0f;
    };
    std::unordered_map<std::uint64_t, Entry> entries_;
};

} // namespace CoopNpcAnim
