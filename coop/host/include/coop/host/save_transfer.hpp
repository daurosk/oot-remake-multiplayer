#pragma once

// The host's save, sent to the guests (issue 167; docs/flags.md, "The host's
// save file"; docs/protocol.md, "Save transfer").
//
// The game keeps each save slot as files in its save folder
// (nand\user\save\0000000000000000\<user>\<title>\slot_NN\progress.sav and
// caption.sav). The host packs its newest slot, splits it into SAVE_PARTs with
// a CRC-32 of the whole, and a guest puts the parts back together and writes
// the slot into its co-op save folder (<title>-coop beside the game's own,
// lichii/patches/0006-coop-save-folder.patch), never into its own saves.
//
// Plain code: no ENet, no emulator. The hook (lichii/hook/coop_save.cpp) feeds
// it the network's messages and the file times.

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "coop/protocol/messages/session.hpp"
#include "coop/protocol/messages/flags.hpp"

namespace coop::host::save {

// The suffix of the co-op save folder's name: the game's own folder
// "0400486024DEC000" becomes "0400486024DEC000-coop" for a guest.
inline constexpr std::string_view kCoopSuffix = "-coop";

// The files of one save slot that are sent: the progress (flags, items,
// position) and the caption (the load menu's picture and text). option.sav
// and account.sav are the player's own settings and are never sent.
inline constexpr std::string_view kSlotFiles[] = {"progress.sav", "caption.sav"};
bool slot_file(std::string_view name);

struct SaveFile {
  std::string name;  // one of kSlotFiles
  std::vector<std::uint8_t> bytes;
  bool operator==(const SaveFile&) const = default;
};
struct SaveSlot {
  std::vector<SaveFile> files;  // progress.sav first; caption.sav when there is one
  bool operator==(const SaveSlot&) const = default;
};

// The packed form: "OOTSAVE1", u8 file count, then per file u8 name length,
// the name, u32 size (little endian) and the bytes. pack() returns empty for a
// slot that unpack() would refuse.
std::vector<std::uint8_t> pack(const SaveSlot& slot);
// Nothing for anything but a packed slot: wrong magic, a name not in
// kSlotFiles or twice, sizes past the end, bytes after the last file, no
// progress.sav, or more than protocol::kMaxSaveBytes.
std::optional<SaveSlot> unpack(std::span<const std::uint8_t> bytes);
// "The host has no save yet" (a new game, nothing on disk): "OOTSAVE1" and a file count of 0, sent as an ordinary
// transfer (no new message type). unpack() refuses it, so an older guest logs "not a save slot" and waits on.
std::vector<std::uint8_t> pack_no_save();
bool is_no_save(std::span<const std::uint8_t> bytes);

// CRC-32 (the zlib one: polynomial 0xEDB88320, start and end inverted).
std::uint32_t crc32(std::span<const std::uint8_t> bytes);

// The SAVE_PARTs of a packed slot; empty when it is empty or larger than
// protocol::kMaxSaveBytes. player_number stays 0 (self).
std::vector<protocol::SavePart> split(std::span<const std::uint8_t> packed,
                                      std::uint32_t transfer_id, protocol::SaveReason reason,
                                      std::uint8_t to_player);

// A guest puts the parts of one transfer back together. A part of another
// transfer id (a newer save from the host) starts again; a part whose header
// differs from the transfer's first part, or from another player than the
// sender (the host; for an offered save the guest who has it, OfferBook), is
// refused. Parts may come twice or out of order.
class Assembler {
 public:
  enum class Result {
    partial,   // kept; more to come
    complete,  // take() has the packed slot, its CRC checked
    refused,   // not from the sender, or a header that does not match
    bad_crc,   // every part in, but the CRC differs: the transfer is dropped
  };
  Result add(const protocol::SavePart& part, std::uint8_t sender);
  // The packed slot after `complete`, once.
  std::vector<std::uint8_t> take();
  protocol::SaveReason reason() const { return reason_; }
  std::uint32_t transfer_id() const { return id_; }
  // Parts in of the current transfer, and how many it has.
  std::size_t received() const { return have_count_; }
  std::size_t count() const { return have_.size(); }

 private:
  bool started_ = false;
  std::uint32_t id_ = 0;
  std::uint8_t from_ = 0;
  protocol::SaveReason reason_ = protocol::SaveReason::join;
  std::uint32_t total_ = 0;
  std::uint32_t crc_ = 0;
  std::vector<std::uint8_t> bytes_;
  std::vector<bool> have_;
  std::size_t have_count_ = 0;
  std::vector<std::uint8_t> done_;
};

// At most this many parts wait in the host's outbox (four whole slots); a send
// that would go past it is dropped (the hook logs it).
inline constexpr std::size_t kMaxOutboxParts = 4 * protocol::kMaxSaveParts;
// The whole outbox is at most four saves of protocol::kMaxSaveBytes: coop/net/enet_waiting.hpp kSlowPeerBytes (where
// unreliable messages, the puppets, stop being queued to a slow link) is set above that (row 260). More here: raise it.
static_assert(kMaxOutboxParts * protocol::kMaxSavePart <= 4 * std::size_t{protocol::kMaxSaveBytes},
              "the save outbox grew: raise coop::net::kSlowPeerBytes with it");

// What the host sends, and when (on the network thread under the hook's lock).
// (The slot the host plays is not known: an ask waits a while for the game's next save instead, guess_held.)
// A guest's ask is answered AT ONCE with the newest slot on disk, also right
// after the host's own save load: a guest never waits on the host's next door
// for a save. With no slot on disk the asker is told so at once
// (Send::no_save). After the host's own save load (on_host_load) the newest
// slot on disk may not be the loaded one (an older manual save loaded, a newer
// autosave on disk), so when the game writes a save after the load (the game
// saves at every door) every guest gets that one too (host_load).
//
// A save asked for (player reports 107, 129, 132: the root's case 1, the file
// on disk is as old as the host's last door): while the host plays a file,
// an ask opens a ROUND (on_ask with `fresh_after`): the hook asks the host's
// game for its own autosave once (take_save_request), and the ask is answered
// with the first save written after it (Send::fresh: the newest slot, the
// game now). The game may refuse (its own gate: autosave off in a cutscene or
// a boss room, its cooldown right after a door, a player state it does not
// save in); after kFreshSaveUs the ask is answered with the save on disk as
// today (Send::fresh false: the host's last save, and the log says so).
// Asks during a round join it: one save, a send to each.
class Planner {
 public:
  using Time = std::filesystem::file_time_type;
  struct Send {
    std::uint8_t to_player = 0;  // 0: every guest (host_load)
    protocol::SaveReason reason = protocol::SaveReason::join;
    bool no_save = false;  // the host has no save on disk: send pack_no_save()
    bool fresh = false;    // written after the ask (a round): the newest slot is the host's game now
    bool guess = false;    // the slot played is not known and the wait is over: the newest on disk, maybe another save
    bool operator==(const Send&) const = default;
  };
  // How long an ask waits for the save it asked the host's game for (well under the guest's re-ask,
  // kGuestReaskUs; the game writes a slot in about a second once it saves).
  static constexpr std::uint64_t kFreshSaveUs = 6'000'000;
  // row 600/620: the round's wait past kFreshSaveUs while the host's game will save soon (extend_round: its gate
  // took the ask, so it saves at the end of the talk or cutscene it is in; or only its player state refuses, which
  // lasts while the event lasts). 25 s: the guest re-asks every kGuestReaskUs from its last ask, so its 2nd re-ask
  // lands at about 30 s; a send at 25 s has its parts in before then (reask_due is false once parts came), and a
  // re-ask at 15 s joins the open round (one send). Under the guest's give-up (kGuestMaxAsks x kGuestReaskUs).
  static constexpr std::uint64_t kFreshSaveCapUs = 25'000'000;
  // row 620: why the host's game refused its autosave, in the order its gate main+0xba72d0 tests (the log names
  // the step; the hook acts on it): off_bits (mgr+0x158 bit 2 or 3), off (step 2: the game's Bool 0x7c138e1f set,
  // not named here; it refuses for good), cooldown (step 3: the float mgr+0x15c above FLT_EPSILON), player (step 4:
  // nothing else readable refuses, so a player state it does not save in, bits 0x48: lasts while the event lasts).
  // An unreadable Bool counts as 0.
  enum class Refusal : std::uint8_t { off_bits, off, cooldown, player };
  static Refusal refusal(std::uint32_t off_bits, bool bool_set, float cooldown) {
    if ((off_bits & 0xc) != 0) return Refusal::off_bits;
    if (bool_set) return Refusal::off;
    if (cooldown > std::numeric_limits<float>::epsilon()) return Refusal::cooldown;
    return Refusal::player;
  }
  // row 583: the host game's autosave cooldown (its AutoSaveMgr's float +0x15c; the game counts it down in a unit
  // not known here) read at two refusals: how long it still lasts, in microseconds, at the rate it fell between the
  // reads. nullopt when it did not fall (the game paused, the same frame) or the reads are out of order.
  static std::optional<std::uint64_t> cooldown_left_us(float before, std::uint64_t before_us, float now,
                                                       std::uint64_t now_us) {
    if (now_us <= before_us || !(before > now) || !(now > 0.0f)) return std::nullopt;
    const double per_us = static_cast<double>(before - now) / static_cast<double>(now_us - before_us);
    const double left = static_cast<double>(now) / per_us;
    if (!(left < 1e15)) return std::nullopt;
    return static_cast<std::uint64_t>(left);
  }
  // A repeated ask within kReaskUs of the last one taken is ignored, so a
  // guest cannot make the host send its save over and over; after that it is
  // taken again (a guest whose ask or answer was lost asks again: GuestSession
  // reask_due; or a rejoin under the same number before PLAYER_LEFT came).
  // `now_us`: a steady clock in microseconds. Returns whether it was taken.
  static constexpr std::uint64_t kReaskUs = 10'000'000;
  // `fresh_after`: the host plays a file (not the title, not a new game never saved), the folder's clock now: the
  // ask opens a round (or joins the open one) and waits for a save written after it. Without it the ask is
  // answered at the next look, as before.
  bool on_ask(std::uint8_t player, std::uint64_t now_us, std::optional<Time> fresh_after = std::nullopt) {
    if (const auto it = answered_.find(player); it != answered_.end() && now_us - it->second < kReaskUs) {
      return false;
    }
    answered_[player] = now_us;
    if (asks_.empty()) waiting_since_us_ = now_us;   // (not a re-ask: it would start the wait of guess_held over)
    asks_.insert(player);
    if (fresh_after && !round_) {
      round_ = Round{*fresh_after, now_us, true, std::nullopt};
    }
    return true;
  }
  // Once a round: whether the host's game is to be asked for its autosave now (the hook makes the call).
  bool take_save_request() {
    if (!round_ || !round_->request) return false;
    round_->request = false;
    return true;
  }
  // An ask waits for the save of a round.
  bool round_open() const { return round_.has_value(); }
  // row 583: the host's game refused the autosave for its cooldown after a save, and that cooldown outlasts the
  // round (the hook measured how fast it counts down: cooldown_left_us). Waiting gives nothing, so the round ends at
  // the next look (due) with the newest save on disk. That save is the game now (Send::fresh) when it was written
  // within kRecentSaveUs of `now` (the folder's clock): the save that started the cooldown. Older, it goes as the
  // save on disk (not fresh), still at once. No round open: nothing.
  static constexpr std::uint64_t kRecentSaveUs = 30'000'000;
  void end_round_cooldown(Time now) {
    if (round_) round_->cooled = now;
  }
  // row 600/620: the host's game will save soon (its gate took the ask, or only its player state refuses): the
  // round waits past kFreshSaveUs, up to kFreshSaveCapUs, for that save. No round open: nothing.
  void extend_round() {
    if (round_) round_->will_save = true;
  }
  // row 620: the game's own autosave-off Bool refuses (gate step 2): waiting gives nothing, so the round ends at
  // the next look with the save on disk (fresh only when one was written after the ask). No round open: nothing.
  void end_round_off() {
    if (round_) round_->off = true;
  }
  // How the round due() closed last ended (the host's log says which): saved (a save written after the ask),
  // limit (kFreshSaveUs, not extended), cap (kFreshSaveCapUs, extended), off (end_round_off), cooled
  // (end_round_cooldown); and how long it waited, on on_ask's clock.
  enum class RoundEnd : std::uint8_t { saved, limit, cap, off, cooled };
  RoundEnd last_round_ended() const { return last_round_end_; }
  std::uint64_t last_round_waited_us() const { return last_round_waited_us_; }
  // `slot_known`: the host knows the slot it loaded (PlayedSlot): that slot on disk is the save just loaded, so it
  // goes at once; otherwise the send waits for the game's next save (then the newest slot is the one played).
  void on_host_load(Time now, bool slot_known = false) {
    reload_ = true;
    if (slot_known) {
      loaded_at_.reset();
    } else {
      loaded_at_ = now;
    }
  }
  // A player left: its ask goes, and a player with its number may ask again.
  void forget(std::uint8_t player) {
    asks_.erase(player);
    answered_.erase(player);
    fresh_owed_.erase(player);
    if (asks_.empty()) round_.reset();   // (nobody waits for its save any more)
  }
  // A Send that could not go out (the outbox full): owed again at the next look. A player who left meanwhile is
  // not asked for again.
  void retry(const Send& send) {
    if (send.to_player == 0) {
      reload_ = true;  // (loaded_at_ is gone: the next look sends)
    } else if (answered_.count(send.to_player) != 0) {
      asks_.insert(send.to_player);
      if (send.fresh) fresh_owed_.insert(send.to_player);   // (the save of its round, not an older one)
    }
  }
  // Nothing owed: no ask and no reload.
  bool idle() const { return !reload_ && asks_.empty(); }
  // Whether the send to every guest waits for the game's next save after the host's load.
  bool waiting() const { return reload_ && loaded_at_.has_value(); }
  // What to send now, given the newest slot's write time (nothing when the
  // host has no save yet: then each ask gets a no_save Send). Each Send is
  // handed out once. `now_us`: the clock of on_ask (a round's time limit).
  // `slot_unknown_since` (design-progress-loss-0152 H10): the host plays a file and which slot is not known, since
  // then. The newest slot on disk is a guess at another age than the group's flags, so the asks wait (guess_held)
  // for the first save of the host's game after that: the newest slot is then the one played. The wait has a limit
  // (a game that does not save soon would leave the guest with no save at all): then the guess goes (Send::guess).
  std::vector<Send> due(std::optional<Time> newest_write, std::uint64_t now_us = 0,
                        std::optional<Time> slot_unknown_since = std::nullopt);
  // Whether an ask waits for that first save now: as long as its round waits; with no round (the game cannot be asked
  // for a save) kFreshSaveCapUs from the first ask, under the guest's give-up like the round's.
  bool guess_held(std::optional<Time> newest_write, std::optional<Time> slot_unknown_since,
                  std::uint64_t now_us) const {
    if (asks_.empty() || !is_guess(newest_write, slot_unknown_since)) return false;
    return round_ ? round_waits(now_us) : now_us - waiting_since_us_ < kFreshSaveCapUs;
  }

 private:
  struct Round {
    Time since;               // the folder's clock at the ask that opened it
    std::uint64_t start_us;   // on_ask's clock then
    bool request;             // take_save_request not taken yet
    std::optional<Time> cooled = std::nullopt;   // end_round_cooldown: the folder's clock then
    bool will_save = false;   // extend_round: wait up to kFreshSaveCapUs
    bool off = false;         // end_round_off: send now
  };
  // The newest slot on disk is not known to be the one played: nothing was saved since the slot is not known.
  static bool is_guess(std::optional<Time> newest_write, std::optional<Time> slot_unknown_since) {
    return newest_write && slot_unknown_since && *newest_write <= *slot_unknown_since;
  }
  // The open round still waits for its save (none written yet).
  bool round_waits(std::uint64_t now_us) const {
    if (round_->cooled || round_->off) return false;
    const std::uint64_t waited = now_us - round_->start_us;
    return waited < kFreshSaveUs || (round_->will_save && waited < kFreshSaveCapUs);   // (row 600/620)
  }
  RoundEnd last_round_end_ = RoundEnd::limit;
  std::uint64_t last_round_waited_us_ = 0;
  std::optional<Round> round_;
  std::set<std::uint8_t> fresh_owed_;   // a fresh Send that could not go out (retry)
  std::set<std::uint8_t> asks_;
  std::uint64_t waiting_since_us_ = 0;   // the first of asks_ came then (on_ask's clock)
  std::map<std::uint8_t, std::uint64_t> answered_;  // asks taken (when), until the player leaves
  bool reload_ = false;
  std::optional<Time> loaded_at_;  // the host's last load, until a save after it
};

// The slot the host's game plays (player report 120). The host used to answer every join with its newest slot on
// disk by write time, which is another file whenever the player loaded an older slot (or saved another one earlier):
// the guest got a save the host was not playing. Hookshot's patch 0025 reports each open of a slot's progress.sav
// on the account save; patch 0024 (when there) brackets each save the game loads (title, System > Load, Game Over's
// Try Again). Only definite signs set the slot:
// - a write: the game saves into the slot it plays;
// - a read inside a load window: the save being loaded (a load from temporary storage, Try Again's, opens none:
//   the slot stays the one played). Each open and each window mark carries patch 0025's count of opens at that
//   moment, so the order holds however the marks (game thread) and the polled opens (once a frame) arrive: a read
//   counted after the window's start is inside it, one counted before is not;
// - a read with no load windows on this runtime (no patch 0024): the last read when the load is seen.
// The title's menu (a new pick follows) forgets the slot; after it, a load with no read in its window leaves it
// unknown, and a game entered with no load since the title is a new game (nothing saved yet).
class PlayedSlot {
 public:
  using Path = std::filesystem::path;
  enum class Source : std::uint8_t { none, write, load_read, last_read };
  // An open of `slot_dir`'s progress.sav (`write`: opened for writing); `opens`: the count with it.
  void on_open(const Path& slot_dir, bool write, unsigned opens) {
    if (write) {
      set(slot_dir, Source::write);
    } else if (in_window_ && opens != window_opens_) {
      window_read_ = slot_dir;
    } else {
      last_read_ = slot_dir;
    }
  }
  // Patch 0024's load window: a save load starts (`start`) or the save is in, with the opens as they were then
  // (`opens`, the last one's `slot_dir` and `write`).
  void on_load_window(bool start, unsigned opens, const Path& slot_dir, bool write) {
    windows_ = true;
    if (start) {
      in_window_ = true;
      window_opens_ = opens;
      window_read_.reset();
      return;
    }
    in_window_ = false;
    loaded_ = true;
    if (opens != window_opens_ && !write && !slot_dir.empty()) {
      set(slot_dir, Source::load_read);   // the game read a slot between the two marks: the one it loaded
    } else if (window_read_) {
      set(*window_read_, Source::load_read);
    }
    window_read_.reset();
  }
  // The host's save load as the flag watcher sees it (no window on this runtime: the last read is the one loaded).
  void on_load_seen() {
    loaded_ = true;
    if (!windows_ && last_read_) set(*last_read_, Source::last_read);
  }
  // The title's menu is up: the player picks again (a file, or New Game).
  void on_title() {
    slot_.reset();
    source_ = Source::none;
    loaded_ = false;
    last_read_.reset();
    in_window_ = false;   // (the game's own start begins a load with no save in after it: closed here)
    window_read_.reset();
  }
  const std::optional<Path>& slot() const { return slot_; }
  Source source() const { return source_; }
  // The last slot known played, kept through the title (slot() forgets it there). A host asked for its save while on
  // the title sends this one, not the newest on disk: in a co-op save folder every slot can be as new (all written
  // by one transfer), so the newest is any of them.
  const std::optional<Path>& last() const { return last_; }
  // In the game with no load since the title, on a runtime that shows loads: a new game, nothing saved yet.
  bool new_game(bool in_game, bool title_seen) const {
    return windows_ && title_seen && in_game && !loaded_ && !slot_;
  }

 private:
  void set(const Path& p, Source s) {
    slot_ = p;
    last_ = p;
    source_ = s;
  }
  std::optional<Path> slot_;
  std::optional<Path> last_;
  Source source_ = Source::none;
  std::optional<Path> last_read_;
  std::optional<Path> window_read_;
  bool in_window_ = false;
  unsigned window_opens_ = 0;  // the opens at the window's start
  bool windows_ = false;  // patch 0024's windows came at least once
  bool loaded_ = false;   // a load since the title
};

// Since when the host plays a file whose slot is not known (Planner::due's slot_unknown_since, H10), from the last
// frame's `since`. `nothing`: no file of the group's is played (a new game not saved yet, a run). `loaded`: a save load
// of ours this frame. A slot known by its write keeps `since`: the game opens the file before the save is in it, and
// the autosave slots rotate, so until then it holds an older save (guess_held ends with the new write time).
std::optional<std::filesystem::file_time_type> slot_unknown_since(
    std::optional<std::filesystem::file_time_type> since, const PlayedSlot& played, bool nothing, bool in_game,
    bool loaded, std::filesystem::file_time_type now);

// The slot to send: `played` when it is a slot_NN folder of `game_dir` with a progress.sav, else the newest
// (newest_slot). `played_used` says which.
std::optional<std::filesystem::path> slot_to_send(const std::filesystem::path& game_dir,
                                                  const std::optional<std::filesystem::path>& played,
                                                  bool* played_used = nullptr);

// The newest slot_NN folder of a game save folder (by progress.sav's write
// time), or nothing.
std::optional<std::filesystem::path> newest_slot(const std::filesystem::path& game_dir);
std::optional<std::filesystem::file_time_type> newest_write(const std::filesystem::path& game_dir);

// A newer save of the play the host loaded (design-progress-loss-0152 H9): the group follows the slot loaded, so an
// older one takes everybody back; the host is told that a newer one is there. Nothing is loaded or merged for it.
struct NewerSlot {
  std::filesystem::path slot;
  std::chrono::seconds after{};  // written this long after the played one
};
// The newest slot_NN of `played`'s folder written after `played` whose playthrough id is `played`'s. `ids`: per
// slot folder name (CoopGoldMode::Playthroughs). Nothing when `played` has no id or none is newer; a newer slot with
// no id or another one is another play (or not known) and never counts.
std::optional<NewerSlot> newer_slot_of_play(const std::filesystem::path& played,
                                            const std::map<std::string, std::string>& ids);
// The host's chat line for it (one place for the wording).
std::string newer_save_line(const NewerSlot& newer);
// A slot folder's files (progress.sav must be there).
std::optional<SaveSlot> read_slot(const std::filesystem::path& slot_dir);

// A folder path as Longshot's save exports give it (patch 0008's hos_coop_fs_save_root, patch 0025's slot opens) as
// this system's path. Longshot builds them with backslashes (its nn_fs.c: "%s\\save\\%s"), on Linux too, where its
// own file calls turn each backslash into '/' (host/posix/win32_posix.c) but std::filesystem reads it as part of a
// name: the save folder ~/.local/share/longshot\save\<uid> was one file name there, so the multiplayer saves were copied from a
// folder that did not exist (row 433). On Windows the text as it is.
std::filesystem::path longshot_path(std::string_view text);

// Whether a folder is a co-op save folder (its name ends in kCoopSuffix).
bool is_coop_dir(const std::filesystem::path& dir);
// The co-op folder of a game save folder, and back. own_dir_of also takes the trial folder back (kTrialSuffix).
std::filesystem::path coop_dir_of(const std::filesystem::path& own_dir);
std::filesystem::path own_dir_of(const std::filesystem::path& coop_dir);

// Trial of Courage (design-rogue-core 3): a run plays on its own save file in a THIRD folder beside the game's own,
// "<title>-trial", so no save of the run (autosave, save prompt, Game Over's) can reach the story folder, which is not
// mounted during a run. trial_dir_of takes the own folder (or its co-op or trial folder) to it.
inline constexpr std::string_view kTrialSuffix = "-trial";
bool is_trial_dir(const std::filesystem::path& dir);
std::filesystem::path trial_dir_of(const std::filesystem::path& dir);

// The first multiplayer saves (the hook's solo/multiplayer save sets, coop_save ChooseSaveSet): `from` copied whole
// to `to`. The copy goes to `to` + ".part" and is renamed to `to` only once it is complete, so a failed copy never
// leaves a half `to` that would be played from ever after (a ".part" left by an earlier try is removed first). `from`
// is only read. No `from` at all (a player who never saved solo) in a folder that is there: `to` is made empty (`from`'s folder
// missing too: a wrong path, a failure). Files are copied as bytes, without
// their permissions (exFAT, NTFS and FUSE drives refuse a copy's mode: row 433); links are copied as what they point
// to, special files left out. False when `to` already exists (nothing done), when `from` is not a folder, or on a
// failure (`to` then absent; `error` says why, naming the path, and `code` is the system's error).
bool copy_dir_whole(const std::filesystem::path& from, const std::filesystem::path& to, std::string* error,
                    std::error_code* code = nullptr);

enum class WriteResult {
  written,
  not_coop,  // refused: the folder is not a co-op save folder (never a player's own saves)
  failed,    // a file could not be written
};
// Writes the host's slot into a co-op save folder: into slot_00, every other
// slot_NN already there and every slot_NN of `own_dir` (so whichever slot the
// load menu offers is the host's). Each slot is written whole into
// slot_NN.part (a name the game and newest_slot never use) and then renamed to
// slot_NN, so a half-written slot is never loadable. The player's own
// option.sav and account.sav are copied in from `own_dir` when the co-op
// folder has none yet (copied, never moved). Refuses any folder that is not
// a co-op folder.
struct OwnValue;   // (below, with the row 249 helpers)
struct OwnRecord;  // (below: design-join-host-items-0143)

// The trial folder emptied of its slot_NN folders and 'slot' written whole into slot_00 (slot_00.part, then renamed),
// so the folder holds exactly one slot: the title's Continue loads it. option.sav and account.sav are copied in from
// 'own_dir' when the trial folder has none. Refuses (not_coop) any folder that is not a trial folder, or 'own_dir'
// itself. Call only while the trial folder is NOT mounted (Longshot plays a work copy made at the mount).
WriteResult write_trial_save(const std::filesystem::path& trial_dir, const SaveSlot& slot,
                             const std::filesystem::path& own_dir);

// design-join-host-items-0143: where a player's own values for the game the session plays are kept. `records_dir`:
// the gold-race folder's own-values (one per player: installers, local co-op instances and lanes keep gold-race per
// player); `game_id`: the session's game id (16 lower hex), "" when the host sent none (an older host).
struct OwnSource {
  std::filesystem::path records_dir;
  std::string game_id;
};
// What write_coop_save did with the player's own values (for the log lines; never the id).
struct OwnApplied {
  int kept = -1;        // values put back from this game's record; -1: a first join (the host's values kept)
  int values = 0;       // values written into the host's save (either way)
  int filled = 0;       // of `kept`: ammo counts and magic raised to a bigger bag / meter (rejoin_values)
  bool adopted = false;  // the record was made now from the values an older version kept (once per co-op folder)
};
// The host's save written into the co-op folder (as above) with the player's own values for this game: its record ->
// rejoin_values; no record -> the co-op folder's old kept values, adopted once (adopt_own_values); none -> a first
// join: first_join_values (the host's values, full life and magic). Extras (row 519): from the record when trusted,
// else the solo save's, else Link. The record itself is written by the live game (P2), never here (except adoption).
WriteResult write_coop_save(const std::filesystem::path& coop_dir, const SaveSlot& slot,
                            const std::filesystem::path& own_dir, const OwnSource& source,
                            OwnApplied* applied = nullptr,
                            const std::function<void(std::vector<std::uint8_t>&)>& fix = {});

// Q1 of design-join-host-items-0143 (owner question open; recommended answer built): with Gold Skulltulas Not shared,
// a first join's race starts from 0 tokens (his own kills), never the host's count. P2's caller (OwnGoldLocked) reads it.
inline constexpr bool kFirstJoinGoldFromZero = true;

// Which save folder a game plays from (issue 167). Never from coop.ini's address: an invite join is 127.0.0.1
// (the join helper) and an old address may be a friend's while this player now hosts.
// - Where the save folder can be switched while the game runs (Hookshot's patch 0008): the session decides at the
//   first connection that has a host, whatever the start was (the title menu can Host or Join after any start): a guest
//   plays from the co-op folder, the host from its own. A guest that already has a save loaded (Link in the game: a
//   Join from the pause menu, a rejoin during play) is `coop_later`: it asks for the host's save all the same, but
//   its folder is not touched under the game being played (that would mix two saves): the save is written and
//   switched to on the title's menu (pending_step), and the chat tells the player to go there. Before, such a guest
//   kept its own saves and never asked, so it had only the shared flags and nothing of the host's unshared state
//   (player reports 107 and 120). `env` is not used there.
// - Where it is fixed when the game starts (the emulator): `env`, LICHII_COOP_HOST_SAVE when set (play.ps1: 1 for a
//   join, by address or invite; 0 for a host; or coop-options.ini), else its own.
enum class FolderChoice { wait, own, coop, coop_later };
FolderChoice folder_choice(std::optional<bool> env, bool can_switch, bool connected, bool is_host, bool in_game);
// Where the folder can be switched, the choice is per SESSION (the title menu: Join, back to the title, then Host in
// the same run plays from its own saves again): a choice made goes when the session that made it is over (`over`: a
// new client, or the client idle, stopped or refused; a reconnect is not), but never with a save loaded (Link in
// the game: no switch then).
bool decide_again(bool decided, bool over, bool in_game);
// A choice kept through a session's end because a save was loaded (decide_again says no), and now a NEW session is
// connected while Link is still in the game (a rejoin from the pause menu, or the player now hosts): that session
// chooses again at once, without touching the folder (folder_choice's `own` for the host, `coop_later` for a guest).
// `ended`: the session the choice was made for was seen over since.
bool rejoined_in_game(bool decided, bool ended, bool connected, bool in_game);
// Row 273: the choice was made for a role (host or guest) this game no longer has in the session it is connected to,
// so that choice is over too (`over` for decide_again / rejoined_in_game). The role changes without a new client and
// without the client going idle: a host migration (the host left, this guest hosts now), and a reconnect to a
// restarted server, where the first game back hosts (a guest that came back first hosts, the old host that came back
// later is a guest). A reconnect that keeps the role is not an end. `connected`: connected with a host known (the
// role is only read then; during the reconnect nothing changes).
bool role_changed(bool decided, bool connected, bool decided_as_host, bool is_host);
// Row 273: a game on the co-op folder (the host's save) goes back to its own folder once it is on the title's menu
// (`title_menu`: no file being picked) with no file played, and no live session holds it there (`held`: a guest of a
// live session, or a new host whose group stayed: keeps_group_save). So: the session ended (the Leave, the server
// gone: solo), or it hosts alone (a lone rejoiner, a host that took over during play with nobody staying). Never
// under a game being played or loaded.
// Trial of Courage: the trial folder is home-due the same way while no run holds it ('on_trial_dir', 'trial_held').
bool home_due(bool on_coop_dir, bool title_menu, bool in_game, bool held, bool on_trial_dir = false,
              bool trial_held = false);
// Row 273 (A #97's decision): a game that becomes the host with other players staying (a host migration, or others
// back on a restarted server before its choice) while on the co-op folder keeps playing that save, the group's game,
// for the whole session: the group's progress stays offered and no older own save goes to the guests. A host alone
// goes to its own saves.
bool keeps_group_save(bool on_coop_dir, bool others_in);

// A guest's pending switch to the co-op folder (Hookshot), each frame: `go` only on the title's menu with the host's
// save in and no file loaded (never during a load, where a re-mount changes the folder under the game's read: the
// 10.1 crash; never under a game being played). Else `keep`: also while Link is in the game (the player loaded
// their own file or a new game, maybe too early): the save still comes in and is switched to when they are back on
// the title's menu, so "load a save after Success" holds. The hook holds it while the player's own pick on the
// title loads (CoopSave::CancelPendingSwitch, ResumePendingSwitch).
enum class PendingStep { keep, go };
PendingStep pending_step(bool slot_in, bool title_up, bool in_game);
// A guest that asked without a switch (a join with a file loaded, Resync from host: AskAtTitle), or got the host's
// next save while it plays from the co-op folder (the host loaded a save), already has that folder mounted with the
// OLDER host's save. Once it is on the title's menu with no file loaded, the game goes back to its own folder first
// and the co-op folder is emptied, as on any join (folder_choice's `coop`); the new save is then written and switched
// to as always. Also when the new save is already in (rejoin-host-273-2): Longshot 3.1 stages the mounted folder in a
// work copy that a remount of the same folder never copies again, so a save written into it and "switched to" there
// would leave the game on the older save; leaving the folder first makes the switch copy it fresh. Before the new save
// is in, it keeps the title from offering the older one. `on_pending_dir`: the folder mounted is the pending co-op
// folder.
bool old_coop_first(bool pending, bool title_up, bool in_game, bool on_pending_dir);

// A303: a guest's host's save was asked for and is not in: the title must say so, whichever way the ask came (a Join at
// the title, a return to the title, Resync from host, a join with a file loaded).
struct AwaitedSave {
  bool pending = false;     // the co-op folder waits for the save (g_pending)
  bool suspended = false;   // the player's own pick loads: their choice
  bool live = false;        // a connected guest of the session
  bool in_game = false;
  bool save_in = false;     // whole already: written and switched to at once
  bool no_save = false;     // the host said it has none
};
bool host_save_awaited(const AwaitedSave& a);

// A guest's save state for ONE session (CoopSave): the ask sent, the parts coming in, a slot that came before the
// save folder was open, whether the host's save is written, the "stuck" note said. A new session starts from a
// fresh one (GuestSession{}), so a second Join in the same run asks again and gets the save again.
struct GuestSession {
  Assembler assembler;
  std::optional<SaveSlot> unwritten;
  bool asked = false;
  bool ready = false;
  bool no_save = false;   // the host said it has no save yet (pack_no_save)
  bool said_stuck = false;
  std::uint64_t last_part_us = 0;
  std::uint64_t asked_us = 0;   // when the last ask went out
  int asks = 0;                 // asks sent this session
  bool gave_up = false;         // the last ask got nothing whole: the guest stopped asking (give_up_due)
  std::uint32_t transfer = 0;   // the transfer id of the last part that came (note_part)
  bool dropped = false;         // the last part ended in nothing kept: a bad CRC, or refused (note_dropped)
};

// A part of the host's save came (transfer `transfer_id`) at `now_us`. A new transfer (the host loaded another
// save, or answered again) starts fresh: gave_up ends, so it can give up (and say so) again if it stalls too.
void note_part(GuestSession& s, std::uint32_t transfer_id, std::uint64_t now_us);

// The part just noted (note_part) left nothing kept: the whole transfer came with a bad CRC (the assembler dropped
// it), or a part was refused (another player than the host, e.g. the old host just after a host change; a header
// that does not match) while nothing of a transfer is in. Nothing is on its way now, so the guest asks again as when
// nothing at all came (reask_due, then give_up_due); without this the part (note_part moved last_part_us past
// asked_us) read as "parts came" and the guest waited at the title for ever. A later part clears it (note_part).
void note_dropped(GuestSession& s);

// The host's save came but could not be written or switched to: the ask is over (nothing is on its way), so the
// request state is cleared. Without this "asked && !ready" read as "coming" for the rest of the session (Resync
// then said "already on its way" for good). A later ask (Resync from host) starts a fresh GuestSession.
void note_write_failed(GuestSession& s);

// Is the host's save on its way: a slot waiting for the title, a transfer with a part in the last `stuck_us`, or an
// ask still waiting for its answer (not given up, not refused, not failed).
bool save_coming(const GuestSession& s, std::uint64_t now_us, std::uint64_t stuck_us);

// A guest asks again kGuestReaskUs after its last ask when nothing at all came (the ask or the whole answer was
// lost, or the host refused it as too soon), when what came was dropped (note_dropped: a bad CRC, a refused part), or when a transfer stopped part way and no part came for
// kGuestReaskUs (a part lost: the host sends the whole save again, under a new transfer id); at most
// kGuestMaxAsks times a session. Not while parts come in, once the save (or "no save") is in, or once the slot
// waits to be written.
inline constexpr std::uint64_t kGuestReaskUs = 15'000'000;
inline constexpr int kGuestMaxAsks = 4;
bool reask_due(const GuestSession& s, std::uint64_t now_us);
// Once a session: the kGuestMaxAsks-th ask got nothing whole either (it would be due again, but the asks are used
// up). The guest stops waiting: Loading ends (GuestNotices::on_gave_up) and the player plays on.
bool give_up_due(const GuestSession& s, std::uint64_t now_us);

// The Lobby tab's "Resync from host" (player report 120): a guest asks for the host's save again at any time. The
// same path as on joining (SAVE_ASK, asked again until it is whole, GuestNotices in the chat); the save is written
// and switched to only on the title's menu (pending_step), so a press during a cutscene, a load or play never
// touches the running game. Refused for the host, without a session, where the save folder cannot switch (the
// emulator: its folder is fixed at the start; checked first: such a game never has a live session's choice), and
// while a transfer is still coming in.
enum class ResyncCheck : std::uint8_t { go, not_guest, no_switch, coming };
ResyncCheck resync_check(bool connected_guest, bool can_switch, bool coming);
// Back on the title (the player's Quit, Game Over's Quit Game, any return), a guest who played a file in this session
// asks for the host's save again by itself, the same ask as Resync from host (AskAtTitle): the next Load or Continue is
// the host's save, never the file it played before (its own copy of the world). Unlike the button it never explains
// itself: when it does not go, nothing is said. It goes only when all hold:
struct TitleResync {
  bool title_came = false;         // the title's menu has just come up
  bool connected_guest = false;    // a connected guest of a live session (CanResync)
  bool played_in_session = false;  // a file was played in this session (on joining the save is asked anyway)
  bool on = true;                  // LICHII_COOP_TITLE_RESYNC is not 0
  bool can_switch = false;         // this game's save folder can switch (not the emulator's fixed one)
  bool plays_hosts_save = false;   // the guest plays from the co-op folder (not LICHII_COOP_TEST_OWN_SAVE, not a
                                   // failed folder switch): a guest that keeps its own saves keeps them
  bool ask_waiting = false;        // an ask already waits for the title or a save is coming (a join with a file
                                   // loaded, the button, a transfer under way)
};
bool title_resync_due(const TitleResync& t);

// A guest's chat lines about the host's save (the owner's wording). The player loads the save themselves (nothing
// presses the title's buttons); these lines say when:
// - kLoading once per transfer, when its first part comes;
// - kSuccessTitle / kSuccessPlaying once it is written whole and the game plays from the co-op folder (at the title,
//   or in the game: a join during play, or the host loaded another save);
// - kTooEarly once per transfer if the player loads a save (Link comes into the game) after kLoading and before
//   Success.
class GuestNotices {
 public:
  // `in_game`: Link is in the game when these lines start (a join or a Resync during play): that file was loaded
  // before any host's save was asked for, so it is never "too early".
  explicit GuestNotices(bool in_game = false) : was_in_game_(in_game) {}
  static constexpr std::string_view kLoading = "Host save loading, don't load a save.";
  static constexpr std::string_view kSuccessTitle = "Success, load any save.";
  static constexpr std::string_view kSuccessPlaying = "Success, load any save for changes to occur.";
  static constexpr std::string_view kTooEarly =
      "That save loaded before the host's save was in: go back to the title and load a save after Success.";
  static constexpr std::string_view kGaveUp = "The host's save did not come: play on, or join again to get it.";
  // A guest that joined with a file loaded (FolderChoice::coop_later).
  static constexpr std::string_view kJoinedPlaying =
      "You joined with a file loaded: the host's save is coming. To play from the host's progress, go back to the "
      "title and load a save once the chat says Success.";
  // A guest back on the title after playing in the session (save::title_resync_due): the host's save is asked for.
  static constexpr std::string_view kTitleAsked = "The host's save is coming: load a save once the chat says Success.";
  // A guest of a session in race mode (it keeps its own saves; row 378b): no host's save is asked or waited for.
  static constexpr std::string_view kRaceOwn = "Race mode is on: you play your own save, not the host's.";
  // row 600/620: the host's round waits for its game's own save past Planner::kFreshSaveUs while it is in a talk or
  // a cutscene (up to Planner::kFreshSaveCapUs). Once, kWaitingUs after the first ask with no part in yet (on_wait).
  // The guest cannot tell that wait from a round that was NOT extended (off bits, the 6 s limit with a slow first
  // part, a host still loading whose Planner waits for its next save), so the words name no cause and are true for
  // each (review note 3, review-build-save-ask-wait-0141).
  static constexpr std::string_view kWaiting =
      "Still waiting for the host's save: it comes once their game has saved and sent it.";
  static constexpr std::uint64_t kWaitingUs = 7'000'000;
  // The ask went out (the first one starts kWaiting's clock; a re-ask does not).
  void on_asked(std::uint64_t now_us) {
    if (asked_) return;
    asked_ = true;
    first_ask_us_ = now_us;
  }
  // Another line already says the save is coming (kJoinedPlaying, kTitleAsked, Resync from host): no kWaiting.
  void quiet_wait() { said_wait_ = true; }
  // Each frame while the guest waits: kWaiting once, kWaitingUs after the first ask, while no part came and the ask
  // is not over (no save, failed, kept own, gave up, Success); else "".
  std::string on_wait(std::uint64_t now_us);
  // A part of transfer `transfer_id` (of `count` parts) came: kLoading when it is a new transfer of a save, else "".
  // A "no save" answer is one part (pack_no_save: a few bytes); a save slot is about 170 KB, many parts.
  std::string on_part(std::uint32_t transfer_id, std::size_t count);
  // The host answered "no save", or the transfer ended without a save to play (damaged, not a slot, the write or
  // the folder switch failed): no Loading any more (the caller says what happened), no kTooEarly.
  void on_no_save() {
    loading_ = false;
    over_ = true;
  }
  void on_failed() {
    loading_ = false;
    over_ = true;
  }
  // The save came whole but this guest keeps its own saves (race mode, LICHII_COOP_TEST_OWN_SAVE): nothing is
  // written, so no Success line; Loading is over, and a save loaded from now on is never kTooEarly (smoke-load-0130:
  // the rc11 smoke's B said kTooEarly after 'the host's save is in').
  void on_kept_own() {
    loading_ = false;
    over_ = true;
  }
  // The guest stopped asking (give_up_due): no Loading any more, no kTooEarly; kGaveUp.
  std::string on_gave_up();
  // The save is written and played from: kSuccessTitle when Link is not in the game, else kSuccessPlaying.
  std::string on_ready(bool in_game);
  // Each frame: Link in the game or not. kTooEarly when Link came in while the save was still loading.
  std::string on_in_game(bool in_game);
  bool loading() const { return loading_; }

 private:
  bool started_ = false;
  std::uint32_t transfer_ = 0;
  bool loading_ = false;
  bool said_early_ = false;
  bool was_in_game_ = false;
  bool asked_ = false;          // on_asked
  std::uint64_t first_ask_us_ = 0;
  bool said_wait_ = false;      // kWaiting said (or quiet_wait)
  bool over_ = false;           // the ask is over: no kWaiting any more
};

// The slot_NN folders of a co-op save folder taken away, so it holds nothing until the host's save comes (a guest
// switching to it must not find an older host's save and load that). The guest's own values are kept first
// (keep_own_values, row 249). Refuses a folder that is not a co-op one.
// Returns the folders removed, or -1.
// The group tag (below) goes with the slots it names.
int clear_coop_slots(const std::filesystem::path& coop_dir);

// design-rehost-newer-save-0153 phase 1: a guest's co-op copy its game saved into is never lost to the next join. Beside
// the slots of a co-op folder lies a small tag (kGroupTagFile) that says which game they are and what they started
// from; before the slots are taken out or written over, a copy played on since is kept whole in a store on this PC,
// `store`/<game id>/<crc>/ (gold-race/group-saves) with its tag. Nothing is merged and no slot of a player is touched.
inline constexpr std::string_view kGroupTagFile = "coop-group-save.txt";
struct GroupTag {
  std::string game;                // the session's game id (16 lower hex)
  std::uint32_t base = 0;          // CRC-32 of the host's packed slot the copy started from
  std::uint32_t wrote = 0;         // CRC-32 of the packed slot as written here (own values in): unchanged = not played on
  std::int64_t written_ms = 0;     // that slot's own write time, ms since 1970 on this PC's clock
  std::optional<std::int64_t> led_ms;  // since when this game goes on in the folder without that host; none: it did not
  std::string seeds = "-";         // the randomizer seeds played ("-": none, "?": not known then); no spaces
  bool gold_own = false;           // Gold Skulltulas Not shared: the copy holds this player's own race
  bool gold_mixed = false;         // gold_own, but others' are in it too: never taken into this player's race
  std::int64_t saved_ms = 0;       // a kept copy: when the game last saved it (0 in a co-op folder)
  bool led() const { return led_ms && saved_ms > *led_ms; }   // a kept copy: saved while this game led the group
  bool operator==(const GroupTag&) const = default;
};
std::string group_tag_text(const GroupTag& tag);
std::optional<GroupTag> parse_group_tag(std::string_view text);   // nothing for a damaged one
std::optional<GroupTag> load_group_tag(const std::filesystem::path& dir);
// The tag of the slots just written into a co-op folder: `tag` with wrote and written_ms read from the newest slot.
bool write_group_tag(const std::filesystem::path& coop_dir, GroupTag tag);
// A tag put back as it is (its slots were not written anew).
bool put_group_tag(const std::filesystem::path& coop_dir, const GroupTag& tag);
// The tag taken away: before other slots are written (a cut in between leaves slots with no tag, never another game's).
void drop_group_tag(const std::filesystem::path& coop_dir);
// This game goes on in the co-op folder without the host it came from (it hosts the group's save, or the session ended
// with a file loaded), from `now_ms` on. True when the tag was changed (no tag, or led already: nothing).
bool mark_group_led(const std::filesystem::path& coop_dir, std::int64_t now_ms);
// Others' Gold Skulltulas come into a gold_own copy from now on. True when the tag was changed.
bool mark_group_gold_mixed(const std::filesystem::path& coop_dir);

inline constexpr std::size_t kKeptLed = 3;     // per game: the last ones saved while this game led the group ...
inline constexpr std::size_t kKeptOther = 1;   // ... and the newest other one, which never displaces a led one
inline constexpr std::size_t kKeptGames = 8;   // games in the store; the one saved longest ago goes
struct KeptSave {
  std::filesystem::path dir;   // progress.sav, caption.sav and the tag
  GroupTag tag;
};
// The kept copies of a game, newest first. One whose tag cannot be read, or is another game's, is left out (and left
// where it is).
std::vector<KeptSave> kept_saves(const std::filesystem::path& store, std::string_view game);
struct KeepResult {
  enum class What : std::uint8_t {
    nothing,   // no tag, no slot, or our game did not save into the copy
    kept,
    already,   // the same save is in the store
    failed,    // `why`; the co-op folder is as it was
  };
  What what = What::nothing;
  bool led = false;
  std::chrono::seconds after{};   // saved this long after the host's file was written here
  std::string why;
  bool held = false;    // failed, and the newer save is whole in `coop_dir`: its slots must not be taken out or written over
  bool moved = false;   // kept by moving the slot: there was no room for a copy
  KeptSave save = {};   // kept: where, and its tag
};
// The copy in `coop_dir` put into the store if our game saved into it since it was written. Only reads `coop_dir`,
// but with `may_move` (its slots are about to go, and the game does not play from it): a copy that cannot be written (a
// full disk) is moved there instead, which needs no room.
KeepResult keep_group_save(const std::filesystem::path& coop_dir, const std::filesystem::path& store, bool may_move = false);
void fail_store_copies_for_test(bool on);   // as on a full disk
// The guest's chat line for a copy kept (one place for the wording).
std::string kept_save_line(const KeepResult& kept);

// design-rehost-newer-save-0153 phase 2: a kept copy taken as a save of our own. Whole, into a free slot, never merged and
// never over a slot that is there; the game's own load of it then decides for the group.
// The game's slots by quest (Longshot's saves.md): 6 a quest, slot_00 to slot_05 and Master Quest's slot_06 to slot_11;
// with its save slots mod 50 a quest, past the 6 by turns (slot_12, 14, ... 98; Master Quest's 13, 15, ... 99).
struct QuestSlot {
  bool master_quest = false;
  int index = 0;   // from 0 in its quest
  bool operator==(const QuestSlot&) const = default;
};
inline constexpr int kMaxQuestSlots = 50;
std::optional<QuestSlot> quest_slot(std::string_view folder);   // nothing for a name that is no slot's
std::string slot_folder(QuestSlot slot);                        // "" out of range
// The places the game's save list has now, per quest (its caption manager; 0: not read).
struct SlotPlaces {
  int normal = 0;
  int master_quest = 0;
};
// The first slot of `beside`'s quest that the game lists and that has nothing on disk; nothing: all taken.
std::optional<std::filesystem::path> free_slot(const std::filesystem::path& own_dir, const std::filesystem::path& beside,
                                               SlotPlaces places);

// The save the group follows as the host's load that decided read it: a kept copy is newer than THIS one, never than the
// slot now (a join has the host's game autosave first).
struct PlayedBase {
  std::filesystem::path slot;
  std::int64_t saved_ms = 0;
  std::optional<std::uint32_t> crc;   // of its packed files; none: the game has saved into it since
};
std::optional<std::int64_t> slot_saved_ms(const std::filesystem::path& slot);
std::optional<PlayedBase> played_base(const std::filesystem::path& slot);

struct GroupOffer {
  KeptSave save;
  bool continues = false;         // it was played on from the very file loaded (no clock needed)
  std::chrono::seconds after{};   // saved this long after it, by this PC's clock
  // Phase 3: the guests who have it (their numbers); empty: it is on this PC. save.dir is then where it goes once it came.
  std::vector<std::uint8_t> from = {};
  std::string id() const { return save.dir.filename().string(); }   // (its CRC: the same save is the same offer)
};
inline constexpr std::size_t kMaxOffers = 3;
inline constexpr std::chrono::seconds kOfferNewer{60};
inline constexpr std::chrono::seconds kOfferLine{600};   // a chat line only for a led copy or one this much newer
// The kept copies of `game` newer than `base`, newest first. `seeds`: the session's (tag_word of the same text the tag
// has). `left_out`: how many newer ones another seed leaves out.
std::vector<GroupOffer> offers_here(const std::filesystem::path& store, std::string_view game, const PlayedBase& base,
                                    std::string_view seeds, int* left_out = nullptr);
std::string tag_word(std::string text);   // one word on one line, "-" for none (GroupTag::seeds)
bool offer_line_due(const GroupOffer& offer);
// The host's chat line. `who`: the names of the guests who have it ("" on this PC).
std::string offer_line(const GroupOffer& offer, const std::string& who = {});
std::string offer_help(const GroupOffer& offer);   // the row's help (160 characters at most)
std::string imported_line(const GroupOffer& offer);
std::string local_time_words(std::int64_t ms);     // "Dec 21, 22:40", this PC's time

struct ImportResult {
  enum class What : std::uint8_t { written, no_place, failed };
  What what = What::failed;
  std::filesystem::path slot;
  std::uint32_t crc = 0;   // of the slot as written
  std::string why;         // failed
};
// `copy` into a free slot of `own_dir`, with the player's OWN values: this game's record, else those of the slot loaded
// (`played`); never the copy's. `adopt` gives the slot's name its playthrough id BEFORE the slot is there (a slot with no
// id would load as a new play); false: nothing is written. Written into <slot>.part, read back, then renamed onto a name
// that does not exist; it keeps the time the copy was saved. A failure leaves every slot as it was.
// `own_gold` (phase 4, only for a copy with Gold Skulltulas Not shared): puts the player's own Gold Skulltulas into the
// file, before the own values (a wallet tier is one of them); false (`why`), or no `own_gold`: nothing is written.
ImportResult import_group_save(const std::filesystem::path& own_dir, const KeptSave& copy, const OwnSource& source,
                               const std::filesystem::path& played, SlotPlaces places,
                               const std::function<bool(const std::string&)>& adopt,
                               const std::function<void(std::vector<std::uint8_t>&)>& fix = {},
                               const std::function<bool(std::vector<std::uint8_t>&, std::string&)>& own_gold = {});
// Phase 4: the saves the host's player answered Keep for (GroupOffer::id), beside the kept copies: not asked about again
// by itself, also not in a later session. The last kMaxKeptOlder, the newest answer last; damaged lines are left out.
inline constexpr std::string_view kKeptOlderFile = "kept-older.txt";
inline constexpr std::size_t kMaxKeptOlder = 64;
std::vector<std::string> load_kept_older(const std::filesystem::path& store);
bool save_kept_older(const std::filesystem::path& store, std::span<const std::string> ids);
std::optional<std::uint32_t> slot_crc(const std::filesystem::path& slot);
// design-rehost-newer-save-0153 phase 3: the same offer from a guest's PC (SAVE_OFFER, docs/protocol.md "Save transfer").
// The guest: what it offers the host of `game`, the newest copy it saved while it led the group and the newest other one
// (at most kMaxOffersSent). `seeds`: the session's. Whether one is newer is the host's to say.
inline constexpr std::size_t kMaxOffersSent = 2;   // (the server takes no more from one connection)
std::vector<KeptSave> saves_to_offer(const std::filesystem::path& store, std::string_view game, std::string_view seeds);
// A kept copy packed for sending; empty: it is not there any more, or damaged.
std::vector<std::uint8_t> packed_kept(const KeptSave& kept);
std::uint64_t game_number(std::string_view game);   // a game id's 16 hex digits as SAVE_OFFER has them; 0: not one
std::optional<protocol::SaveOffer> make_offer(const KeptSave& kept, std::uint32_t offer_id, std::int64_t now_ms);

// When this game hosted before, with the file it loaded still played (a Leave, or the server lost, and Host again).
struct HostedSpan {
  std::int64_t from_ms = 0;
  std::int64_t to_ms = 0;
};

// The host: the saves its guests offered, and the one it is getting. Nothing here writes a file.
class OfferBook {
 public:
  static constexpr std::size_t kMaxHeard = 32;
  static constexpr std::uint8_t kMaxTakes = 2;   // of one offer: the server lets it be sent twice
  static constexpr std::uint64_t kPartWaitUs = 15'000'000;
  // An offer heard at `now_ms` by this PC's clock (its age becomes a time of this clock: two PCs' clocks never meet).
  // The same save of the same player again (it came back in) takes the place of the older offer: false.
  bool hear(const protocol::SaveOffer& offer, std::int64_t now_ms);
  // The offers of `game` newer than `base` (as offers_here), newest first, the same save of two guests once. One saved
  // since `hosting_ms`, when this game began to host, is no newer progress: this game was in that session too. The same for
  // one saved in an earlier session of ours since the load (`hosted`, up to kOfferNewer after its end).
  std::vector<GroupOffer> rows(const std::filesystem::path& store, const std::string& game, const PlayedBase& base,
                               std::string_view seeds, std::int64_t hosting_ms,
                               std::span<const HostedSpan> hosted = {}) const;
  // Take: the answer for one guest who has it, whose parts are waited for from now on (one save at a time: an earlier one
  // is not waited for any more). Nothing: nobody has it now.
  std::optional<protocol::SaveOfferAnswer> take(const GroupOffer& offer, std::uint64_t now_us);
  // Keep: the answers for all who have it. Their offers stay known (the player may ask for the row again).
  std::vector<protocol::SaveOfferAnswer> keep(const GroupOffer& offer) const;
  bool getting() const { return getting_.has_value(); }
  void stop() { getting_.reset(); }   // not waited for any more; its offer stays
  enum class Got : std::uint8_t {
    nothing,   // still coming, or not ours to wait for
    again,     // damaged, or no part for kPartWaitUs: `answer` asks for it once more
    failed,    // twice so, or its player left: its offer is gone
    whole,     // bytes() has it, its CRC the offered one; every offer of it is gone
  };
  Got part(const protocol::SavePart& part, std::uint64_t now_us, protocol::SaveOfferAnswer& answer);
  Got wait(std::uint64_t now_us, protocol::SaveOfferAnswer& answer);   // each frame
  std::vector<std::uint8_t> bytes() { return std::exchange(bytes_, {}); }
  Got left(std::uint8_t player);   // failed or nothing
  void clear();

 private:
  struct Heard {
    std::uint8_t player = 0;
    std::uint32_t id = 0;
    std::uint64_t game = 0;
    std::int64_t saved_ms = 0;
    std::uint32_t size = 0;
    std::uint32_t crc = 0;
    std::uint32_t base = 0;
    bool led = false;
    bool gold_own = false;
    std::uint8_t takes = 0;
  };
  struct Getting {
    std::uint8_t player = 0;
    std::uint32_t id = 0;
    std::uint64_t last_us = 0;   // the take, or the last part
    Assembler in;
  };
  Heard* heard(std::uint8_t player, std::uint32_t id);
  Got once_more(std::uint64_t now_us, protocol::SaveOfferAnswer& answer);
  std::vector<Heard> heard_;
  std::optional<Getting> getting_;
  std::vector<std::uint8_t> bytes_;
};
// A save that came whole, put into the store as `offer` says (offer.save.dir, its tag): then taken as a copy of this PC.
// The very same save there already stays as it is. False: `why`, and nothing was changed.
bool store_offered(const GroupOffer& offer, std::span<const std::uint8_t> packed, std::string& why);
// The host loaded it: the kept copy goes, and the tag of a co-op folder that still holds the same save (else the next
// look would keep it again).
void forget_group_save(const KeptSave& copy, const std::filesystem::path& coop_dir);

// Row 249: a guest's own values. Every value the game keeps per player (game_items.hpp ItemRule::per_player:
// rupees, ammo, bottle contents, life, magic) lives for a guest only in its co-op folder's slots, which each join,
// return to the title and Resync replace with the host's save. So before a co-op folder's slots are taken out or
// written over, the guest's own values are read from its newest slot and kept in kOwnValuesFile in that folder, and
// every host's save written there gets them back. The host's own saves and solo saves are never touched.

// The saved game's records (tools/autotest/save_flags.py, little-endian): magic 0x01020304, the pool's offset at 8,
// from 0x20 a table of 8-byte records. A record whose first word is 0 opens a type (its second word the type id, 0 to
// 0x1f in order, then the end record 0x20); any other first word is a value's hash, and for the inline types (Int 2,
// Enum 6, UInt 20) the second word is the value. No checksum.
inline constexpr std::uint32_t kSaveTypeBool = 0;
inline constexpr std::uint32_t kSaveTypeInt = 2;
inline constexpr std::uint32_t kSaveTypeEnum = 6;
inline constexpr std::uint32_t kSaveTypeUInt = 20;
struct SaveValueAt {
  std::size_t offset;  // of the value word
  std::uint32_t type;
};
// Where the inline value `hash` (of the type `type`, or of Int, Enum or UInt when nothing; a Bool only when asked
// for) sits in a progress.sav, or nothing (not a save, a table out of order, or no such value).
std::optional<SaveValueAt> save_value_at(std::span<const std::uint8_t> progress, std::uint32_t hash,
                                         std::optional<std::uint32_t> type = std::nullopt);

struct OwnValue {
  std::uint32_t hash;
  std::uint32_t value;
  bool operator==(const OwnValue&) const = default;
};
// Row 519 (3.5): values that are each player's own beside the items' (Character Select's saved values: the module
// sets them at start; process-wide; empty, the default, is row 249's behaviour exactly, bytes and all). Item hashes,
// 0 and repeats are left out. Each is read and written inline where a save has it (Int/Enum/UInt, else Bool), with no
// capacity limit; a value that is not inline (a string, an array) is never read.
void set_extra_own_values(std::vector<std::uint32_t> hashes);
std::vector<std::uint32_t> extra_own_values();
// The per-player values a progress.sav holds, in item_flags() order, then the extras it has (extra_own_values order).
std::vector<OwnValue> read_own_values(std::span<const std::uint8_t> progress);
// `own` written into a progress.sav in place, each where that save has it, never above that save's own capacity for
// it (wallet, bomb bag, quiver, bullet bag, stick and nut capacity, MPMax, MaxLife; at least 0), a bottle's content
// only where that save's bottle IsValid is true, and never a life of 0. Returns how many values were written.
int put_own_values(std::vector<std::uint8_t>& progress, std::span<const OwnValue> own);
// design-join-host-items-0143: a first join (no record for this game): every per-player value as the host's save has
// it (rupees, ammo incl. Bombchus and Magic Beans, bottle contents), except Life = that save's MaxLife and MP = its
// MPMax. Only values the save has (an unread MaxLife/MPMax: Life/MP left out, so the host's stay). Item values only.
std::vector<OwnValue> first_join_values(std::span<const std::uint8_t> progress);

// A player's own values for one game (own-values/<id>.txt) and the capacities they were held under: cap lines for each
// own limit's capacity (the wallet, bomb bag, quiver, bullet bag, stick and nut members of 0xf80f8077, MPMax, MaxLife)
// and each bottle's IsValid. A record adopted from an older file has no caps.
struct OwnRecord {
  std::vector<OwnValue> values;
  std::vector<OwnValue> caps;
  bool trusted = true;  // its extras are this player's (head 3 always; an adopted head-2 file; never head 1)
};
// One value of the running game (P2) or of a save, by hash; nothing when it cannot be read.
using OwnReader = std::function<std::optional<std::uint32_t>(std::uint32_t hash)>;
// The record of what `read` holds: the per-player values (item_flags() order), then the extras, then the cap lines.
// Nothing when Life cannot be read or is <= 0 (a dead or not-yet-loaded Link is never what he left with).
std::optional<OwnRecord> record_of(const OwnReader& read);
// A reader over a progress.sav (values inline; a bottle's IsValid as the Bool it is; extras as put_own_values finds them).
OwnReader save_reader(std::span<const std::uint8_t> progress);
// The values to put back at a rejoin: the record's, with the game's own fill for a capacity that grew while he was
// away (the save's cap > the record's cap line): ammo count = the save's capacity, MP = MPMax; rupees and Life kept
// (wallet "No fill", no proven fill for a heart); a bottle the record did not own (IsValid 0): Empty. A value with no
// cap line (an adopted old file) is kept as it is. put_own_values clamps after. `filled`: how many were raised.
std::vector<OwnValue> rejoin_values(std::span<const std::uint8_t> progress, const OwnRecord& record,
                                    int* filled = nullptr);
// "coop-own-values 3", the value lines ("0x<hash> <value>"), then "cap 0x<hash> <value>" lines.
std::string own_record_text(const OwnRecord& record);
// Heads 1 and 2 (no caps; extras trusted only for head 2) and 3 (caps; extras trusted). Nothing for anything else.
std::optional<OwnRecord> parse_own_record(std::string_view text);
// A game id a record may be named by: 16 lower hex digits, or "" (an older host that sends none).
bool valid_game_id(std::string_view id);
// <records_dir>/<id>.txt, or <records_dir>/host-unknown.txt for ""; nothing for an id valid_game_id refuses.
std::optional<std::filesystem::path> own_record_path(const std::filesystem::path& records_dir, std::string_view id);
std::optional<OwnRecord> load_own_record(const std::filesystem::path& records_dir, std::string_view id);
// Written whole (a temp file named with the process id, then renamed over). False for a refused id or a failed write.
bool save_own_record(const std::filesystem::path& records_dir, std::string_view id, const OwnRecord& record);

// design-join-load-place-0142 phase 3 (own place): where a guest last was in one game, kept on its own PC beside its own
// values (own-values/<id>.place.txt), written by the live game while it plays that game's co-op slot
// (coop_teleport_game.cpp), read after the first load of that slot after a title: a rejoin comes back there
// (CoopTeleport::PlanComeBack). Keyed by the game id, as the own values are (the host's playthrough, not his name).
struct PlaceRecord {
  std::string scene;                // the game's scene name
  std::string start;                // the start point of scene nearest the place when written ("-": none known)
  float x = 0, y = 0, z = 0;        // our Link's place
  std::optional<std::uint8_t> age;  // 0 child, 1 adult (coop::protocol::Age); nothing: not read
  std::int64_t written_ms = 0;      // the system clock at the write (ms since 1970)
  bool operator==(const PlaceRecord&) const = default;
};
// "coop-own-place 1", then "scene <name>", "start <name>", "at <x> <y> <z>", "age child|adult|-", "written <ms>".
std::string place_record_text(const PlaceRecord& record);
// Nothing for another head, a line missing or damaged, or a scene or start that is empty, over 64 characters or holds a
// space or a control character.
std::optional<PlaceRecord> parse_place_record(std::string_view text);
// <records_dir>/<id>.place.txt (host-unknown.place.txt for ""); nothing for an id valid_game_id refuses.
std::optional<std::filesystem::path> place_record_path(const std::filesystem::path& records_dir, std::string_view id);
std::optional<PlaceRecord> load_place_record(const std::filesystem::path& records_dir, std::string_view id);
// Written whole, as save_own_record. False for a refused id or a failed write.
bool save_place_record(const std::filesystem::path& records_dir, std::string_view id, const PlaceRecord& record);
inline constexpr std::string_view kOwnValuesAdopted = "coop-own-values.adopted.txt";
// Once per co-op folder (no kOwnValuesAdopted there yet): the values an older version kept (keep_own_values from its
// newest slot, else kOwnValuesFile) become this game's record when it has none (no caps); kOwnValuesFile is then
// renamed to kOwnValuesAdopted (never deleted; none: an empty kOwnValuesAdopted). Returns the adopted record, if any.
std::optional<OwnRecord> adopt_own_values(const std::filesystem::path& coop_dir, const OwnSource& source);
// Trial of Courage (the run kit): 'values' written into a progress.sav in place, any item flag of item_flags() (an
// inline Int/Enum/UInt, a Bool as its record), each where that save has it, with NO own-limit clamp (the kit sets the
// capacities and hearts it wants); never a life of 0, never a hash that is not an item flag. Returns how many.
int put_values(std::vector<std::uint8_t>& progress, std::span<const OwnValue> values);

inline constexpr std::string_view kOwnValuesFile = "coop-own-values.txt";
// `trusted`: head "coop-own-values 2" (row 519 3.5: the extras in it, and in the co-op slot after it, are this
// player's); else "coop-own-values 1".
std::string own_values_text(std::span<const OwnValue> own, bool trusted = false);
// Nothing for a text that is not one (another version, a damaged line). Both heads are read.
std::optional<std::vector<OwnValue>> parse_own_values(std::string_view text);
struct KeptValues {
  std::vector<OwnValue> values;
  bool trusted = false;  // head 2
};
std::optional<KeptValues> parse_kept_values(std::string_view text);
// The newest slot of a co-op folder read and its values kept in kOwnValuesFile (written whole). False when there is no
// slot to read (the file, if any, is left as it is), not a co-op folder, or it could not be written. The slot's extras
// are kept (head 2) only when the file it replaces had head 2; else only its item values (head 1): they may be the
// host's (row 519 3.5).
bool keep_own_values(const std::filesystem::path& coop_dir);
// The values kept in a co-op folder, or nothing (none kept yet: the guest's first join).
std::optional<std::vector<OwnValue>> kept_own_values(const std::filesystem::path& coop_dir);
// The same with its head (trusted: head 2).
std::optional<KeptValues> kept_values(const std::filesystem::path& coop_dir);

}  // namespace coop::host::save
