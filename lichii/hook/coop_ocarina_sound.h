// SPDX-License-Identifier: GPL-3.0-or-later
//
// The other players hear a player's Ocarina (issue 152 part 2, docs/puppet.md
// "Ocarina"). The sending side is here: while our own Link plays the Ocarina
// (its AS command DemoOcarina), the note our game itself starts (its emit of
// Ocarina_<note>, caught in the emit wrap) is sent as OCARINA_NOTE, and note 0
// once that sound left the game's Ocarina user. The other games play the
// note's SLink asset Ocarina_<note> on their Ocarina user (coop_puppet_sound.h).
//
// design-ocarina-songs-heard phase 2: listen, do not guess. Until then the
// note came from the pad button (NoteOf), which was wrong under the game's own
// OcarinaKeyAssign option; no pad bit is read for notes any more.
// Phase 4: the pitch bend and vibrato of a held note go as OCARINA_BEND (BendSender below).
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

namespace coop::host {
class GameMemory;
class Session;
}
namespace Core {
class System;
}

namespace CoopOcarinaSound {

// The game's own note table (OcarinaMgr + 0x40, set up in its constructor at
// main + 0xe7c570), in that order; OCARINA_NOTE's note is the index plus one.
inline constexpr std::size_t kNoteCount = 19;
const char* NoteName(std::uint8_t note);  // 1..19: "D" for Ocarina_D; else ""
// Our own pad's buttons this frame (Hookshot: HosCoopApi::pad_buttons; the emulator: Player1/Handheld's
// GetNpadButtons().raw; 0 when none is read). The same bits as CoopEnemyFormsGame::pad (ZL bit 8).
// Not read for the notes (phase 2); kept for Navi's Z-target (coop_fairy.cpp reads ZL through it).
std::uint64_t OwnPadButtons(Core::System& system);
std::string AssetName(std::uint8_t note); // "Ocarina_D"; "" for no note

// Whether our Link's AS command (PLAYER_SAMPLE's animation) is the Ocarina
// being played: DemoOcarina, not the song-learnt pose DemoOcarinaMelodyGet.
bool Playing(std::string_view command);

// --- design-ocarina-songs-heard phase 1: listen, do not guess --------------------------------------------------
// While our Link is in an Ocarina session, every emit the game makes is looked at in the emit wrap
// (CoopLinkSound::OnEmit -> Caught): a name on the Ocarina list whose asset cell is the game's own (not in a puppet
// block: CoopPuppetSound::InBlock) goes out as OCARINA_SOUND by its fixed id; when it leaves the user's running
// list (Watch, the walk) a stop goes; when the session closes a stop all. Notes (ids 1 to 19): NoteSender below
// (phase 2).

// The Ocarina list (kOcarinaSounds), ids fixed forever: 1 to 19 the notes (= OCARINA_NOTE's), 32 to 43 the twelve
// song playbacks (Ocarina_<Song>, the SLink Ocarina user's assets), 48 on kept for the jingle (its emit name is
// not known yet: the owner's phase-1 "ocarina heard" lines name it).
// Never on it: System_Ocarina_* (the player's own score window), ExampleMelody_* (the song book's example),
// Piccolo_* (the scarecrow), Ocarina_Finger_* (no sound asset).
inline constexpr std::uint8_t kSongFirst = 32;
inline constexpr std::size_t kSongCount = 12;
std::uint8_t SoundId(std::string_view name);  // 0: not on the list
// Issue 621: whether `name` is one of the twelve songs' playbacks our game started: Ocarina_<Song> or
// Melody_<Song> (a played song's close-up, as the game named it in the kit's run of 2026-12-23 and in
// the PR 632 game test).
// Only for CoopEventOwner::SongPlayed; what is sent to the others stays SoundId's list.
bool SongPlayback(std::string_view name);
std::string SoundName(std::uint8_t id);       // "" for no listed id
inline bool IsNote(std::uint8_t id) { return id >= 1 && id <= kNoteCount; }

// The session: open while our command plays the Ocarina (Playing: DemoOcarina but not the song-learnt MelodyGet,
// or a command starting "Ocarina"), and for kTailMs after; closed at once by a scene change, a form, down, or
// co-op idle (`blocked`).
inline constexpr std::uint64_t kTailMs = 12000;
bool OpensSession(std::string_view command);
class SessionRule {
public:
    struct Step {
        bool open = false;
        bool closed_now = false;  // was open until this frame: send a stop all
    };
    Step Update(const std::optional<std::string>& command, const std::string& scene, bool blocked,
                std::uint64_t now_ms);
    bool open() const { return open_; }

private:
    bool open_ = false;
    std::uint64_t last_ms_ = 0;  // when a command last opened it
    std::string scene_;
};

// The sent long sounds and their ends. A start is matched to its entry in the user's running list (the event
// address, not the name: the Ocarina user is game-wide and also plays the others' replays): the first entry of
// that name new since the last read; none new after kBindMs, any unbound one of that name; none at all: ended.
inline constexpr std::uint64_t kRepeatMs = 300;        // the same id again this soon: not sent
inline constexpr std::uint32_t kStartsPerSecond = 8;
inline constexpr std::uint64_t kBindMs = 1000;
inline constexpr std::uint64_t kTrackLongestMs = 30000;  // a tracked sound is ended after this, whatever the list says
inline constexpr std::size_t kTrackedMax = 8;
using Events = std::vector<std::pair<std::uint64_t, std::string>>;  // (event address, asset name)
class SongTracker {
public:
    // A listed long sound (id >= kSongFirst) caught on `user`. True: send its start.
    bool Catch(std::uint8_t id, std::uint64_t user, std::uint64_t now_ms);
    // `user`'s running list read now: the ids that ended (send a stop each).
    std::vector<std::uint8_t> Watch(std::uint64_t user, const Events& events, std::uint64_t now_ms);
    std::vector<std::uint64_t> Users() const;  // the users with tracked sounds
    bool empty() const { return tracked_.empty(); }
    void Clear();

private:
    struct Tracked {
        std::uint8_t id = 0;
        std::uint64_t user = 0;
        std::uint64_t caught_ms = 0;
        std::uint64_t event = 0;  // its list entry, 0 not bound yet
    };
    std::vector<Tracked> tracked_;
    std::map<std::uint64_t, std::set<std::uint64_t>> known_;  // per user, the entries of the last read
    std::deque<std::uint64_t> starts_;                        // when starts were sent (the last second)
    std::map<std::uint8_t, std::uint64_t> last_;              // per id, the last catch
};

// design-ocarina-songs-heard phase 2: the notes. A caught Ocarina_<note> (id 1 to 19) whose cell is our game's own,
// while our command plays the Ocarina (Playing), is sent as OCARINA_NOTE with that id: the newest wins (the watcher's
// game stops the one sounding). Its end is read from the user's running list like a song's (the first entry of that
// name new since the last read is ours): gone, or never seen in kNoteBindMs, sends note 0; so do playing stopping and
// the session closing. No pad bit is read: right under any OcarinaKeyAssign layout.
inline constexpr std::uint64_t kNoteBindMs = 1000;
class NoteSender {
public:
    // A note emit caught on `user`. True: a note to send now (sounding()).
    bool Catch(std::uint8_t note, std::uint64_t user, bool playing, std::uint64_t now_ms);
    // `user`'s running list read now. True: the sounding note ended: send 0.
    bool Watch(std::uint64_t user, const Events& events, std::uint64_t now_ms);
    // Playing stopped or the session closed. True: a note was sounding: send 0.
    bool Stop();
    std::uint8_t sounding() const { return sounding_; }
    // The last end was a note never seen in the list (its sound may have been cut short for the others).
    bool unseen() const { return unseen_; }
    void Clear();

private:
    std::uint8_t sounding_ = 0;  // the note last sent; 0 none
    std::uint64_t user_ = 0;
    std::uint64_t caught_ms_ = 0;
    std::uint64_t event_ = 0;    // its list entry, 0 not bound yet
    bool unseen_ = false;
    std::map<std::uint64_t, std::set<std::uint64_t>> known_;  // per user, the entries of the last read
};


// --- design-ocarina-songs-heard phase 4: bends and vibrato --------------------------------------------------------
// The game (reports/read-ocarina-bend-p4.md, static read): game::OcarinaSound's update (main+0x68a3b0) calls
// SetPitch(handle, ratio) (main+0x2931e90) every frame on its note's handle, with
// ratio = 2^(bend / 6) * 2^(depth * sin(phase) / 96), phase += dt * 39.27 rad/s (6.25 Hz), no vibrato when depth <= 0;
// bend = (u8 OcarinaMgr+0x238 - 128) / 128, depth = (u8 +0x239 - 128) / 128 (128 = rest; the manager writes both
// from the stick). Replayed notes (states 5, 6, 8, 12 or the flag byte +0x288) are forced to rest.
// The OcarinaMgr is found as that update finds it: [[[[main + kMgrRootGot]] + 0x1f0] + 0x58] + 0x100 (a pointer
// array, its s32 count at +0x50 above index 32), and its vtable checked (the update's type cast, the vtable's slot 0
// main+0x3299390, gives the object back unchanged when the type is the manager's).
// We send only what our own game holds: OCARINA_BEND (coop::protocol::OcarinaBend), only while one of our notes
// sounds (NoteSender::sounding), only on change, at most kBendsPerSecond; rest (0/0) when the note ends. Nothing is
// read outside a note (Solo and co-op idle read nothing).
namespace bend {
inline constexpr std::uint64_t kMgrRootGot = 0x4c7e178;  // GOT: the address of the root's pointer
inline constexpr std::uint64_t kRootParts = 0x1f0;
inline constexpr std::uint64_t kPartsCount = 0x50;       // s32
inline constexpr std::uint64_t kPartsData = 0x58;        // -> pointer array
inline constexpr std::uint64_t kMgrSlot = 0x100;         // index 32
inline constexpr std::int32_t kPartsMin = 0x21;          // the update's own check (count >= 33)
inline constexpr std::uint64_t kMgrVtable = 0x4ba1978;   // stored by the constructor main+0xe7c570
inline constexpr std::uint64_t kMgrState = 0x230;        // u32
inline constexpr std::uint64_t kMgrBend = 0x238;         // u8 bend, then u8 depth at +0x239
inline constexpr std::uint64_t kMgrReplay = 0x288;       // u8, bit 0: a replayed note (no bend)
inline constexpr std::uint32_t kReplayStates = 0x1160;   // states 5, 6, 8, 12 (the update's mask)
inline constexpr std::uint8_t kRestByte = 0x80;
inline constexpr float kVibratoRadPerSecond = 39.27f;    // 12.5 pi (main 0x3e40360)
inline constexpr std::uint64_t kSetPitch = 0x2931e90;    // (handle*, s0 ratio)
}  // namespace bend
struct Bend {
    std::int8_t pitch = 0;     // byte 0x238 - 128
    std::uint8_t vibrato = 0;  // max(0, byte 0x239 - 128)
    bool rest() const { return pitch == 0 && vibrato == 0; }
    bool operator==(const Bend&) const = default;
};
// The two manager bytes as the game uses them: rest while a replayed note plays.
Bend BendOf(std::uint8_t bend_byte, std::uint8_t depth_byte, std::uint32_t state, std::uint8_t replay);
// The ratio the game gives SetPitch for this bend at vibrato phase `phase` (radians).
float BendRatio(const Bend& b, float phase);
// The vibrato phase `dt_s` seconds on, wrapped into [0, 2 pi).
float VibratoStep(float phase, float dt_s);
// Our game's bend now (nullopt: no manager found, or unreadable).
std::optional<Bend> ReadBend(coop::host::GameMemory& memory);
inline constexpr std::uint32_t kBendsPerSecond = 15;
inline constexpr std::uint64_t kBendEveryMs = (1000 + kBendsPerSecond - 1) / kBendsPerSecond;  // 67
class BendSender {
public:
    // A frame. `sounding`: one of our notes sounds; `now`: our bend (nullopt: unread, taken as rest). A bend to send.
    std::optional<Bend> Frame(bool sounding, const std::optional<Bend>& now, std::uint64_t now_ms);
    // An OCARINA_NOTE went: the others start that note at rest.
    void NoteSent() { sent_ = Bend{}; }
    void Clear() { *this = BendSender{}; }

private:
    Bend sent_{};              // what the others hold now
    std::uint64_t sent_ms_ = 0;  // when the last bend went (0: none yet)
};

// The module's one sender (thread-safe: the emit wrap on game threads, the walk, the frame).
inline constexpr std::size_t kHeardLinesMax = 40;  // "ocarina heard" lines per session
bool SessionOpen();  // one atomic read: OnEmit's first check
// The emit wrap: an emit while the session is open. `replay`: its asset cell is inside a puppet block.
void Caught(const std::string& name, std::uint64_t user, bool replay, std::uint64_t now_ms);
// The user our own game's Ocarina_* emits went to (0: none seen): the receiver's "one user" line.
std::uint64_t OwnOcarinaUser();
// The walk: the users to read, then each one's list.
std::vector<std::uint64_t> WatchedUsers();
void Watch(std::uint64_t user, const Events& events, std::uint64_t now_ms);
struct Send {
    std::uint8_t id = 0;
    std::uint8_t what = 0;  // coop::protocol::ocarina_sound
};
struct FrameOut {
    std::vector<Send> sends;
    std::vector<std::uint8_t> notes;  // OCARINA_NOTE to send, in order (0: the note ended)
    std::vector<Bend> bends;          // OCARINA_BEND to send after them (phase 4)
    std::vector<std::string> lines;
};
// The frame: the session updated from our command; what to send and log now.
// `read_bend`: our game's bend, asked only while one of our notes sounds (none: no bend sent).
FrameOut Step(const std::optional<std::string>& command, const std::string& scene, bool blocked,
              std::uint64_t now_ms, const std::function<std::optional<Bend>()>& read_bend = {});
void ResetSender();  // tests

// The emulator side (present thread): our Link's command steps the session;
// sends what Step gives (songs and notes). `command`: our own reading's
// animation, nullopt if none. Logs each note sent (one line, "coop: ocarina
// note ... sent"). Reads no pad.
// `scene`: ours ("" not known); `blocked`: our Link is in a form or down (the songs' session closes).
// `memory`: our game's (phase 4: the note's bend is read from it while our note sounds); null: no bend sent.
void Frame(Core::System& system, const std::optional<std::string>& command,
           coop::host::Session* session, const std::string& scene = {}, bool blocked = false,
           coop::host::GameMemory* memory = nullptr);

} // namespace CoopOcarinaSound
