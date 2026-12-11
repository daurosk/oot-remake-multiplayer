// SPDX-License-Identifier: GPL-3.0-or-later
//
// Sounds on a puppet (issues 152 and 131, docs/puppet.md "Sound" and
// "Ocarina"). No emulator code here: the puppet director (coop_puppet.h)
// asks this for its calls and passes the results back.
//
// How the game plays a named sound on an actor, read from the AI node
// OneShotXLinkSearchAndEmit (run main + 0x295b740) and xlink2's own code:
// - The actor's XLink component is [[actor + 0x270] + 0x68]. It holds two
//   xlink2 user instances: +0x70 the effects (ELink) user, +0x78 the sound
//   (SLink) user. Each user's u32 at +0x18 has bit 0x1000 set for ELink and
//   clear for SLink (0x37416c0 and 0x4409e0 pick the system by it).
// - A user's resource is [user + 0x58]: +0x10 the user's name (char*, the
//   ActorInfo SLinkUserName, "Player_Child"), +0x18 its asset accessor.
// - 0x43db00(accessor, &asset, name) finds the named asset (8 bytes out) and
//   returns true; 0x440630(user, &asset, &handle, 0) plays it and fills the
//   8-byte handle (u8 0xff, u16 0xffff at +2 before: the node's own init).
//   This is xlink2's searchAndEmit, the same code for both systems.
// - 0x7cc120(&handle) stops what a handle plays (a stale handle is checked
//   and left alone): the fade path of OneShotXLinkFade.
// - What a user plays now: a list at user + 0x28 (head), first link at
//   +0x30, the event at link - s32 [user + 0x3c], its asset's name at
//   [[event + 0x30]], the next link at [link + 8] (0x37416c0's walk).
#pragma once

#include <cstdint>
#include <cstdio>
#include <array>
#include <deque>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace CoopPuppet {
class Guest;
struct Call;
}

namespace CoopPuppetSound {

namespace addr {
inline constexpr std::uint64_t kActorParts = 0x270;
inline constexpr std::uint64_t kPartsXLink = 0x68;
inline constexpr std::uint64_t kXLinkEffectUser = 0x70;
inline constexpr std::uint64_t kXLinkSoundUser = 0x78;
inline constexpr std::uint64_t kUserFlags = 0x18;
inline constexpr std::uint32_t kUserFlagEffect = 0x1000;
inline constexpr std::uint64_t kUserResource = 0x58;
inline constexpr std::uint64_t kResourceName = 0x10;
inline constexpr std::uint64_t kResourceAccessor = 0x18;
inline constexpr std::uint64_t kUserEvents = 0x28;       // list head
inline constexpr std::uint64_t kUserFirstLink = 0x30;
inline constexpr std::uint64_t kUserLinkOffset = 0x3c;   // s32
inline constexpr std::uint64_t kLinkNext = 0x08;
inline constexpr std::uint64_t kEventAsset = 0x30;       // -> {char* name, ...}
inline constexpr std::uint64_t kSearchAsset = 0x43db00;  // (accessor, &asset, name) -> bool
inline constexpr std::uint64_t kEmit = 0x440630;         // (user, &asset, &handle, 0)
inline constexpr std::uint64_t kKill = 0x7cc120;         // (&handle)
inline constexpr std::uint64_t kSoundRootGot = 0x4c7e678;
inline constexpr std::uint64_t kOcarinaModuleVtableGot = 0x4c8bfd0;  // + 0x10 = vtable
inline constexpr std::uint64_t kModuleUser = 0x40;  // 0xd1f360 stores the made user here
inline constexpr std::uint64_t kUserModuleBack = 0x138;  // ... and module + 0x38 here
// The object at module + kModuleUser is the Ocarina.bars bank's handle; the SLink user the
// game emits its own notes on is at its +0x8 (runs 2026-11-14: A's sound probe saw
// 'Ocarina_D' ... emitted on user 0x108a99f6a8, B's module line showed that word at +0x8).
inline constexpr std::uint64_t kModuleUserInner = 0x8;
inline constexpr std::uint64_t kRootSLinkSystem = 0x18;
}  // namespace addr

// Room in the puppet's block (CoopPuppet::block, after the gear pointers).
namespace block {
inline constexpr std::uint64_t kHandle = 0x6b0;  // 8 bytes
inline constexpr std::uint64_t kAsset = 0x6b8;   // 8 bytes
inline constexpr std::uint64_t kText = 0x6c0;    // the asset name
inline constexpr std::uint64_t kTextCapacity = 0x38;  // to 0x6f8 (then coop_link_sound.h's handle)

// design-ocarina-songs-heard phase 1: the long Ocarina sounds (a song played back, later the jingle) get their own
// cells after CoopPuppet::block's old end (0xb88): kLongVoices handles, one asset and one text cell. The long-voice
// player makes one search+emit at a time per puppet, so one asset+text pair serves its voices. Not the notes'
// shared 0x6b8/0x6c0 (a playback sounds beside a note).
inline constexpr std::uint64_t kLongHandle = 0xb88;   // kLongVoices handles of 8 bytes
inline constexpr std::size_t kLongVoices = 3;
inline constexpr std::uint64_t kLongAsset = 0xba0;    // 8 bytes
inline constexpr std::uint64_t kLongText = 0xba8;     // the asset name
inline constexpr std::uint64_t kLongTextCapacity = 0x38;
inline constexpr std::uint64_t kLongEnd = 0xbe0;      // = CoopPuppet::block::kSize
static_assert(kLongHandle + 8 * kLongVoices == kLongAsset && kLongAsset + 8 == kLongText &&
              kLongText + kLongTextCapacity == kLongEnd);
}  // namespace block

// The puppets' blocks (design-ocarina-songs-heard 3): an emit whose asset cell lies inside one is a replay of
// ours (another player's note or song started by this module), never one of our own game's, so it is never sent.
// kBlocksMax bases, 0 = free; set on the calc thread, read by the emit wrap on any game thread (atomics, no lock).
// A block is never freed today (CoopPuppet's slots only grow), so RemoveBlock has no caller yet.
inline constexpr std::size_t kBlocksMax = 8;
// Lists `base` (already listed: true). False: all kBlocksMax in use, not listed.
bool AddBlock(std::uint64_t base);
void RemoveBlock(std::uint64_t base);
// Whether `cell` is inside a listed block: base <= cell < base + CoopPuppet::block::kSize.
bool InBlock(std::uint64_t cell);
void ClearBlocks();  // tests

// A user's running sounds (its +0x28 list): each event's address and its asset's name, at most kMaxEvents.
std::vector<std::pair<std::uint64_t, std::string>> Events(CoopPuppet::Guest& guest, std::uint64_t user);

struct State;
// design-ocarina-songs-heard phase 1, the receiver: OCARINA_SOUND for one player, played on the game's own
// "Ocarina" user (the one the notes use) on up to block::kLongVoices voices.
inline constexpr std::uint64_t kLongLongestMs = 20000;  // a start whose stop never came is stopped after this
inline constexpr float kLongKillDistance = 40.0f;       // a sounding voice is stopped past this (heard to 30)
inline constexpr std::size_t kLongQueueMax = 8;
struct LongEvent {
    std::uint8_t id = 0;     // CoopOcarinaSound::kOcarinaSounds id; 0 with stop_all
    std::uint8_t what = 0;   // coop::protocol::ocarina_sound::start / stop / stop_all
    std::uint64_t at_ms = 0; // received (steady ms)
};
struct LongState {
    enum class Step : std::uint8_t { none, search, emit, kill };
    struct Voice {
        std::uint8_t id = 0;          // 0: free
        std::uint64_t started_ms = 0;
    };
    std::array<Voice, block::kLongVoices> voices{};
    std::deque<LongEvent> queue;      // received, not yet done (oldest first)
    Step step = Step::none;           // the next call
    Step pending = Step::none;        // the call made, until FinishLong
    std::size_t voice = 0;            // the voice the step is for
    std::uint8_t want = 0;            // the id being started
    std::uint64_t want_ms = 0;
    std::string why;                  // why the voice being killed stops (its log line)
    std::uint64_t user = 0;           // the Ocarina user the search was made on
    bool user_said = false;           // "P<n>'s sounds go to user ..." logged
    bool sounding() const {
        for (const auto& v : voices) if (v.id != 0) return true;
        return false;
    }
};
// A received OCARINA_SOUND (the oldest goes when kLongQueueMax wait).
void PushLong(LongState& state, const LongEvent& event);
// The next call for this player's long sounds, if any. `hear`: a start may begin (the player is shown, within
// kHearDistance); `silence`: sounding voices are stopped (hidden, or past kLongKillDistance) with `silence_why`.
// `notes` gives the Ocarina user (found once, as for the notes); `own_user`: the user our own game's notes went to
// (CoopOcarinaSound::OwnOcarinaUser, 0 not seen), named once in the line on where these sounds go.
std::optional<CoopPuppet::Call> NextLong(LongState& state, State& notes, CoopPuppet::Guest& guest,
                                         std::uint64_t main_base, std::uint64_t actor, std::uint64_t block,
                                         std::uint64_t now_ms, bool hear, bool silence,
                                         const std::string& silence_why, std::uint64_t own_user,
                                         const std::string& who, const std::function<void(const std::string&)>& say);
void FinishLong(LongState& state, std::uint64_t result, std::uint64_t now_ms, const std::string& who,
                const std::function<void(const std::string&)>& say);
// Whether `at` is within `metres` of `from` (unknown `at`: false).
bool Within(const std::optional<std::array<float, 3>>& at, const std::array<float, 3>& from, float metres);

// What the puppet's player asks for: the newest OCARINA_NOTE.
struct Wanted {
    std::uint8_t note = 0;      // 0 let go, 1..19 CoopOcarinaSound's table
    std::uint32_t serial = 0;   // goes up with each received note; 0 none yet
    std::uint64_t at_ms = 0;    // when it was received (steady ms)
    // Phase 4 (OCARINA_BEND): the held note's bend and vibrato. Every OCARINA_NOTE starts at rest (a new Wanted).
    std::int8_t pitch = 0;
    std::uint8_t vibrato = 0;
};

// One puppet's sound state, kept in the director's slot (the calc thread).
struct State {
    enum class Step : std::uint8_t { none, kill, search, emit, pitch };
    std::uint64_t actor = 0;     // the puppet these are for; a new one starts silent
    std::uint32_t serial_done = 0;
    // When the note taken was received: a player who left and came back counts from serial 0 again, so a note
    // with the old serial but a new time is new.
    std::uint64_t at_done = 0;
    std::uint8_t want = 0;       // the note being started
    std::uint8_t sounding = 0;   // emitted; its handle may still play
    Step step = Step::none;      // the next call
    Step pending = Step::none;   // the call made, until Finish
    std::uint64_t user = 0;      // the sound user the note is emitted on
    std::uint64_t logged_user = 0;  // the puppet's own sound user, as last logged
    bool user_said = false;      // its name logged
    bool missing_said = false;   // "no sound user" logged
    // The game's own "Ocarina" SLink user, which holds the Ocarina_<note> assets (the
    // player's user has none of them): found once by walking the user lists from the
    // puppet's user (FindUser); 0 not looked for or not found (then the puppet's user).
    std::uint64_t ocarina_user = 0;
    std::uint64_t ocarina_module = 0;  // the module it came from (OcarinaModuleUser), or 0
    bool ocarina_looked = false;
    std::string module_said;  // the last module line logged (said again only when it changes)
    std::string playing;         // the names last logged (debug)
    std::uint64_t named_user = 0;  // the sound user whose list name was last logged (debug, row 319)
    std::uint64_t playing_ms = 0;
    // Phase 4: the bend on the sounding note's voice (PitchCall).
    float phase = 0.0f;          // the vibrato's, as the game's this+0x80
    std::uint64_t pitch_ms = 0;  // the last SetPitch (one a frame); 0 none on this voice
    bool pitched = false;        // the voice's ratio is not 1 (a rest call is owed)
    std::int8_t last_pitch = 0;  // what the last SetPitch was for (the director's first-heard line)
    std::uint8_t last_vibrato = 0;
    float last_ratio = 1.0f;
};

// design-ocarina-songs-heard phase 4: the game's own SetPitch (main+0x2931e90, CoopOcarinaSound::bend::kSetPitch)
// on the puppet's note voice (block::kHandle), as game::OcarinaSound's update does on its own note every frame:
// ratio CoopOcarinaSound::BendRatio, the vibrato phase stepped by the frame's time. One call a frame while the
// note sounds and is bent or vibrates; one call with ratio 1 when it comes back to rest; none at rest (nearly every
// frame). A stale handle is the game's to refuse (the same check as the kill). Never on the long voices (playback
// is never bent). The call's bend and ratio are kept in last_pitch / last_vibrato / last_ratio.
inline constexpr std::uint64_t kPitchDtMostMs = 100;
inline constexpr std::uint64_t kPitchEveryMs = 8;      // at most one call in this time (a frame is 16 or 33 ms)  // a longer gap steps the vibrato as one frame of 100 ms
std::optional<CoopPuppet::Call> PitchCall(State& state, std::int8_t pitch, std::uint8_t vibrato,
                                          std::uint64_t main_base, std::uint64_t block, std::uint64_t now_ms);

// A note older than this when the puppet can play it is not played (the
// puppet was made later, or loading held it up); a let-go still is.
inline constexpr std::uint64_t kStaleMs = 1500;
// How often the debug log reads what the puppet's sound user plays.
inline constexpr std::uint64_t kPlayingEveryMs = 250;
inline constexpr int kMaxEvents = 16;

using Say = std::function<void(const std::string&)>;

// The next call for this puppet's sound, if any. `who` is "P<n>".
std::optional<CoopPuppet::Call> Next(State& state, const Wanted& wanted, CoopPuppet::Guest& guest,
                                     std::uint64_t main_base, std::uint64_t actor,
                                     std::uint64_t block, std::uint64_t now_ms,
                                     const std::string& who, const Say& say);
// The result (x0) of the call Next gave.
void Finish(State& state, std::uint64_t result, const std::string& who, const Say& say);
// A new actor for the slot (made again or lost): nothing sounds on it.
void Reset(State& state);
// The slot's puppet is made again (row 319 review): the new actor and its sound user may land at the freed old
// addresses, so the next Next resets as for a new actor and LogPlaying names the user again.
void MadeAgain(State& state);

// The sound user of an actor (its SLink user instance), 0 if none.
std::uint64_t SoundUser(CoopPuppet::Guest& guest, std::uint64_t actor);
// Its effect (ELink) user, XLink component +0x70 (row 310; 0: none).
std::uint64_t EffectUser(CoopPuppet::Guest& guest, std::uint64_t actor);
// The name of a user's resource ("Player_Child", "Ocarina"), empty if unreadable.
std::string UserName(CoopPuppet::Guest& guest, std::uint64_t user);
// Another user named `name`, found by walking every circular list that runs through
// `from` (each 8-byte field in its first kUserScan bytes taken as a list link): 0 if none.
// `link` gets the field's offset.
std::uint64_t FindUser(CoopPuppet::Guest& guest, std::uint64_t from, const std::string& name,
                       std::uint64_t* link = nullptr);
inline constexpr std::uint64_t kUserScan = 0x140;
// The game's SLink system, which makes the users (0xd1f360 makes "Ocarina" with its
// vfunc +0x28): [[[main + kSoundRootGot]] + kRootSLinkSystem].
std::uint64_t SLinkSystem(CoopPuppet::Guest& guest, std::uint64_t main_base);
// A user named `name` the system keeps: in a pointer array ({s32 count, s32 capacity,
// T** data}) or a circular list (any link offset below kUserScan) in the system's first
// kSystemScan bytes. `how` says where. 0 if none.
std::uint64_t FindUserInSystem(CoopPuppet::Guest& guest, std::uint64_t system,
                               const std::string& name, std::string* how = nullptr);
// The sound root ([[main + kSoundRootGot]]): its modules are in a pointer array (+0xc0:
// count, +0xc8: data, as 0xd0d214 walks it), and the "Ocarina" module (vtable
// main+0x4bd6df0, made at 0xd1f360) keeps its user at +0x40. A user named `name` held by
// any module of any array in the root's first kSystemScan bytes, in the module's first
// kModuleScan bytes. `how` says where. 0 if none.
std::uint64_t SoundRoot(CoopPuppet::Guest& guest, std::uint64_t main_base);
std::uint64_t FindUserInModules(CoopPuppet::Guest& guest, std::uint64_t root,
                                const std::string& name, std::string* how = nullptr);
inline constexpr std::uint64_t kModuleScan = 0x100;
// The "Ocarina" module itself, by its vtable: [main + addr::kOcarinaModuleVtableGot] + 0x10
// (its constructor 0xf17c30 stores that), held by the root directly or in an array, or one
// object further down (each object's first kRootScan bytes). `how` says where. 0 if none.
std::uint64_t FindOcarinaModule(CoopPuppet::Guest& guest, std::uint64_t main_base,
                                std::uint64_t root, std::string* how = nullptr);
inline constexpr std::uint64_t kRootScan = 0x200;
// The SLink user the game plays its own Ocarina notes on: the module's +0x40 object, or the
// user at its +0x8, whichever is a real user (LooksLikeUser, an accessor) named "Ocarina".
// `field` says which ("+0x40" or "+0x40 -> +0x8"). 0 if neither.
std::uint64_t OcarinaModuleUser(CoopPuppet::Guest& guest, std::uint64_t module,
                                std::string* field = nullptr);
// Whether the cached Ocarina user is still that live user (review-ocarina-notes M1: the bank
// handle and its user can be freed and made again while the puppet keeps its address): still a
// real SLink user named "Ocarina" with an accessor, and when it came from a module, that module
// still has its vtable and still gives this user. Checked before every search and emit.
bool StillOcarinaUser(CoopPuppet::Guest& guest, std::uint64_t main_base, std::uint64_t user,
                      std::uint64_t module);
// One line on a module and the user at its +0x40 (name, accessor, user checks), for the log.
std::string DescribeModule(CoopPuppet::Guest& guest, std::uint64_t module);
// The checks FindUser makes on a candidate (debug: logged for the puppet's own user).
bool LooksLikeUser(CoopPuppet::Guest& guest, std::uint64_t user);
// The game's "Ocarina" user for this puppet's sounds, found once and cached in `state` (checked again with
// StillOcarinaUser each time), with the lines the notes always said. `own`: the puppet's own sound user (the last
// place looked). 0: none (state.ocarina_looked set; looked for again on a later call).
std::uint64_t FindOcarinaUser(State& state, CoopPuppet::Guest& guest, std::uint64_t main_base, std::uint64_t own,
                              const std::string& who, const std::function<void(const std::string&)>& say);
inline constexpr std::uint64_t kSystemScan = 0x400;
inline constexpr int kSystemListSteps = 4096;
inline constexpr int kListSteps = 2048;
inline constexpr const char* kOcarinaUser = "Ocarina";
// The asset names a user plays now (at most kMaxEvents), joined with ", ".
std::string Playing(CoopPuppet::Guest& guest, std::uint64_t user);
// Debug (LICHII_COOP_DEBUG_ANIM): every kPlayingEveryMs, a line when what the
// puppet's sound user plays changed ("P1 sounds: Ocarina_D" / "none"), and one
// when its sound user changed ("P1 sound user 0x... is 'Player_Child'", row 319).
void LogPlaying(State& state, CoopPuppet::Guest& guest, std::uint64_t actor,
                std::uint64_t now_ms, const std::string& who, const Say& say);

// Row 510 F3 (design-fix-510 'DESIGN 2026-12-06'): the tell-apart line for another player's footsteps, without the
// debug switch: once per shown real Player copy (per actor), after it has been in "Move" (walk, run, dash) for
// kStepsAfterMs, what its sound user plays. An empty list while it moves = that copy's steps are silent on this game
// (candidate A: the copy keeps the player's footstep param); a FootStep asset = they sound.
inline constexpr std::uint64_t kStepsAfterMs = 3000;
struct StepsWatch {
    std::uint64_t actor = 0;         // the copy watched (a new copy: watched again)
    std::uint64_t move_since_ms = 0; // 0: not in Move
    bool said = false;
    // A frame of the copy: true the one frame its line is due.
    bool Frame(std::uint64_t copy, bool moving, std::uint64_t now_ms) {
        if (copy != actor) {
            actor = copy;
            move_since_ms = 0;
            said = false;
        }
        if (said || copy == 0) return false;
        if (!moving) {
            move_since_ms = 0;
            return false;
        }
        if (move_since_ms == 0) move_since_ms = now_ms == 0 ? 1 : now_ms;
        if (now_ms >= move_since_ms + kStepsAfterMs) {
            said = true;
            return true;
        }
        return false;
    }
};
// Row 510: `relayed`, the names we started on it from its player's game (Director::HeardCall): a step name in
// `playing` but not in `relayed` is the copy's own.
inline std::string StepsLine(std::uint8_t player, std::uint64_t user, const std::string& user_name,
                             const std::string& playing, const std::string& relayed = {}) {
    char hex[24];
    std::snprintf(hex, sizeof hex, "%#llx", static_cast<unsigned long long>(user));
    return "P" + std::to_string(player) + " native copy steps: user " + hex + " '" + user_name + "' plays '" +
           playing + "'" + (playing.empty() ? " (nothing while it moves: its steps are silent here)" : "") +
           (relayed.empty() ? std::string() : " (started from their game: '" + relayed + "')");
}

} // namespace CoopPuppetSound
