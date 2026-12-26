#include "coop/host/save_transfer.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstring>
#include <ctime>
#include <fstream>
#include <iterator>
#include <mutex>
#include <system_error>
#include <utility>

#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

#include "coop/host/flags.hpp"
#include "coop/host/game_items.hpp"

namespace coop::host::save {

namespace fs = std::filesystem;
namespace proto = coop::protocol;

namespace {

constexpr std::string_view kMagic = "OOTSAVE1";

void put_u32(std::vector<std::uint8_t>& out, std::uint32_t v) {
  for (int i = 0; i < 4; ++i) out.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
}

std::uint32_t get_u32(std::span<const std::uint8_t> b, std::size_t at) {
  std::uint32_t v = 0;
  for (int i = 0; i < 4; ++i) v |= static_cast<std::uint32_t>(b[at + i]) << (8 * i);
  return v;
}

std::optional<std::vector<std::uint8_t>> read_file(const fs::path& path) {
  std::ifstream in(path, std::ios::binary);
  if (!in) return std::nullopt;
  std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  if (in.bad()) return std::nullopt;
  return bytes;
}

// Written to a .tmp beside it, then renamed over: a game that reads the file
// meanwhile sees the old one or the new one, never half of one.
bool write_file(const fs::path& path, std::span<const std::uint8_t> bytes) {
  fs::path tmp = path;
  tmp += ".tmp";
  {
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    out.close();   // (a full disk shows only here for the bytes still buffered: never a cut file renamed over a good one)
    if (!out) {
      std::error_code rec;
      fs::remove(tmp, rec);
      return false;
    }
  }
  std::error_code ec;
  fs::rename(tmp, path, ec);
  if (ec) {
    fs::remove(tmp, ec);
    return false;
  }
  return true;
}

bool slot_name(const std::string& name) {
  return name.size() == 7 && name.rfind("slot_", 0) == 0 && name[5] >= '0' && name[5] <= '9' &&
         name[6] >= '0' && name[6] <= '9';
}

}  // namespace

bool slot_file(std::string_view name) {
  return std::find(std::begin(kSlotFiles), std::end(kSlotFiles), name) != std::end(kSlotFiles);
}

std::vector<std::uint8_t> pack(const SaveSlot& slot) {
  std::vector<std::uint8_t> out(kMagic.begin(), kMagic.end());
  out.push_back(static_cast<std::uint8_t>(slot.files.size()));
  for (const auto& f : slot.files) {
    out.push_back(static_cast<std::uint8_t>(f.name.size()));
    out.insert(out.end(), f.name.begin(), f.name.end());
    put_u32(out, static_cast<std::uint32_t>(f.bytes.size()));
    out.insert(out.end(), f.bytes.begin(), f.bytes.end());
  }
  if (!unpack(out)) return {};
  return out;
}

std::optional<SaveSlot> unpack(std::span<const std::uint8_t> bytes) {
  if (bytes.size() > proto::kMaxSaveBytes || bytes.size() < kMagic.size() + 1) return std::nullopt;
  if (std::memcmp(bytes.data(), kMagic.data(), kMagic.size()) != 0) return std::nullopt;
  std::size_t at = kMagic.size();
  const std::size_t count = bytes[at++];
  if (count == 0 || count > std::size(kSlotFiles)) return std::nullopt;
  SaveSlot slot;
  for (std::size_t i = 0; i < count; ++i) {
    if (at + 1 > bytes.size()) return std::nullopt;
    const std::size_t name_size = bytes[at++];
    if (at + name_size + 4 > bytes.size()) return std::nullopt;
    std::string name(reinterpret_cast<const char*>(bytes.data() + at), name_size);
    at += name_size;
    if (!slot_file(name)) return std::nullopt;
    for (const auto& f : slot.files) {
      if (f.name == name) return std::nullopt;
    }
    const std::size_t size = get_u32(bytes, at);
    at += 4;
    if (size > bytes.size() - at) return std::nullopt;
    slot.files.push_back({std::move(name), {bytes.begin() + static_cast<std::ptrdiff_t>(at),
                                            bytes.begin() + static_cast<std::ptrdiff_t>(at + size)}});
    at += size;
  }
  if (at != bytes.size()) return std::nullopt;
  const bool progress = std::any_of(slot.files.begin(), slot.files.end(),
                                    [](const SaveFile& f) { return f.name == kSlotFiles[0]; });
  if (!progress) return std::nullopt;
  return slot;
}

std::vector<std::uint8_t> pack_no_save() {
  std::vector<std::uint8_t> out(kMagic.begin(), kMagic.end());
  out.push_back(0);
  return out;
}

bool is_no_save(std::span<const std::uint8_t> bytes) {
  return bytes.size() == kMagic.size() + 1 && std::memcmp(bytes.data(), kMagic.data(), kMagic.size()) == 0 &&
         bytes[kMagic.size()] == 0;
}

std::uint32_t crc32(std::span<const std::uint8_t> bytes) {
  static const auto table = [] {
    std::array<std::uint32_t, 256> t{};
    for (std::uint32_t i = 0; i < 256; ++i) {
      std::uint32_t c = i;
      for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
      t[i] = c;
    }
    return t;
  }();
  std::uint32_t c = 0xFFFFFFFFu;
  for (const std::uint8_t b : bytes) c = table[(c ^ b) & 0xFF] ^ (c >> 8);
  return c ^ 0xFFFFFFFFu;
}

std::vector<proto::SavePart> split(std::span<const std::uint8_t> packed, std::uint32_t transfer_id,
                                   proto::SaveReason reason, std::uint8_t to_player) {
  const auto total = static_cast<std::uint32_t>(packed.size());
  const std::uint16_t count = proto::save_part_count(packed.size() > proto::kMaxSaveBytes ? 0 : total);
  std::vector<proto::SavePart> parts;
  if (count == 0) return parts;
  const std::uint32_t crc = crc32(packed);
  for (std::uint16_t i = 0; i < count; ++i) {
    proto::SavePart p;
    p.to_player = to_player;
    p.transfer_id = transfer_id;
    p.reason = reason;
    p.total_size = total;
    p.crc32 = crc;
    p.index = i;
    p.count = count;
    const std::size_t at = static_cast<std::size_t>(i) * proto::kMaxSavePart;
    const std::size_t size = proto::save_part_size(total, i);
    p.data.assign(packed.begin() + static_cast<std::ptrdiff_t>(at),
                  packed.begin() + static_cast<std::ptrdiff_t>(at + size));
    parts.push_back(std::move(p));
  }
  return parts;
}

Assembler::Result Assembler::add(const proto::SavePart& part, std::uint8_t sender) {
  if (sender == 0 || part.player_number != sender) return Result::refused;
  const std::uint16_t count = proto::save_part_count(part.total_size);
  if (count == 0 || part.count != count || part.index >= count ||
      part.data.size() != proto::save_part_size(part.total_size, part.index)) {
    return Result::refused;
  }
  if (!started_ || part.transfer_id != id_ || part.player_number != from_) {
    started_ = true;
    id_ = part.transfer_id;
    from_ = part.player_number;
    reason_ = part.reason;
    total_ = part.total_size;
    crc_ = part.crc32;
    bytes_.assign(total_, 0);
    have_.assign(count, false);
    have_count_ = 0;
  } else if (part.total_size != total_ || part.crc32 != crc_ || part.reason != reason_) {
    return Result::refused;
  }
  if (!have_[part.index]) {
    std::copy(part.data.begin(), part.data.end(),
              bytes_.begin() + static_cast<std::ptrdiff_t>(part.index * proto::kMaxSavePart));
    have_[part.index] = true;
    ++have_count_;
  } else if (have_count_ < have_.size()) {
    return Result::partial;  // the same part again
  } else {
    return Result::refused;  // the transfer is already done
  }
  if (have_count_ < have_.size()) return Result::partial;
  if (crc32(bytes_) != crc_) {
    started_ = false;
    bytes_.clear();
    have_.clear();
    have_count_ = 0;
    return Result::bad_crc;
  }
  done_ = std::move(bytes_);
  bytes_.clear();
  return Result::complete;
}

std::vector<std::uint8_t> Assembler::take() { return std::exchange(done_, {}); }

std::vector<Planner::Send> Planner::due(std::optional<Time> newest, std::uint64_t now_us,
                                        std::optional<Time> slot_unknown_since) {
  std::vector<Send> out;
  if (!newest) {
    // No save on disk (a new game): each asker hears so now instead of waiting for nothing.
    for (const std::uint8_t p : asks_) out.push_back({p, proto::SaveReason::join, true});
    asks_.clear();
    fresh_owed_.clear();
    round_.reset();
    return out;
  }
  if (reload_ && (!loaded_at_ || *newest > *loaded_at_)) {
    reload_ = false;
    loaded_at_.reset();
    asks_.clear();  // everyone gets this one
    fresh_owed_.clear();
    round_.reset();   // (a save after the load is also after the ask)
    out.push_back({0, proto::SaveReason::host_load});
    return out;
  }
  // The slot played is not known and the game has not saved since: no guess goes out while the ask can still wait.
  // An open round stays open (its save, once written, answers it).
  if (guess_held(newest, slot_unknown_since, now_us)) return out;
  const bool guess = is_guess(newest, slot_unknown_since);   // (the wait is over: it goes, and is never "fresh")
  // A round: its asks wait for the save asked for, until the time limit (then the save on disk, as before).
  bool fresh = false;
  if (round_) {
    fresh = !guess && *newest > round_->since;
    const bool cooled = round_->cooled.has_value();
    if (!fresh && !guess && cooled) {   // (row 583: the save that started the game's cooldown, if it is that recent)
      fresh = *newest >= *round_->cooled - std::chrono::microseconds(kRecentSaveUs);
    }
    const std::uint64_t waited = now_us - round_->start_us;
    if (!fresh && round_waits(now_us)) return out;
    last_round_end_ = cooled          ? RoundEnd::cooled
                      : fresh         ? RoundEnd::saved
                      : round_->off   ? RoundEnd::off
                      : round_->will_save ? RoundEnd::cap
                                      : RoundEnd::limit;
    last_round_waited_us_ = waited;
    round_.reset();
  }
  // Asks are answered at once with the newest save on disk, also while the send after a load waits.
  for (const std::uint8_t p : asks_) {
    out.push_back({p, proto::SaveReason::join, false, !guess && (fresh || fresh_owed_.count(p) != 0), guess});
  }
  asks_.clear();
  fresh_owed_.clear();
  return out;
}

std::string GuestNotices::on_part(std::uint32_t transfer_id, std::size_t count) {
  if (count <= 1 || (started_ && transfer_id == transfer_)) return {};
  started_ = true;
  transfer_ = transfer_id;
  loading_ = true;
  said_early_ = false;
  return std::string(kLoading);
}

std::string GuestNotices::on_ready(bool in_game) {
  loading_ = false;
  over_ = true;
  return std::string(in_game ? kSuccessPlaying : kSuccessTitle);
}

std::string GuestNotices::on_wait(std::uint64_t now_us) {
  if (!asked_ || said_wait_ || started_ || over_ || now_us - first_ask_us_ < kWaitingUs) return {};
  said_wait_ = true;
  return std::string(kWaiting);
}

std::string GuestNotices::on_in_game(bool in_game) {
  const bool came_in = in_game && !was_in_game_;
  was_in_game_ = in_game;
  if (!came_in || !loading_ || said_early_) return {};
  said_early_ = true;
  return std::string(kTooEarly);
}

std::string GuestNotices::on_gave_up() {
  loading_ = false;
  over_ = true;
  return std::string(kGaveUp);
}

namespace {
// An ask is due again (reask_due), the kGuestMaxAsks cap left out.
bool ask_again(const GuestSession& s, std::uint64_t now_us) {
  if (!s.asked || s.ready || s.no_save || s.unwritten) return false;
  if (now_us - s.asked_us < kGuestReaskUs) return false;
  const auto& a = s.assembler;
  if (a.received() == 0 && (s.last_part_us <= s.asked_us || s.dropped)) return true;  // (nothing at all came, or
                                                                                      //  it was dropped)
  // Parts came: only a transfer that stopped part way (a part lost), quiet for kGuestReaskUs.
  return a.received() != 0 && a.received() < a.count() && now_us - s.last_part_us >= kGuestReaskUs;
}
}  // namespace

bool reask_due(const GuestSession& s, std::uint64_t now_us) {
  return s.asks < kGuestMaxAsks && ask_again(s, now_us);
}

void note_part(GuestSession& s, std::uint32_t transfer_id, std::uint64_t now_us) {
  if (s.last_part_us == 0 || transfer_id != s.transfer) s.gave_up = false;
  s.transfer = transfer_id;
  s.last_part_us = now_us;
  s.said_stuck = false;
  s.dropped = false;   // (judged after this: note_dropped)
}

void note_dropped(GuestSession& s) { s.dropped = s.assembler.received() == 0; }

void note_write_failed(GuestSession& s) {
  s.unwritten.reset();
  s.ready = false;
  s.gave_up = true;   // stops give_up_due and "coming"; a new transfer (note_part) clears it
}

bool save_coming(const GuestSession& s, std::uint64_t now_us, std::uint64_t stuck_us) {
  const auto& a = s.assembler;
  return s.unwritten.has_value() || (a.received() != 0 && a.received() < a.count() && now_us - s.last_part_us < stuck_us) ||
         (s.asked && !s.ready && !s.no_save && !s.gave_up);
}

bool give_up_due(const GuestSession& s, std::uint64_t now_us) {
  return !s.gave_up && s.asks >= kGuestMaxAsks && ask_again(s, now_us);
}

std::optional<fs::path> newest_slot(const fs::path& game_dir) {
  std::error_code ec;
  std::optional<fs::path> best;
  fs::file_time_type best_time{};
  for (fs::directory_iterator it(game_dir, ec), end; !ec && it != end; it.increment(ec)) {
    if (!it->is_directory(ec) || !slot_name(it->path().filename().string())) continue;
    const auto progress = it->path() / std::string(kSlotFiles[0]);
    std::error_code tec;
    const auto t = fs::last_write_time(progress, tec);
    if (tec) continue;
    if (!best || t > best_time) {
      best = it->path();
      best_time = t;
    }
  }
  return best;
}

ResyncCheck resync_check(bool connected_guest, bool can_switch, bool coming) {
  // (row 620: a game whose folder cannot switch never decides a session (g_live stays off), so it is not a live
  // guest either: the true answer is that its folder cannot switch, said first)
  if (!can_switch) return ResyncCheck::no_switch;
  if (!connected_guest) return ResyncCheck::not_guest;
  if (coming) return ResyncCheck::coming;
  return ResyncCheck::go;
}

bool title_resync_due(const TitleResync& t) {
  return t.title_came && t.connected_guest && t.played_in_session && t.on && t.can_switch && t.plays_hosts_save &&
         !t.ask_waiting;
}

std::optional<fs::path> slot_to_send(const fs::path& game_dir, const std::optional<fs::path>& played,
                                     bool* played_used) {
  if (played_used) *played_used = false;
  if (played) {
    std::error_code ec;
    const fs::path p = played->lexically_normal();
    const bool ours = p.parent_path().lexically_normal() == game_dir.lexically_normal() &&
                      slot_name(p.filename().string()) &&
                      fs::is_regular_file(p / std::string(kSlotFiles[0]), ec);
    if (ours) {
      if (played_used) *played_used = true;
      return p;
    }
  }
  return newest_slot(game_dir);
}

std::optional<fs::file_time_type> newest_write(const fs::path& game_dir) {
  const auto slot = newest_slot(game_dir);
  if (!slot) return std::nullopt;
  std::error_code ec;
  const auto t = fs::last_write_time(*slot / std::string(kSlotFiles[0]), ec);
  if (ec) return std::nullopt;
  return t;
}

std::optional<fs::file_time_type> slot_unknown_since(std::optional<fs::file_time_type> since, const PlayedSlot& played,
                                                     bool nothing, bool in_game, bool loaded, fs::file_time_type now) {
  if (nothing || (played.slot() && played.source() != PlayedSlot::Source::write)) return std::nullopt;
  if (!played.slot() && in_game && (!since || loaded)) return now;
  return since;
}

std::optional<NewerSlot> newer_slot_of_play(const fs::path& played, const std::map<std::string, std::string>& ids) {
  const auto id = ids.find(played.filename().string());
  if (id == ids.end() || id->second.empty()) return std::nullopt;
  std::error_code ec;
  const auto played_time = fs::last_write_time(played / std::string(kSlotFiles[0]), ec);
  if (ec) return std::nullopt;
  std::optional<fs::path> best;
  auto best_time = played_time;
  for (const auto& [name, other] : ids) {
    if (other != id->second || !slot_name(name)) continue;
    const fs::path slot = played.parent_path() / name;
    std::error_code tec;
    const auto t = fs::last_write_time(slot / std::string(kSlotFiles[0]), tec);
    if (tec || t <= best_time) continue;
    best = slot;
    best_time = t;
  }
  if (!best) return std::nullopt;
  return NewerSlot{*best, std::chrono::duration_cast<std::chrono::seconds>(best_time - played_time)};
}

namespace {
// A time between two saves in a chat line's words.
std::string span_words(std::chrono::seconds after) {
  const long long minutes = std::chrono::duration_cast<std::chrono::minutes>(after).count();
  const auto count = [](long long n, const char* unit) {
    return std::to_string(n) + " " + unit + (n == 1 ? "" : "s");
  };
  return minutes < 1         ? std::string("less than a minute")
         : minutes < 60      ? count(minutes, "minute")
         : minutes < 48 * 60 ? count(minutes / 60, "hour")
                             : count(minutes / (24 * 60), "day");
}
}  // namespace

std::string newer_save_line(const NewerSlot& newer) {
  const std::string name = newer.slot.filename().string();
  const int number = slot_name(name) ? (name[5] - '0') * 10 + (name[6] - '0') : 0;
  return "A newer save of this game is in slot " + std::to_string(number) + " (saved " + span_words(newer.after) +
         " after this one). The group follows the one you loaded.";
}

std::optional<SaveSlot> read_slot(const fs::path& slot_dir) {
  SaveSlot slot;
  for (const std::string_view name : kSlotFiles) {
    const fs::path path = slot_dir / std::string(name);
    std::error_code ec;
    if (!fs::is_regular_file(path, ec)) {
      if (name == kSlotFiles[0]) return std::nullopt;
      continue;
    }
    auto bytes = read_file(path);
    if (!bytes) return std::nullopt;
    slot.files.push_back({std::string(name), std::move(*bytes)});
  }
  return slot;
}

bool is_coop_dir(const fs::path& dir) {
  fs::path p = dir;
  if (!p.has_filename()) p = p.parent_path();  // a trailing separator
  const std::string name = p.filename().string();
  return name.size() > kCoopSuffix.size() &&
         name.compare(name.size() - kCoopSuffix.size(), kCoopSuffix.size(), kCoopSuffix) == 0;
}

fs::path coop_dir_of(const fs::path& own_dir) {
  fs::path p = own_dir;
  if (!p.has_filename()) p = p.parent_path();
  if (is_coop_dir(p)) return p;
  p += std::string(kCoopSuffix);
  return p;
}

fs::path longshot_path(std::string_view text) {
  std::string s(text);
#ifndef _WIN32
  std::replace(s.begin(), s.end(), '\\', '/');
#endif
  return fs::path(s);
}

fs::path own_dir_of(const fs::path& coop_dir) {
  fs::path p = coop_dir;
  if (!p.has_filename()) p = p.parent_path();
  const std::string name = p.filename().string();
  if (is_trial_dir(p)) return p.parent_path() / name.substr(0, name.size() - kTrialSuffix.size());
  if (!is_coop_dir(p)) return p;
  return p.parent_path() / name.substr(0, name.size() - kCoopSuffix.size());
}

bool is_trial_dir(const fs::path& dir) {
  fs::path p = dir;
  if (!p.has_filename()) p = p.parent_path();
  const std::string name = p.filename().string();
  return name.size() > kTrialSuffix.size() &&
         name.compare(name.size() - kTrialSuffix.size(), kTrialSuffix.size(), kTrialSuffix) == 0;
}

fs::path trial_dir_of(const fs::path& dir) {
  fs::path p = own_dir_of(dir);
  if (is_trial_dir(p)) return p;
  p += std::string(kTrialSuffix);
  return p;
}

namespace {
// One file's bytes, without its permissions (fs::copy_file sets the copy's mode, which exFAT, NTFS and FUSE drives
// refuse with EPERM: row 433). The error names the file.
bool copy_file_bytes(const fs::path& from, const fs::path& to, std::string& why, std::error_code& code) {
  errno = 0;
  std::ifstream in(from, std::ios::binary);
  if (!in) {
    code = std::error_code(errno != 0 ? errno : EIO, std::generic_category());
    why = "could not read " + from.string() + ": " + code.message();
    return false;
  }
  errno = 0;
  std::ofstream out(to, std::ios::binary | std::ios::trunc);
  // (an empty file inserts nothing, which sets failbit: only a file with bytes is inserted)
  if (out && in.peek() != std::ifstream::traits_type::eof()) out << in.rdbuf();
  if (out) out.flush();
  if (!out || in.bad()) {
    code = std::error_code(errno != 0 ? errno : EIO, std::generic_category());
    why = "could not write " + to.string() + ": " + code.message();
    return false;
  }
  return true;
}

// `from`'s folders and files into the new folder `to` (made here). A link to a file or folder is copied as what it
// points to; a link to nothing and special files (sockets, pipes, devices) are left out: a save folder has none.
bool copy_tree(const fs::path& from, const fs::path& to, std::string& why, std::error_code& code) {
  fs::create_directory(to, code);
  if (code) {
    why = "could not make " + to.string() + ": " + code.message();
    return false;
  }
  for (fs::directory_iterator it(from, code), end; !code && it != end; it.increment(code)) {
    const fs::path src = it->path();
    const fs::path dst = to / src.filename();
    std::error_code sec;
    const fs::file_status st = fs::status(src, sec);   // (a link: what it points to)
    if (fs::is_directory(st) && fs::is_symlink(fs::symlink_status(src, sec))) continue;   // (a folder link could loop)
    if (fs::is_directory(st)) {
      if (!copy_tree(src, dst, why, code)) return false;
    } else if (fs::is_regular_file(st)) {
      if (!copy_file_bytes(src, dst, why, code)) return false;
    }
  }
  if (code) {
    why = "could not list " + from.string() + ": " + code.message();
    return false;
  }
  return true;
}
}  // namespace

bool copy_dir_whole(const fs::path& from, const fs::path& to, std::string* error, std::error_code* code) {
  std::error_code ec;
  auto fail = [error, code, &ec](const std::string& why) {
    if (error != nullptr) *error = why;
    if (code != nullptr) *code = ec;
    return false;
  };
  if (fs::exists(to, ec)) return fail("already there: " + to.string());
  ec.clear();
  const fs::file_status st = fs::status(from, ec);
  if (ec && st.type() != fs::file_type::not_found) return fail("could not look at " + from.string() + ": " + ec.message());
  ec.clear();
  fs::path part = to;
  part += ".part";
  fs::remove_all(part, ec);  // an earlier try's
  if (ec) return fail("could not remove an earlier copy " + part.string() + ": " + ec.message());
  if (!fs::exists(st)) {
    // A player who never saved solo (row 433): the multiplayer saves start empty, as the solo ones did. Only inside
    // a save root that is there: a wrong path (row 433's own kind of bug) must not become an empty set that sticks.
    std::error_code pec;
    if (!fs::is_directory(from.parent_path(), pec)) {
      ec = std::make_error_code(std::errc::no_such_file_or_directory);
      return fail("no solo saves at " + from.string() + " (its folder " + from.parent_path().string() + " is not there)");
    }
    fs::create_directories(to, ec);
    if (ec) return fail("could not make " + to.string() + ": " + ec.message());
    return true;
  }
  if (!fs::is_directory(st)) {
    ec = std::make_error_code(std::errc::not_a_directory);
    return fail("not a folder: " + from.string());
  }
  std::string why;
  if (copy_tree(from, part, why, ec)) {
    fs::rename(part, to, ec);
    if (ec) why = "could not rename " + part.string() + " to " + to.string() + ": " + ec.message();
  }
  if (ec) {
    std::error_code rec;
    fs::remove_all(part, rec);
    return fail(why);
  }
  return true;
}

namespace {

std::mutex g_extras_mutex;
std::vector<std::uint32_t> g_extras;  // (g_extras_mutex) set_extra_own_values

// An extra value's place: an inline Int/Enum/UInt, else a Bool.
std::optional<SaveValueAt> extra_value_at(std::span<const std::uint8_t> progress, std::uint32_t hash) {
  if (auto at = save_value_at(progress, hash)) return at;
  return save_value_at(progress, hash, kSaveTypeBool);
}

bool is_extra(std::span<const std::uint32_t> extras, std::uint32_t hash) {
  return std::find(extras.begin(), extras.end(), hash) != extras.end();
}

// The item values only (no extra hash among them).
std::vector<OwnValue> item_values(std::span<const OwnValue> own, std::span<const std::uint32_t> extras) {
  std::vector<OwnValue> out;
  for (const auto& v : own) {
    if (!is_extra(extras, v.hash)) out.push_back(v);
  }
  return out;
}

// The extras a progress.sav holds inline, in `extras` order.
std::vector<OwnValue> read_extra_values(std::span<const std::uint8_t> progress, std::span<const std::uint32_t> extras) {
  std::vector<OwnValue> out;
  for (const auto hash : extras) {
    if (const auto at = extra_value_at(progress, hash)) out.push_back({hash, get_u32(progress, at->offset)});
  }
  return out;
}

}  // namespace

namespace {

// One slot folder written whole: into <dir>.part, then in place. slot_NN is the old slot or the new one, never half of
// one. The old one is moved to slot_NN.old first and put back if the new one cannot go in (a file the game holds open
// on Windows). False when it could not be written (the old slot is then still there).
bool write_slot_whole(const fs::path& dir, const SaveSlot& slot) {
  fs::path part = dir;
  part += ".part";
  std::error_code dec;
  fs::remove_all(part, dec);
  dec.clear();
  fs::create_directories(part, dec);
  bool ok = !dec;
  for (const auto& f : slot.files) {
    if (!ok) break;
    ok = slot_file(f.name) && write_file(part / f.name, f.bytes);
  }
  fs::path old = dir;
  old += ".old";
  const bool had_old = ok && fs::exists(dir, dec);
  if (ok && had_old) {
    fs::remove_all(old, dec);
    dec.clear();
    fs::rename(dir, old, dec);
    ok = !dec;
  }
  if (ok) {
    fs::rename(part, dir, dec);
    ok = !dec;
    if (!ok && had_old) {
      std::error_code bec;
      fs::rename(old, dir, bec);
    }
  }
  std::error_code rec;
  fs::remove_all(part, rec);
  if (ok && had_old) fs::remove_all(old, rec);
  return ok;
}

// The player's own settings (option.sav, account.sav) copied into 'to' when it has none, so the game does not start
// as on a new console.
void copy_settings(const fs::path& to_dir, const fs::path& own_dir) {
  std::error_code ec;
  for (const char* name : {"option.sav", "account.sav"}) {
    const fs::path to = to_dir / name;
    if (fs::exists(to, ec)) continue;
    const fs::path from = own_dir / name;
    if (fs::is_regular_file(from, ec)) fs::copy_file(from, to, ec);
  }
}

// Row 519 (3.5): Character Select's saved values (the pick, its options) are each player's own too. From `trusted`
// when it vouches for them; else (a first join here, or a slot from before that fix, which holds the host's) from our
// own solo save; neither has the pick: Link (0), never the host's pick.
std::vector<OwnValue> own_extras(const std::vector<OwnValue>* trusted, const fs::path& own_dir,
                                 std::span<const std::uint32_t> extras) {
  std::vector<OwnValue> mine;
  if (trusted != nullptr) {
    for (const auto& v : *trusted) {
      if (is_extra(extras, v.hash)) mine.push_back(v);
    }
  } else if (const auto solo = newest_slot(own_dir)) {
    if (const auto bytes = read_file(*solo / std::string(kSlotFiles[0]))) mine = read_extra_values(*bytes, extras);
  }
  static const std::uint32_t pick = flag_hash("CharacterMenu_SelectedCharacter");
  const bool has_pick = std::any_of(mine.begin(), mine.end(), [](const OwnValue& v) { return v.hash == pick; });
  if (is_extra(extras, pick) && !has_pick) mine.push_back({pick, 0});
  return mine;
}

// A player's own values (`record`; none: a first join's) and extras put into a progress.sav. How many were written.
int put_player_values(std::vector<std::uint8_t>& progress, const OwnRecord* record, const fs::path& own_dir, int* filled) {
  std::vector<OwnValue> own = record != nullptr ? rejoin_values(progress, *record, filled) : first_join_values(progress);
  if (const auto extras = extra_own_values(); !extras.empty()) {
    own = item_values(own, extras);
    const auto mine = own_extras(record != nullptr && record->trusted ? &record->values : nullptr, own_dir, extras);
    own.insert(own.end(), mine.begin(), mine.end());
  }
  return put_own_values(progress, own);
}

// The guards both write_coop_save forms share: a co-op folder that is not the player's own, a slot with files.
std::optional<WriteResult> refuse_write(const fs::path& coop_dir, const SaveSlot& host_slot, const fs::path& own_dir) {
  if (!is_coop_dir(coop_dir) || is_coop_dir(own_dir) || host_slot.files.empty()) return WriteResult::not_coop;
  std::error_code ec;
  if (fs::equivalent(coop_dir, own_dir, ec)) return WriteResult::not_coop;
  fs::create_directories(coop_dir, ec);
  if (ec) return WriteResult::failed;
  return std::nullopt;
}

// The player's settings copied in, then `slot` written to slot_00 and every slot_NN of both folders.
WriteResult write_slots(const fs::path& coop_dir, const SaveSlot& slot, const fs::path& own_dir) {
  std::error_code ec;
  // The player's own settings, so the game does not start as on a new console.
  copy_settings(coop_dir, own_dir);
  std::set<std::string> names{"slot_00"};
  for (const fs::path& from : {coop_dir, own_dir}) {
    std::error_code iec;
    for (fs::directory_iterator it(from, iec), end; !iec && it != end; it.increment(iec)) {
      const std::string name = it->path().filename().string();
      std::error_code dec;
      if (slot_name(name) && it->is_directory(dec)) names.insert(name);
    }
  }
  for (const auto& name : names) {
    if (!write_slot_whole(coop_dir / name, slot)) return WriteResult::failed;
  }
  return WriteResult::written;
}


}  // namespace

WriteResult write_coop_save(const fs::path& coop_dir, const SaveSlot& host_slot, const fs::path& own_dir,
                            const OwnSource& source, OwnApplied* applied,
                            const std::function<void(std::vector<std::uint8_t>&)>& fix) {
  if (applied != nullptr) *applied = OwnApplied{};
  if (const auto refused = refuse_write(coop_dir, host_slot, own_dir)) return *refused;
  // design-join-host-items-0143: this game's record (what he left with); else, once per co-op folder, what an older
  // version kept; else a first join: the host's values, full life and magic.
  // (adoption is settled at the first such write in a co-op folder, whatever it finds: a later game never takes the
  // slot this write leaves, the host's save, for an older version's kept values)
  auto record = adopt_own_values(coop_dir, source);
  const bool adopted = record.has_value();
  if (!record) record = load_own_record(source.records_dir, source.game_id);
  SaveSlot slot = host_slot;
  OwnApplied done;
  done.adopted = adopted;
  for (auto& f : slot.files) {
    if (f.name != kSlotFiles[0]) continue;
    int filled = 0;
    done.values = put_player_values(f.bytes, record ? &*record : nullptr, own_dir, &filled);
    done.kept = record ? done.values : -1;
    done.filled = record ? filled : 0;
    // Rows 239-241: the save put right (a pick with no model here -> Link) after our own values are in (3.5(3)).
    if (fix) fix(f.bytes);
  }
  const WriteResult r = write_slots(coop_dir, slot, own_dir);
  if (applied != nullptr && r == WriteResult::written) *applied = done;
  return r;
}

WriteResult write_trial_save(const fs::path& trial_dir, const SaveSlot& slot, const fs::path& own_dir) {
  if (!is_trial_dir(trial_dir) || is_trial_dir(own_dir) || is_coop_dir(own_dir) || slot.files.empty() ||
      slot.files.front().name != kSlotFiles[0]) {
    return WriteResult::not_coop;
  }
  std::error_code ec;
  if (fs::equivalent(trial_dir, own_dir, ec)) return WriteResult::not_coop;
  ec.clear();
  fs::create_directories(trial_dir, ec);
  if (ec) return WriteResult::failed;
  // Exactly one slot: every slot_NN folder (and a .part / .old left by a failed write) goes first.
  std::vector<fs::path> gone;
  for (fs::directory_iterator it(trial_dir, ec), end; !ec && it != end; it.increment(ec)) {
    std::string name = it->path().filename().string();
    for (const std::string_view tail : {".part", ".old"}) {
      if (name.size() > tail.size() && name.ends_with(tail)) name.resize(name.size() - tail.size());
    }
    std::error_code dec;
    if (slot_name(name) && it->is_directory(dec)) gone.push_back(it->path());
  }
  for (const auto& d : gone) {
    std::error_code rec;
    fs::remove_all(d, rec);
    if (rec) return WriteResult::failed;
  }
  copy_settings(trial_dir, own_dir);
  return write_slot_whole(trial_dir / "slot_00", slot) ? WriteResult::written : WriteResult::failed;
}

int clear_coop_slots(const fs::path& coop_dir) {
  if (!is_coop_dir(coop_dir)) return -1;
  std::error_code ec;
  if (!fs::is_directory(coop_dir, ec)) return 0;
  // (row 249: an older version's values outlive its slots until they are adopted once as a game's record,
  // design-join-host-items-0143; after that the record is kept by the live game and the slots are never read for it)
  if (!fs::exists(coop_dir / std::string(kOwnValuesAdopted), ec)) keep_own_values(coop_dir);
  ec.clear();
  std::vector<fs::path> gone;
  for (fs::directory_iterator it(coop_dir, ec), end; !ec && it != end; it.increment(ec)) {
    if (slot_name(it->path().filename().string()) && it->is_directory(ec)) gone.push_back(it->path());
  }
  int n = 0;
  for (const auto& d : gone) {
    std::error_code rec;
    fs::remove_all(d, rec);
    if (!rec) ++n;
  }
  drop_group_tag(coop_dir);
  return n;
}

PendingStep pending_step(bool slot_in, bool title_up, bool in_game) {
  return slot_in && title_up && !in_game ? PendingStep::go : PendingStep::keep;
}

bool old_coop_first(bool pending, bool title_up, bool in_game, bool on_pending_dir) {
  return pending && title_up && !in_game && on_pending_dir;
}

bool host_save_awaited(const AwaitedSave& a) {
  return a.pending && !a.suspended && a.live && !a.in_game && !a.save_in && !a.no_save;
}

bool decide_again(bool decided, bool over, bool in_game) {
  return decided && over && !in_game;
}

FolderChoice folder_choice(std::optional<bool> env, bool can_switch, bool connected, bool is_host, bool in_game) {
  if (!can_switch) return env && *env ? FolderChoice::coop : FolderChoice::own;
  if (!connected) return FolderChoice::wait;
  if (is_host) return FolderChoice::own;
  return in_game ? FolderChoice::coop_later : FolderChoice::coop;
}

bool rejoined_in_game(bool decided, bool ended, bool connected, bool in_game) {
  return decided && ended && connected && in_game;
}

bool role_changed(bool decided, bool connected, bool decided_as_host, bool is_host) {
  return decided && connected && decided_as_host != is_host;
}

bool home_due(bool on_coop_dir, bool title_menu, bool in_game, bool held, bool on_trial_dir, bool trial_held) {
  const bool away = (on_coop_dir && !held) || (on_trial_dir && !trial_held);
  return away && title_menu && !in_game;
}

bool keeps_group_save(bool on_coop_dir, bool others_in) {
  return on_coop_dir && others_in;
}

std::optional<SaveValueAt> save_value_at(std::span<const std::uint8_t> progress, std::uint32_t hash,
                                         std::optional<std::uint32_t> type) {
  constexpr std::uint32_t kSaveMagic = 0x01020304;
  constexpr std::size_t kTable = 0x20;
  constexpr std::uint32_t kEnd = 0x20;
  if (hash == 0 || progress.size() < kTable || get_u32(progress, 0) != kSaveMagic) return std::nullopt;
  const std::size_t pool = get_u32(progress, 8);
  if (pool < kTable || pool > progress.size()) return std::nullopt;
  std::optional<std::uint32_t> kind;
  for (std::size_t at = kTable; at + 8 <= pool; at += 8) {
    const std::uint32_t first = get_u32(progress, at), second = get_u32(progress, at + 4);
    if (first == 0) {
      if (second != (kind ? *kind + 1 : 0) || second == kEnd) return std::nullopt;
      kind = second;
    } else if (!kind) {
      return std::nullopt;
    } else if (first == hash) {
      // (a Bool only when asked for by type: a value's lookup never takes a flag with the same hash)
      const bool inline_type = *kind == kSaveTypeInt || *kind == kSaveTypeEnum || *kind == kSaveTypeUInt ||
                               (type && *kind == kSaveTypeBool);
      if (inline_type && (!type || *type == *kind)) return SaveValueAt{at + 4, *kind};
    }
  }
  return std::nullopt;
}

namespace {

bool per_player_value(const ItemFlag& f) {
  return f.rule == ItemRule::per_player && (f.kind == proto::FlagKind::int32 || f.kind == proto::FlagKind::uint32);
}

constexpr std::string_view kOwnValuesHead = "coop-own-values 1";
// Row 519 (3.5): "the extras in this file, and in the co-op slot after it, are this player's" (a write_coop_save that
// put our own extras wrote it). A head-1 file (every file before this fix, or one an older build rewrote) never vouches
// for the slot's extras: they may be the host's.
constexpr std::string_view kOwnValuesHead2 = "coop-own-values 2";


}  // namespace

void set_extra_own_values(std::vector<std::uint32_t> hashes) {
  std::vector<std::uint32_t> out;
  for (const auto h : hashes) {
    if (h == 0 || find_item(h) != nullptr || is_extra(out, h)) continue;  // (an item value is row 249's already)
    out.push_back(h);
  }
  std::lock_guard lock(g_extras_mutex);
  g_extras = std::move(out);
}

std::vector<std::uint32_t> extra_own_values() {
  std::lock_guard lock(g_extras_mutex);
  return g_extras;
}

std::vector<OwnValue> read_own_values(std::span<const std::uint8_t> progress) {
  std::vector<OwnValue> out;
  for (const auto& f : item_flags()) {
    if (!per_player_value(f)) continue;
    if (const auto at = save_value_at(progress, f.hash)) out.push_back({f.hash, get_u32(progress, at->offset)});
  }
  const auto extras = extra_own_values();
  for (const auto& v : read_extra_values(progress, extras)) out.push_back(v);
  return out;
}

namespace {

// What a per-player value may be in a save (review-01111-c): never more than that save's own capacity for it (its
// wallet, bags, quiver, magic and hearts: shared by max, so the host's save has the group's), and a bottle's content
// only in a bottle that save has. Capacities are the Int struct 0xf80f8077's members (game_items.cpp kCap*).
struct OwnLimit {
  std::uint32_t value;
  std::uint32_t cap;       // an Int whose value is the most `value` may be (0: none of it)
  std::uint32_t needs;     // a Bool that must be true for `value` to be written
};
const std::vector<OwnLimit>& own_limits() {
  static const std::vector<OwnLimit> limits = [] {
    const auto h = [](const char* name) { return flag_hash(name); };
    const auto bottle = [&](const char* b) {
      const std::string base = std::string("PlayerStatus.AssignableItem.BottleInfo.") + b;
      return OwnLimit{h((base + ".BottleItem").c_str()), 0, h((base + ".IsValid").c_str())};
    };
    return std::vector<OwnLimit>{
        {h("PlayerStatus.CurrentRupee"), 0xe0010a50, 0},             // 0xf80f8077.Rupee (the wallet)
        {h("PouchData.Item_Bomb.StockNum"), 0xe753508b, 0},          // .Bomb (the bomb bag)
        {h("PouchData.Item_Arrow_Normal.StockNum"), 0x418db791, 0},  // .Arrow (the quiver)
        {h("PouchData.Item_DekuSeed.StockNum"), 0xae8cc742, 0},      // .DekuSeed (the bullet bag)
        {h("PouchData.Item_DekuStick.StockNum"), 0x457616b0, 0},     // .DekuStick
        {h("PouchData.Item_DekuNut.StockNum"), 0x735b00f7, 0},       // .DekuNut
        {h("PlayerStatus.MP"), h("PlayerStatus.MPMax"), 0},
        {h("PlayerStatus.Life"), h("PlayerStatus.MaxLife"), 0},
        bottle("BottleA"), bottle("BottleB"), bottle("BottleC"), bottle("BottleD"), bottle("BottleE"),
    };
  }();
  return limits;
}

}  // namespace

namespace {

// put_own_values ('own': per-player values only, the extras, the own limits) and put_values (any item flag, no clamp):
// one body.
int put_values_impl(std::vector<std::uint8_t>& progress, std::span<const OwnValue> values, bool own) {
  static const std::uint32_t life_hash = flag_hash("PlayerStatus.Life");
  const auto extras = own ? extra_own_values() : std::vector<std::uint32_t>{};
  int n = 0;
  for (const auto& v : values) {
    if (is_extra(extras, v.hash)) {  // (row 519 3.5: written where the host's save has it, as the type it has there)
      const auto at = extra_value_at(progress, v.hash);
      if (!at) continue;
      for (std::size_t i = 0; i < 4; ++i) progress[at->offset + i] = static_cast<std::uint8_t>(v.value >> (8 * i));
      ++n;
      continue;
    }
    const ItemFlag* f = find_item(v.hash);
    if (f == nullptr || (own && !per_player_value(*f))) continue;  // (only per-player values, whatever the file says)
    const auto at = !own && f->kind == proto::FlagKind::boolean ? save_value_at(progress, v.hash, kSaveTypeBool)
                                                                 : save_value_at(progress, v.hash);
    if (!at) continue;
    std::uint32_t value = v.value;
    const auto limit = std::find_if(own_limits().begin(), own_limits().end(),
                                    [&](const OwnLimit& l) { return l.value == v.hash; });
    if (own && limit != own_limits().end()) {
      if (limit->needs != 0) {
        const auto valid = save_value_at(progress, limit->needs, kSaveTypeBool);
        if (!valid || get_u32(progress, valid->offset) == 0) continue;  // (no such bottle in this save)
      }
      if (limit->cap != 0) {
        if (const auto cap = save_value_at(progress, limit->cap, kSaveTypeInt)) {
          const auto most = std::max<std::int32_t>(0, static_cast<std::int32_t>(get_u32(progress, cap->offset)));
          value = static_cast<std::uint32_t>(std::clamp(static_cast<std::int32_t>(value), 0, most));
        }
      }
    }
    if (v.hash == life_hash && static_cast<std::int32_t>(value) <= 0) continue;  // (never a Link with no life)
    for (std::size_t i = 0; i < 4; ++i) progress[at->offset + i] = static_cast<std::uint8_t>(value >> (8 * i));
    ++n;
  }
  return n;
}

}  // namespace

int put_own_values(std::vector<std::uint8_t>& progress, std::span<const OwnValue> own) {
  return put_values_impl(progress, own, true);
}

int put_values(std::vector<std::uint8_t>& progress, std::span<const OwnValue> values) {
  return put_values_impl(progress, values, false);
}

namespace {

constexpr std::string_view kOwnValuesHead3 = "coop-own-values 3";
constexpr std::string_view kCapPrefix = "cap ";

// The cap lines a record keeps: each own limit's capacity Int and each bottle's IsValid Bool, own_limits() order.
std::vector<std::uint32_t> cap_hashes() {
  std::vector<std::uint32_t> out;
  for (const auto& l : own_limits()) {
    if (l.cap != 0) out.push_back(l.cap);
    if (l.needs != 0) out.push_back(l.needs);
  }
  return out;
}

std::optional<std::uint32_t> find_value(std::span<const OwnValue> values, std::uint32_t hash) {
  const auto it = std::find_if(values.begin(), values.end(), [&](const OwnValue& v) { return v.hash == hash; });
  if (it == values.end()) return std::nullopt;
  return it->value;
}

void append_line(std::string& out, std::string_view prefix, const OwnValue& v) {
  char buf[16];
  out += prefix;
  auto r = std::to_chars(buf, buf + sizeof buf, v.hash, 16);
  out += "0x";
  out.append(buf, r.ptr);
  out += ' ';
  r = std::to_chars(buf, buf + sizeof buf, v.value);
  out.append(buf, r.ptr);
  out += '\n';
}

// "0x<hash> <value>" (both parsed whole), else nothing.
std::optional<OwnValue> parse_value_line(std::string_view line) {
  const auto sp = line.find(' ');
  if (sp == std::string_view::npos || sp < 3 || line.substr(0, 2) != "0x" || sp + 1 >= line.size()) {
    return std::nullopt;
  }
  const std::string_view h = line.substr(2, sp - 2), v = line.substr(sp + 1);
  OwnValue o{};
  const auto rh = std::from_chars(h.data(), h.data() + h.size(), o.hash, 16);
  const auto rv = std::from_chars(v.data(), v.data() + v.size(), o.value);
  if (rh.ec != std::errc{} || rh.ptr != h.data() + h.size() || rv.ec != std::errc{} || rv.ptr != v.data() + v.size()) {
    return std::nullopt;
  }
  return o;
}

std::uint32_t process_id() {
#ifdef _WIN32
  return static_cast<std::uint32_t>(_getpid());
#else
  return static_cast<std::uint32_t>(getpid());
#endif
}

}  // namespace

std::vector<OwnValue> first_join_values(std::span<const std::uint8_t> progress) {
  static const std::uint32_t life = flag_hash("PlayerStatus.Life"), max_life = flag_hash("PlayerStatus.MaxLife");
  static const std::uint32_t mp = flag_hash("PlayerStatus.MP"), mp_max = flag_hash("PlayerStatus.MPMax");
  std::vector<OwnValue> out;
  for (const auto& f : item_flags()) {
    if (!per_player_value(f)) continue;
    const auto at = save_value_at(progress, f.hash);
    if (!at) continue;
    if (f.hash == life || f.hash == mp) {
      // Full: as much as this save's (shared) MaxLife / MPMax; left out (the host's stays) when that cannot be read.
      const auto most = save_value_at(progress, f.hash == life ? max_life : mp_max, kSaveTypeInt);
      if (most) out.push_back({f.hash, get_u32(progress, most->offset)});
    } else {
      out.push_back({f.hash, get_u32(progress, at->offset)});  // the host's: rupees, ammo, bottle contents
    }
  }
  return out;
}

std::optional<OwnRecord> record_of(const OwnReader& read) {
  static const std::uint32_t life = flag_hash("PlayerStatus.Life");
  if (!read) return std::nullopt;
  const auto alive = read(life);
  if (!alive || static_cast<std::int32_t>(*alive) <= 0) return std::nullopt;
  OwnRecord out;
  for (const auto& f : item_flags()) {
    if (!per_player_value(f)) continue;
    if (const auto v = read(f.hash)) out.values.push_back({f.hash, *v});
  }
  for (const auto hash : extra_own_values()) {
    if (const auto v = read(hash)) out.values.push_back({hash, *v});
  }
  for (const auto hash : cap_hashes()) {
    if (const auto v = read(hash)) out.caps.push_back({hash, *v});
  }
  out.trusted = true;
  return out;
}

OwnReader save_reader(std::span<const std::uint8_t> progress) {
  std::vector<std::uint8_t> bytes(progress.begin(), progress.end());
  return [bytes = std::move(bytes)](std::uint32_t hash) -> std::optional<std::uint32_t> {
    const bool is_valid_flag = std::any_of(own_limits().begin(), own_limits().end(),
                                           [&](const OwnLimit& l) { return l.needs == hash; });
    const auto extras = extra_own_values();
    std::optional<SaveValueAt> at;
    if (is_valid_flag) {
      at = save_value_at(bytes, hash, kSaveTypeBool);
    } else if (is_extra(extras, hash)) {
      at = extra_value_at(bytes, hash);
    } else {
      at = save_value_at(bytes, hash);
    }
    if (!at) return std::nullopt;
    return get_u32(bytes, at->offset);
  };
}

std::vector<OwnValue> rejoin_values(std::span<const std::uint8_t> progress, const OwnRecord& record, int* filled) {
  static const std::uint32_t rupee = flag_hash("PlayerStatus.CurrentRupee"), life = flag_hash("PlayerStatus.Life");
  // An empty bottle's BottleItem: the Enum value "Empty" (what every bottle of a save with no bottle content holds).
  static const std::uint32_t empty = flag_hash("Empty");
  int raised = 0;
  std::vector<OwnValue> out = record.values;
  for (auto& v : out) {
    const auto limit = std::find_if(own_limits().begin(), own_limits().end(),
                                    [&](const OwnLimit& l) { return l.value == v.hash; });
    if (limit == own_limits().end()) continue;  // (Bombchus, Magic Beans, extras: kept as they are)
    if (limit->needs != 0) {
      // A bottle the record did not own (IsValid 0 then): one the group got meanwhile starts empty.
      const auto had = find_value(record.caps, limit->needs);
      if (had && *had == 0) v.value = empty;
      continue;
    }
    if (limit->cap == 0 || v.hash == rupee || v.hash == life) continue;  // (wallet: "No fill"; a heart: no proven fill)
    const auto was = find_value(record.caps, limit->cap);
    const auto at = save_value_at(progress, limit->cap, kSaveTypeInt);
    if (!was || !at) continue;  // (an adopted old file: no cap line, no growth rule)
    const auto now = static_cast<std::int32_t>(get_u32(progress, at->offset));
    if (now > static_cast<std::int32_t>(*was) && static_cast<std::int32_t>(v.value) != now) {
      // The game's own fill at a bigger bag / quiver / bullet bag / stick or nut capacity / magic meter.
      v.value = static_cast<std::uint32_t>(now);
      ++raised;
    }
  }
  if (filled != nullptr) *filled = raised;
  return out;
}

std::string own_record_text(const OwnRecord& record) {
  // Head 3 (extras trusted) only for a record whose extras are this player's; an adopted head-1 file's record keeps
  // head 1 (no caps), so reading it back never makes the older version's slot extras (the host's pick) trusted.
  std::string out(record.trusted ? kOwnValuesHead3 : kOwnValuesHead);
  out += '\n';
  for (const auto& v : record.values) append_line(out, "", v);
  if (record.trusted) {
    for (const auto& v : record.caps) append_line(out, kCapPrefix, v);
  }
  return out;
}

std::optional<OwnRecord> parse_own_record(std::string_view text) {
  OwnRecord rec;
  std::optional<std::string_view> head;
  while (!text.empty()) {
    const auto nl = text.find('\n');
    std::string_view line = text.substr(0, nl);
    text = nl == std::string_view::npos ? std::string_view{} : text.substr(nl + 1);
    if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
    if (line.empty()) continue;
    if (!head) {
      if (line != kOwnValuesHead && line != kOwnValuesHead2 && line != kOwnValuesHead3) return std::nullopt;
      head = line;
      continue;
    }
    const bool cap = line.starts_with(kCapPrefix);
    if (cap && *head != kOwnValuesHead3) return std::nullopt;  // (only head 3 has cap lines)
    const auto v = parse_value_line(cap ? line.substr(kCapPrefix.size()) : line);
    if (!v) return std::nullopt;
    (cap ? rec.caps : rec.values).push_back(*v);
  }
  if (!head) return std::nullopt;
  rec.trusted = *head != kOwnValuesHead;
  return rec;
}

bool valid_game_id(std::string_view id) {
  if (id.empty()) return true;
  return id.size() == 16 &&
         std::all_of(id.begin(), id.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

std::optional<fs::path> own_record_path(const fs::path& records_dir, std::string_view id) {
  if (!valid_game_id(id) || records_dir.empty()) return std::nullopt;
  return records_dir / (id.empty() ? std::string("host-unknown.txt") : std::string(id) + ".txt");
}

std::optional<OwnRecord> load_own_record(const fs::path& records_dir, std::string_view id) {
  const auto path = own_record_path(records_dir, id);
  if (!path) return std::nullopt;
  const auto bytes = read_file(*path);
  if (!bytes) return std::nullopt;
  return parse_own_record(std::string_view(reinterpret_cast<const char*>(bytes->data()), bytes->size()));
}

namespace {
// A record file written whole: a temp file named with the process id, then renamed over.
bool write_record_whole(const fs::path& records_dir, const fs::path& path, std::string_view text) {
  std::error_code ec;
  fs::create_directories(records_dir, ec);
  if (ec) return false;
  // (the temp file carries the process id: two games sharing a folder by mistake never write one temp file)
  fs::path tmp = path;
  tmp += "." + std::to_string(process_id()) + ".tmp";
  {
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    out.close();   // (as write_file: a text this small is written only now)
    if (!out) {
      fs::remove(tmp, ec);
      return false;
    }
  }
  fs::rename(tmp, path, ec);
  if (ec) {
    std::error_code rec;
    fs::remove(tmp, rec);
    return false;
  }
  return true;
}

bool place_name_ok(std::string_view name) {
  return !name.empty() && name.size() <= 64 &&
         std::all_of(name.begin(), name.end(), [](char c) { return c > ' ' && c < 0x7f; });
}

std::string place_float(float v) {
  char buf[32];
  const auto r = std::to_chars(buf, buf + sizeof(buf), v, std::chars_format::fixed, 2);
  return r.ec == std::errc() ? std::string(buf, r.ptr) : std::string("0");
}

std::optional<float> parse_place_float(std::string_view s) {
  float v = 0;
  const auto r = std::from_chars(s.data(), s.data() + s.size(), v);
  if (r.ec != std::errc() || r.ptr != s.data() + s.size() || !std::isfinite(v)) return std::nullopt;
  return v;
}
}  // namespace

bool save_own_record(const fs::path& records_dir, std::string_view id, const OwnRecord& record) {
  const auto path = own_record_path(records_dir, id);
  if (!path) return false;
  return write_record_whole(records_dir, *path, own_record_text(record));
}

std::string place_record_text(const PlaceRecord& record) {
  std::string out = "coop-own-place 1\n";
  out += "scene " + record.scene + "\n";
  out += "start " + record.start + "\n";
  out += "at " + place_float(record.x) + " " + place_float(record.y) + " " + place_float(record.z) + "\n";
  out += std::string("age ") + (!record.age ? "-" : *record.age == 0 ? "child" : "adult") + "\n";
  out += "written " + std::to_string(record.written_ms) + "\n";
  return out;
}

std::optional<PlaceRecord> parse_place_record(std::string_view text) {
  std::vector<std::string_view> lines;
  for (std::size_t at = 0; at < text.size();) {
    std::size_t end = text.find('\n', at);
    if (end == std::string_view::npos) end = text.size();
    std::string_view line = text.substr(at, end - at);
    if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
    if (!line.empty()) lines.push_back(line);
    at = end + 1;
  }
  if (lines.size() != 6 || lines[0] != "coop-own-place 1") return std::nullopt;
  const auto value = [&](std::size_t i, std::string_view key) -> std::optional<std::string_view> {
    if (lines[i].size() <= key.size() + 1 || lines[i].substr(0, key.size()) != key || lines[i][key.size()] != ' ') {
      return std::nullopt;
    }
    return lines[i].substr(key.size() + 1);
  };
  PlaceRecord r;
  const auto scene = value(1, "scene");
  const auto start = value(2, "start");
  const auto at = value(3, "at");
  const auto age = value(4, "age");
  const auto written = value(5, "written");
  if (!scene || !start || !at || !age || !written || !place_name_ok(*scene) || !place_name_ok(*start)) {
    return std::nullopt;
  }
  r.scene = std::string(*scene);
  r.start = std::string(*start);
  const std::size_t s1 = at->find(' ');
  const std::size_t s2 = s1 == std::string_view::npos ? s1 : at->find(' ', s1 + 1);
  if (s2 == std::string_view::npos) return std::nullopt;
  const auto x = parse_place_float(at->substr(0, s1));
  const auto y = parse_place_float(at->substr(s1 + 1, s2 - s1 - 1));
  const auto z = parse_place_float(at->substr(s2 + 1));
  if (!x || !y || !z) return std::nullopt;
  r.x = *x, r.y = *y, r.z = *z;
  if (*age == "child") {
    r.age = 0;
  } else if (*age == "adult") {
    r.age = 1;
  } else if (*age != "-") {
    return std::nullopt;
  }
  const auto w = std::from_chars(written->data(), written->data() + written->size(), r.written_ms);
  if (w.ec != std::errc() || w.ptr != written->data() + written->size()) return std::nullopt;
  return r;
}

std::optional<fs::path> place_record_path(const fs::path& records_dir, std::string_view id) {
  if (!valid_game_id(id) || records_dir.empty()) return std::nullopt;
  return records_dir / (id.empty() ? std::string("host-unknown.place.txt") : std::string(id) + ".place.txt");
}

std::optional<PlaceRecord> load_place_record(const fs::path& records_dir, std::string_view id) {
  const auto path = place_record_path(records_dir, id);
  if (!path) return std::nullopt;
  const auto bytes = read_file(*path);
  if (!bytes) return std::nullopt;
  return parse_place_record(std::string_view(reinterpret_cast<const char*>(bytes->data()), bytes->size()));
}

bool save_place_record(const fs::path& records_dir, std::string_view id, const PlaceRecord& record) {
  if (!place_name_ok(record.scene) || !place_name_ok(record.start)) return false;
  const auto path = place_record_path(records_dir, id);
  if (!path) return false;
  return write_record_whole(records_dir, *path, place_record_text(record));
}

std::optional<OwnRecord> adopt_own_values(const fs::path& coop_dir, const OwnSource& source) {
  std::error_code ec;
  const fs::path marker = coop_dir / std::string(kOwnValuesAdopted);
  if (!is_coop_dir(coop_dir) || fs::exists(marker, ec)) return std::nullopt;
  std::optional<OwnRecord> out;
  // (a record already there: this game's own; the old values are only set aside, the record wins)
  if (!load_own_record(source.records_dir, source.game_id)) {
    keep_own_values(coop_dir);  // (the newest co-op slot's values, as the older version would have kept them)
    if (const auto kept = kept_values(coop_dir)) {
      OwnRecord rec;
      rec.values = kept->values;
      rec.trusted = kept->trusted;
      if (!save_own_record(source.records_dir, source.game_id, rec)) return rec;  // (used once; tried again next time)
      out = std::move(rec);
    }
  }
  const fs::path old = coop_dir / std::string(kOwnValuesFile);
  if (fs::exists(old, ec)) {
    fs::rename(old, marker, ec);
  } else {
    std::ofstream touch(marker, std::ios::binary | std::ios::trunc);
  }
  return out;
}

std::string own_values_text(std::span<const OwnValue> own, bool trusted) {
  std::string out(trusted ? kOwnValuesHead2 : kOwnValuesHead);
  out += '\n';
  for (const auto& v : own) {
    char buf[16];
    auto r = std::to_chars(buf, buf + sizeof buf, v.hash, 16);
    out += "0x";
    out.append(buf, r.ptr);
    out += ' ';
    r = std::to_chars(buf, buf + sizeof buf, v.value);
    out.append(buf, r.ptr);
    out += '\n';
  }
  return out;
}

std::optional<std::vector<OwnValue>> parse_own_values(std::string_view text) {
  auto kept = parse_kept_values(text);
  if (!kept) return std::nullopt;
  return std::move(kept->values);
}

std::optional<KeptValues> parse_kept_values(std::string_view text) {
  KeptValues kept;
  std::vector<OwnValue>& out = kept.values;
  bool head = false;
  while (!text.empty()) {
    const auto nl = text.find('\n');
    std::string_view line = text.substr(0, nl);
    text = nl == std::string_view::npos ? std::string_view{} : text.substr(nl + 1);
    if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
    if (line.empty()) continue;
    if (!head) {
      if (line != kOwnValuesHead && line != kOwnValuesHead2) return std::nullopt;
      kept.trusted = line == kOwnValuesHead2;
      head = true;
      continue;
    }
    const auto sp = line.find(' ');
    if (sp == std::string_view::npos || sp < 3 || line.substr(0, 2) != "0x" || sp + 1 >= line.size()) {
      return std::nullopt;
    }
    const std::string_view h = line.substr(2, sp - 2), v = line.substr(sp + 1);
    OwnValue o{};
    const auto rh = std::from_chars(h.data(), h.data() + h.size(), o.hash, 16);
    const auto rv = std::from_chars(v.data(), v.data() + v.size(), o.value);
    if (rh.ec != std::errc{} || rh.ptr != h.data() + h.size() || rv.ec != std::errc{} ||
        rv.ptr != v.data() + v.size()) {
      return std::nullopt;
    }
    out.push_back(o);
  }
  if (!head) return std::nullopt;
  return kept;
}

bool keep_own_values(const fs::path& coop_dir) {
  if (!is_coop_dir(coop_dir)) return false;
  const auto slot = newest_slot(coop_dir);
  if (!slot) return false;
  const auto bytes = read_file(*slot / std::string(kSlotFiles[0]));
  if (!bytes) return false;
  const auto extras = extra_own_values();
  auto own = read_own_values(*bytes);
  if (item_values(own, extras).empty()) return false;  // (not a save this build can read: what was kept stays)
  // Row 519 (3.5): the slot's extras are this player's only when the file it replaces vouched for them (head 2: the
  // slot descends from a write that put our own extras); else they may be the host's, and only the items are kept.
  const auto old = kept_values(coop_dir);
  const bool trusted = !extras.empty() && old && old->trusted;
  if (!trusted) own = item_values(own, extras);
  const std::string text = own_values_text(own, trusted);
  return write_file(coop_dir / std::string(kOwnValuesFile),
                    std::span(reinterpret_cast<const std::uint8_t*>(text.data()), text.size()));
}

std::optional<KeptValues> kept_values(const fs::path& coop_dir) {
  const auto bytes = read_file(coop_dir / std::string(kOwnValuesFile));
  if (!bytes) return std::nullopt;
  return parse_kept_values(std::string_view(reinterpret_cast<const char*>(bytes->data()), bytes->size()));
}

std::optional<std::vector<OwnValue>> kept_own_values(const fs::path& coop_dir) {
  auto kept = kept_values(coop_dir);
  if (!kept) return std::nullopt;
  return std::move(kept->values);
}

// ---- design-rehost-newer-save-0153 phase 1: the kept co-op copies ----
namespace {

constexpr std::string_view kGroupTagHead = "coop-group-save 1";

std::string hex8(std::uint32_t v) {
  static constexpr char kHex[] = "0123456789abcdef";
  std::string out(8, '0');
  for (std::size_t i = 0; i < 8; ++i) out[7 - i] = kHex[(v >> (4 * i)) & 15];
  return out;
}

bool lower_hex(std::string_view s) {
  return std::all_of(s.begin(), s.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

template <class Number>
bool whole_number(std::string_view s, Number& out, int base = 10) {
  const auto r = std::from_chars(s.data(), s.data() + s.size(), out, base);
  return !s.empty() && r.ec == std::errc() && r.ptr == s.data() + s.size();
}

// A file's write time in ms since 1970 (the file clock's own start differs from one C++ library to another).
std::optional<std::int64_t> write_time_ms(const fs::path& path) {
  std::error_code ec;
  const auto t = fs::last_write_time(path, ec);
  if (ec) return std::nullopt;
  const auto ago = fs::file_time_type::clock::now() - t;
  const auto now = std::chrono::system_clock::now().time_since_epoch();
  return std::chrono::duration_cast<std::chrono::milliseconds>(now).count() -
         std::chrono::duration_cast<std::chrono::milliseconds>(ago).count();
}

struct PackedSlot {
  SaveSlot slot;
  std::uint32_t crc = 0;
};
std::optional<PackedSlot> packed_slot(const fs::path& dir) {
  auto slot = read_slot(dir);
  if (!slot) return std::nullopt;
  const auto bytes = pack(*slot);
  if (bytes.empty()) return std::nullopt;
  return PackedSlot{std::move(*slot), crc32(bytes)};
}

// A copy written whole into the store: into <crc>.part, read back, then renamed. A folder already of that name is one
// whose tag or files are damaged (the caller looked), of the same save: it is replaced.
std::atomic<bool> g_no_room_for_test{false};

bool store_copy(const fs::path& to, const PackedSlot& copy, const GroupTag& tag, std::string& why) {
  if (g_no_room_for_test.load(std::memory_order_relaxed)) {
    why = "no room (a test)";
    return false;
  }
  fs::path part = to;
  part += ".part";
  std::error_code ec;
  fs::remove_all(part, ec);
  ec.clear();
  fs::create_directories(part, ec);
  const auto fail = [&](std::string what) {
    std::error_code rec;
    fs::remove_all(part, rec);
    why = std::move(what);
    return false;
  };
  if (ec) return fail("the store's folder could not be made: " + ec.message());
  for (const auto& f : copy.slot.files) {
    if (!write_file(part / f.name, f.bytes)) return fail(f.name + " could not be written");
  }
  if (!write_record_whole(part, part / std::string(kGroupTagFile), group_tag_text(tag))) {
    return fail("its tag could not be written");
  }
  const auto back = packed_slot(part);
  if (!back || back->crc != copy.crc || load_group_tag(part) != tag) return fail("it did not read back the same");
  fs::remove_all(to, ec);
  ec.clear();
  fs::rename(part, to, ec);
  if (ec) return fail("it could not be renamed: " + ec.message());
  return true;
}

// The slot itself moved into the store (a rename: no room needed), its tag already in it, so a cut never leaves a save
// there without one. With no room for the tag either, the co-op folder's own goes into the slot (kept_saves then has the
// save's time from its file). Else all is put back.
bool store_move(const fs::path& slot, const fs::path& to, const fs::path& coop_dir, const GroupTag& tag, std::string& why) {
  std::error_code ec;
  fs::create_directories(to.parent_path(), ec);
  if (ec) return why += "; the store's folder could not be made: " + ec.message(), false;
  fs::remove_all(to, ec);
  ec.clear();
  const fs::path own_tag = coop_dir / std::string(kGroupTagFile), tag_file = slot / std::string(kGroupTagFile);
  const bool written =
      !g_no_room_for_test.load(std::memory_order_relaxed) && write_record_whole(slot, tag_file, group_tag_text(tag));
  if (!written) {
    fs::rename(own_tag, tag_file, ec);
    if (ec) return why += "; its tag could not be moved: " + ec.message(), false;
  }
  fs::rename(slot, to, ec);
  if (!ec) return true;
  why += "; it could not be moved: " + ec.message();
  if (written) {
    fs::remove(tag_file, ec);
  } else {
    fs::rename(tag_file, own_tag, ec);
  }
  return false;
}

// What the store holds after `added` went in (R2): of this game the last kKeptLed led copies and the newest other one;
// of the games the kKeptGames saved into last. The copy just added always stays, also with a clock set back.
void trim_store(const fs::path& store, const std::string& game, const fs::path& added) {
  std::error_code ec;
  std::size_t led = 0, other = 0;
  auto copies = kept_saves(store, game);
  std::stable_partition(copies.begin(), copies.end(), [&](const KeptSave& k) { return k.dir == added; });
  for (const auto& k : copies) {
    const bool stays = k.tag.led() ? ++led <= kKeptLed : ++other <= kKeptOther;
    if (!stays) fs::remove_all(k.dir, ec);
  }
  std::vector<std::pair<std::int64_t, fs::path>> games;   // the others, by their newest copy
  ec.clear();
  for (fs::directory_iterator it(store, ec), end; !ec && it != end; it.increment(ec)) {
    const std::string name = it->path().filename().string();
    if (name == game || name.empty() || !valid_game_id(name)) continue;
    if (const auto of = kept_saves(store, name); !of.empty()) games.emplace_back(of.front().tag.saved_ms, it->path());
  }
  std::sort(games.begin(), games.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
  for (std::size_t i = kKeptGames - 1; i < games.size(); ++i) {
    std::error_code rec;
    fs::remove_all(games[i].second, rec);
  }
}

}  // namespace

std::string group_tag_text(const GroupTag& tag) {
  std::string out(kGroupTagHead);
  out += "\ngame " + tag.game;
  out += "\nbase " + hex8(tag.base);
  out += "\nwrote " + hex8(tag.wrote);
  out += "\nwritten " + std::to_string(tag.written_ms);
  out += "\nled " + (tag.led_ms ? std::to_string(*tag.led_ms) : std::string("-"));
  out += "\nseeds " + tag.seeds;
  out += std::string("\ngold ") + (!tag.gold_own ? "shared" : tag.gold_mixed ? "mixed" : "own");
  out += "\nsaved " + std::to_string(tag.saved_ms) + "\n";
  return out;
}

std::optional<GroupTag> parse_group_tag(std::string_view text) {
  bool whole = true;
  // The next line's value after `key`; a missing line, key or line end makes the tag a damaged one.
  const auto line = [&](std::string_view key) {
    const auto nl = text.find('\n');
    if (nl == std::string_view::npos) {
      whole = false;
      return std::string_view{};
    }
    std::string_view l = text.substr(0, nl);
    text.remove_prefix(nl + 1);
    if (!l.empty() && l.back() == '\r') l.remove_suffix(1);
    if (!l.starts_with(key)) {
      whole = false;
      return std::string_view{};
    }
    return l.substr(key.size());
  };
  GroupTag tag;
  if (!line(kGroupTagHead).empty() || !whole) return std::nullopt;
  tag.game = std::string(line("game "));
  const auto base = line("base "), wrote = line("wrote "), written = line("written "), led = line("led ");
  tag.seeds = std::string(line("seeds "));
  const auto gold = line("gold "), saved = line("saved ");
  if (!whole || !text.empty()) return std::nullopt;
  if (tag.game.empty() || !valid_game_id(tag.game) || tag.seeds.empty()) return std::nullopt;
  if (base.size() != 8 || !lower_hex(base) || !whole_number(base, tag.base, 16)) return std::nullopt;
  if (wrote.size() != 8 || !lower_hex(wrote) || !whole_number(wrote, tag.wrote, 16)) return std::nullopt;
  if (!whole_number(written, tag.written_ms) || !whole_number(saved, tag.saved_ms)) return std::nullopt;
  if (led != "-") {
    std::int64_t at = 0;
    if (!whole_number(led, at)) return std::nullopt;
    tag.led_ms = at;
  }
  if (gold != "own" && gold != "mixed" && gold != "shared") return std::nullopt;
  tag.gold_own = gold != "shared";
  tag.gold_mixed = gold == "mixed";
  return tag;
}

std::optional<GroupTag> load_group_tag(const fs::path& dir) {
  const auto bytes = read_file(dir / std::string(kGroupTagFile));
  if (!bytes) return std::nullopt;
  return parse_group_tag(std::string_view(reinterpret_cast<const char*>(bytes->data()), bytes->size()));
}

bool write_group_tag(const fs::path& coop_dir, GroupTag tag) {
  if (!is_coop_dir(coop_dir) || tag.game.empty() || !valid_game_id(tag.game)) return false;
  const auto newest = newest_slot(coop_dir);
  const auto slot = newest ? packed_slot(*newest) : std::nullopt;
  const auto at = newest ? write_time_ms(*newest / std::string(kSlotFiles[0])) : std::nullopt;
  if (!slot || !at) return false;
  tag.wrote = slot->crc;
  tag.written_ms = *at;
  tag.saved_ms = 0;
  tag.seeds = tag_word(std::move(tag.seeds));
  return put_group_tag(coop_dir, tag);
}

bool put_group_tag(const fs::path& coop_dir, const GroupTag& tag) {
  return is_coop_dir(coop_dir) && write_record_whole(coop_dir, coop_dir / std::string(kGroupTagFile), group_tag_text(tag));
}

void drop_group_tag(const fs::path& coop_dir) {
  if (!is_coop_dir(coop_dir)) return;
  std::error_code ec;
  fs::remove(coop_dir / std::string(kGroupTagFile), ec);
}

bool mark_group_led(const fs::path& coop_dir, std::int64_t now_ms) {
  if (!is_coop_dir(coop_dir)) return false;
  auto tag = load_group_tag(coop_dir);
  if (!tag || tag->led_ms) return false;
  tag->led_ms = now_ms;
  return put_group_tag(coop_dir, *tag);
}

bool mark_group_gold_mixed(const fs::path& coop_dir) {
  if (!is_coop_dir(coop_dir)) return false;
  auto tag = load_group_tag(coop_dir);
  if (!tag || !tag->gold_own || tag->gold_mixed) return false;
  tag->gold_mixed = true;
  return put_group_tag(coop_dir, *tag);
}

std::vector<KeptSave> kept_saves(const fs::path& store, std::string_view game) {
  std::vector<KeptSave> out;
  if (store.empty() || game.empty() || !valid_game_id(game)) return out;
  std::error_code ec;
  for (fs::directory_iterator it(store / std::string(game), ec), end; !ec && it != end; it.increment(ec)) {
    const std::string name = it->path().filename().string();
    if (name.size() != 8 || !lower_hex(name)) continue;   // (a .part a cut left)
    auto tag = load_group_tag(it->path());
    if (!tag || tag->game != game) continue;
    if (tag->saved_ms == 0) tag->saved_ms = write_time_ms(it->path() / std::string(kSlotFiles[0])).value_or(0);   // (store_move)
    out.push_back({it->path(), std::move(*tag)});
  }
  std::sort(out.begin(), out.end(), [](const KeptSave& a, const KeptSave& b) { return a.tag.saved_ms > b.tag.saved_ms; });
  return out;
}

void fail_store_copies_for_test(bool on) { g_no_room_for_test.store(on, std::memory_order_relaxed); }

KeepResult keep_group_save(const fs::path& coop_dir, const fs::path& store, bool may_move) {
  using What = KeepResult::What;
  KeepResult r;
  if (!is_coop_dir(coop_dir) || store.empty()) return r;
  auto tag = load_group_tag(coop_dir);
  const auto newest = tag ? newest_slot(coop_dir) : std::nullopt;
  if (!newest) return r;
  const auto at = write_time_ms(*newest / std::string(kSlotFiles[0]));
  // (a second's room: the two times are taken from the file clock at two moments; no game saves that soon after)
  if (at && *at <= tag->written_ms + 1000) return r;
  const auto copy = at ? packed_slot(*newest) : std::nullopt;
  if (!copy) {
    r.what = What::failed;
    r.why = "its newest slot could not be read";
    return r;
  }
  if (copy->crc == tag->wrote) return r;   // (the folder was copied or restored: newer files, the same save)
  tag->saved_ms = *at;
  r.led = tag->led();
  r.after = std::chrono::seconds((*at - tag->written_ms) / 1000);
  const fs::path to = store / tag->game / hex8(copy->crc);
  for (const auto& k : kept_saves(store, tag->game)) {
    if (k.dir.filename() != to.filename()) continue;
    if (const auto there = packed_slot(k.dir); there && there->crc == copy->crc) {
      r.what = What::already;
      return r;
    }
  }
  if (!store_copy(to, *copy, *tag, r.why)) {
    if (!may_move || !store_move(*newest, to, coop_dir, *tag, r.why)) {
      r.what = What::failed;
      r.held = true;
      return r;
    }
    r.moved = true;
    drop_group_tag(coop_dir);   // (the older slots left there are not looked at again)
  }
  trim_store(store, tag->game, to);
  r.save = {to, *tag};
  r.what = What::kept;
  return r;
}

std::string kept_save_line(const KeepResult& kept) {
  return "Your save of this game, saved " + span_words(kept.after) + " after the host's, is kept on this PC.";
}

// ---- design-rehost-newer-save-0153 phase 2: a kept copy taken as a save of our own ----
std::optional<QuestSlot> quest_slot(std::string_view folder) {
  const std::string name(folder);
  if (!slot_name(name)) return std::nullopt;
  const int n = (name[5] - '0') * 10 + (name[6] - '0');
  if (n < 6) return QuestSlot{false, n};
  if (n < 12) return QuestSlot{true, n - 6};
  return QuestSlot{(n - 12) % 2 == 1, 6 + (n - 12) / 2};
}

std::string slot_folder(QuestSlot slot) {
  if (slot.index < 0 || slot.index >= kMaxQuestSlots) return {};
  const int n = slot.index < 6 ? slot.index + (slot.master_quest ? 6 : 0)
                               : 12 + 2 * (slot.index - 6) + (slot.master_quest ? 1 : 0);
  std::string name = "slot_00";
  name[5] = static_cast<char>('0' + n / 10);
  name[6] = static_cast<char>('0' + n % 10);
  return name;
}

std::optional<fs::path> free_slot(const fs::path& own_dir, const fs::path& beside, SlotPlaces places) {
  const auto played = quest_slot(beside.filename().string());
  if (!played) return std::nullopt;
  const int count = std::min(played->master_quest ? places.master_quest : places.normal, kMaxQuestSlots);
  for (int i = 0; i < count; ++i) {
    const fs::path slot = own_dir / slot_folder({played->master_quest, i});
    std::error_code ec;
    const auto there = fs::symlink_status(slot, ec);
    if (there.type() == fs::file_type::not_found) return slot;   // (one that cannot be looked at is not free)
  }
  return std::nullopt;
}

std::optional<std::int64_t> slot_saved_ms(const fs::path& slot) { return write_time_ms(slot / std::string(kSlotFiles[0])); }

std::optional<std::uint32_t> slot_crc(const fs::path& slot) {
  const auto packed = packed_slot(slot);
  return packed ? std::optional(packed->crc) : std::nullopt;
}

std::optional<PlayedBase> played_base(const fs::path& slot) {
  const auto at = slot_saved_ms(slot);
  const auto crc = at ? slot_crc(slot) : std::nullopt;
  if (!crc) return std::nullopt;
  return PlayedBase{slot, *at, crc};
}

std::string tag_word(std::string text) {
  for (char& c : text) {
    if (c <= ' ' || c == 0x7f) c = '_';   // (whatever a mod's folder is called)
  }
  return text.empty() ? std::string("-") : text;
}

namespace {
constexpr std::string_view kKeptOlderHead = "coop-kept-older 1";

// Whether a copy played on from the file `from` and saved at `saved_ms` is newer than the save the group follows.
bool newer_than(const PlayedBase& base, std::uint32_t from, std::int64_t saved_ms, GroupOffer& offer) {
  offer.continues = base.crc && *base.crc == from;
  offer.after = std::chrono::seconds((saved_ms - base.saved_ms) / 1000);
  return offer.continues || offer.after >= kOfferNewer;
}
}  // namespace

std::vector<GroupOffer> offers_here(const fs::path& store, std::string_view game, const PlayedBase& base,
                                    std::string_view seeds, int* left_out) {
  std::vector<GroupOffer> out;
  if (left_out != nullptr) *left_out = 0;
  for (auto& k : kept_saves(store, game)) {
    GroupOffer offer;
    if (!newer_than(base, k.tag.base, k.tag.saved_ms, offer)) continue;
    // ("?": the seeds were not known when the copy was written, so they are not known to be these)
    if (k.tag.seeds == "?" || k.tag.seeds != seeds) {
      if (left_out != nullptr) ++*left_out;
      continue;
    }
    if (out.size() >= kMaxOffers) continue;
    offer.save = std::move(k);
    out.push_back(std::move(offer));
  }
  return out;
}

bool offer_line_due(const GroupOffer& offer) { return offer.save.tag.led() || offer.after >= kOfferLine; }

namespace {
std::string offer_age(const GroupOffer& offer) {
  return offer.after >= kOfferNewer ? "saved " + span_words(offer.after) + " after the one you loaded"
                                    : std::string("played on from the one you loaded");
}
}  // namespace

std::string offer_line(const GroupOffer& offer, const std::string& who) {
  return (who.empty() ? std::string("A newer save of this game is kept on this PC")
                      : who + (offer.from.size() > 1 ? " have" : " has") + " a newer save of this game") +
         " (" + offer_age(offer) + "). Multiplayer tab, Your game: Take or Keep.";
}

std::string offer_help(const GroupOffer& offer) {
  std::string age = offer_age(offer);
  age.front() = static_cast<char>(age.front() - 'a' + 'A');
  return age + ". Take: it joins your Load list at the title. Keep: the group stays on yours.";
}

std::string local_time_words(std::int64_t ms) {
  const std::time_t t = static_cast<std::time_t>(ms / 1000);
  std::tm tm{};
#ifdef _WIN32
  if (localtime_s(&tm, &t) != 0) return {};
#else
  if (localtime_r(&t, &tm) == nullptr) return {};
#endif
  static constexpr const char* kMonths[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                            "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
  const auto two = [](int n) { return (n < 10 ? "0" : "") + std::to_string(n); };
  return std::string(kMonths[std::clamp(tm.tm_mon, 0, 11)]) + " " + std::to_string(tm.tm_mday) + ", " + two(tm.tm_hour) +
         ":" + two(tm.tm_min);
}

std::string imported_line(const GroupOffer& offer) {
  const std::string when = local_time_words(offer.save.tag.saved_ms);
  return "The newer save is in your Load list now" + (when.empty() ? std::string() : " (saved " + when + ")") +
         ". Load it, and the group follows.";
}

ImportResult import_group_save(const fs::path& own_dir, const KeptSave& copy, const OwnSource& source,
                               const fs::path& played, SlotPlaces places,
                               const std::function<bool(const std::string&)>& adopt,
                               const std::function<void(std::vector<std::uint8_t>&)>& fix,
                               const std::function<bool(std::vector<std::uint8_t>&, std::string&)>& own_gold) {
  using What = ImportResult::What;
  ImportResult r;
  const auto fail = [&r](std::string why) {
    r.what = What::failed;
    r.why = std::move(why);
    return r;
  };
  std::error_code ec;
  if (is_coop_dir(own_dir) || is_trial_dir(own_dir) || !fs::is_directory(own_dir, ec)) {
    return fail("not a folder of the player's own saves");
  }
  auto packed = packed_slot(copy.dir);
  if (!packed || hex8(packed->crc) != copy.dir.filename().string()) return fail("the kept copy is damaged");
  if (copy.tag.gold_own && !own_gold) return fail("its Gold Skulltulas are another player's");
  // Our own values: this game's record, else those of the save we loaded. Never the copy's.
  auto record = load_own_record(source.records_dir, source.game_id);
  if (!record) {
    if (const auto bytes = read_file(played / std::string(kSlotFiles[0]))) record = record_of(save_reader(*bytes));
  }
  if (!record) return fail("our own rupees, hearts and ammo could not be read");
  for (auto& f : packed->slot.files) {
    if (f.name != kSlotFiles[0]) continue;
    if (std::string why; copy.tag.gold_own && !own_gold(f.bytes, why)) {
      return fail("our own Gold Skulltulas could not be put in: " + why);
    }
    put_player_values(f.bytes, &*record, own_dir, nullptr);
    if (fix) fix(f.bytes);
  }
  const auto bytes = pack(packed->slot);
  if (bytes.empty()) return fail("the save could not be put together");
  r.crc = crc32(bytes);
  const auto to = free_slot(own_dir, played, places);
  if (!to) {
    r.what = What::no_place;
    return r;
  }
  if (!adopt || !adopt(to->filename().string())) return fail("its playthrough could not be noted");
  fs::path part = *to;
  part += ".part";
  const auto undo = [&](std::string why) {
    std::error_code rec;
    fs::remove_all(part, rec);
    return fail(std::move(why));
  };
  fs::remove_all(part, ec);
  ec.clear();
  fs::create_directories(part, ec);
  if (ec) return undo("no folder could be made: " + ec.message());
  const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch());
  const auto ago = now - std::chrono::milliseconds(copy.tag.saved_ms);
  const auto saved = fs::file_time_type::clock::now() - std::chrono::duration_cast<fs::file_time_type::duration>(ago);
  for (const auto& f : packed->slot.files) {
    if (!write_file(part / f.name, f.bytes)) return undo(f.name + " could not be written");
    std::error_code tec;
    fs::last_write_time(part / f.name, saved, tec);   // (not set: it is the newest slot, which is no harm)
  }
  if (slot_crc(part) != std::optional(r.crc)) return undo("it did not read back the same");
  if (fs::exists(*to, ec) || ec) return undo("the slot is taken meanwhile");
  fs::rename(part, *to, ec);
  if (ec) return undo("it could not be renamed: " + ec.message());
  r.what = What::written;
  r.slot = *to;
  return r;
}

std::vector<std::string> load_kept_older(const fs::path& store) {
  std::vector<std::string> ids;
  const auto bytes = store.empty() ? std::nullopt : read_file(store / std::string(kKeptOlderFile));
  if (!bytes) return ids;
  std::string_view text(reinterpret_cast<const char*>(bytes->data()), bytes->size());
  bool head = false;
  while (!text.empty()) {
    const auto nl = text.find('\n');
    std::string_view line = text.substr(0, nl);
    text.remove_prefix(nl == std::string_view::npos ? text.size() : nl + 1);
    if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
    if (!head) {
      if (line != kKeptOlderHead) return ids;
      head = true;
    } else if (line.size() == 8 && lower_hex(line)) {
      ids.emplace_back(line);
    }
  }
  if (ids.size() > kMaxKeptOlder) ids.erase(ids.begin(), ids.end() - static_cast<std::ptrdiff_t>(kMaxKeptOlder));
  return ids;
}

bool save_kept_older(const fs::path& store, std::span<const std::string> ids) {
  if (store.empty()) return false;
  if (ids.size() > kMaxKeptOlder) ids = ids.last(kMaxKeptOlder);
  std::string text = std::string(kKeptOlderHead) + "\n";
  for (const auto& id : ids) text += id + "\n";
  return write_record_whole(store, store / std::string(kKeptOlderFile), text);
}

std::vector<KeptSave> saves_to_offer(const fs::path& store, std::string_view game, std::string_view seeds) {
  std::vector<KeptSave> out;
  bool led = false, other = false;
  for (auto& k : kept_saves(store, game)) {   // (newest first)
    if (k.tag.seeds == "?" || k.tag.seeds != seeds) continue;
    if (std::exchange(k.tag.led() ? led : other, true)) continue;
    out.push_back(std::move(k));
  }
  static_assert(kMaxOffersSent == 2);
  return out;
}

std::vector<std::uint8_t> packed_kept(const KeptSave& kept) {
  const auto slot = read_slot(kept.dir);
  auto bytes = slot ? pack(*slot) : std::vector<std::uint8_t>{};
  if (hex8(crc32(bytes)) != kept.dir.filename().string()) bytes.clear();
  return bytes;
}

std::uint64_t game_number(std::string_view game) {
  std::uint64_t v = 0;
  return !game.empty() && valid_game_id(game) && whole_number(game, v, 16) ? v : 0;
}

std::optional<proto::SaveOffer> make_offer(const KeptSave& kept, std::uint32_t offer_id, std::int64_t now_ms) {
  const auto bytes = packed_kept(kept);
  proto::SaveOffer offer;
  offer.offer_id = offer_id;
  offer.game_id = game_number(kept.tag.game);
  if (bytes.empty() || offer.game_id == 0) return std::nullopt;
  offer.age_s = static_cast<std::uint32_t>(
      std::clamp<std::int64_t>((now_ms - kept.tag.saved_ms) / 1000, 0, std::numeric_limits<std::uint32_t>::max()));
  offer.total_size = static_cast<std::uint32_t>(bytes.size());
  offer.crc32 = crc32(bytes);
  offer.base_crc32 = kept.tag.base;
  offer.led = kept.tag.led();
  offer.gold_own = kept.tag.gold_own;
  return offer;
}

bool OfferBook::hear(const proto::SaveOffer& offer, std::int64_t now_ms) {
  Heard h;
  h.player = offer.player_number;
  h.id = offer.offer_id;
  h.game = offer.game_id;
  h.saved_ms = now_ms - static_cast<std::int64_t>(offer.age_s) * 1000;
  h.size = offer.total_size;
  h.crc = offer.crc32;
  h.base = offer.base_crc32;
  h.led = offer.led;
  h.gold_own = offer.gold_own;
  for (Heard& o : heard_) {
    if (o.player != h.player || o.crc != h.crc || o.game != h.game) continue;
    o = h;
    return false;
  }
  if (heard_.size() >= kMaxHeard) return false;
  heard_.push_back(h);
  return true;
}

std::vector<GroupOffer> OfferBook::rows(const fs::path& store, const std::string& game, const PlayedBase& base,
                                        std::string_view seeds, std::int64_t hosting_ms,
                                        std::span<const HostedSpan> hosted) const {
  std::vector<GroupOffer> out;
  const std::uint64_t number = game_number(game);
  if (number == 0) return out;
  for (const Heard& h : heard_) {
    if (h.game != number || h.takes >= kMaxTakes || h.saved_ms >= hosting_ms) continue;
    constexpr std::int64_t kSlackMs = std::chrono::milliseconds(kOfferNewer).count();
    if (std::any_of(hosted.begin(), hosted.end(), [&](const HostedSpan& s) {
          return h.saved_ms >= s.from_ms && h.saved_ms < s.to_ms + kSlackMs;
        })) {
      continue;
    }
    GroupOffer offer;
    if (!newer_than(base, h.base, h.saved_ms, offer)) continue;
    offer.save.dir = store / game / hex8(h.crc);
    const auto same = std::find_if(out.begin(), out.end(), [&](const GroupOffer& o) { return o.save.dir == offer.save.dir; });
    if (same != out.end()) {
      same->from.push_back(h.player);
      same->save.tag.gold_own = same->save.tag.gold_own || h.gold_own;
      continue;
    }
    offer.from = {h.player};
    offer.save.tag.game = game;
    offer.save.tag.base = h.base;
    offer.save.tag.wrote = h.base;
    offer.save.tag.saved_ms = offer.save.tag.written_ms = h.saved_ms;
    if (h.led) offer.save.tag.led_ms = h.saved_ms - 1;
    offer.save.tag.gold_own = h.gold_own;
    offer.save.tag.seeds = std::string(seeds);   // (the guest offers only one of the session's)
    out.push_back(std::move(offer));
  }
  std::stable_sort(out.begin(), out.end(), [](const GroupOffer& a, const GroupOffer& b) {
    return a.save.tag.saved_ms > b.save.tag.saved_ms;
  });
  return out;
}

OfferBook::Heard* OfferBook::heard(std::uint8_t player, std::uint32_t id) {
  for (Heard& h : heard_) {
    if (h.player == player && h.id == id) return &h;
  }
  return nullptr;
}

std::optional<proto::SaveOfferAnswer> OfferBook::take(const GroupOffer& offer, std::uint64_t now_us) {
  getting_.reset();
  bytes_.clear();
  for (Heard& h : heard_) {
    if (h.takes >= kMaxTakes || h.game != game_number(offer.save.tag.game) || hex8(h.crc) != offer.id()) continue;
    ++h.takes;
    getting_ = Getting{};  // (not emplace(): clang 18 has no default constructor for it there)
    getting_->player = h.player;
    getting_->id = h.id;
    getting_->last_us = now_us;
    return proto::SaveOfferAnswer{h.player, h.id, proto::SaveAnswer::take};
  }
  return std::nullopt;
}

std::vector<proto::SaveOfferAnswer> OfferBook::keep(const GroupOffer& offer) const {
  std::vector<proto::SaveOfferAnswer> out;
  const std::uint64_t game = game_number(offer.save.tag.game);
  for (const Heard& h : heard_) {
    if (h.game == game && hex8(h.crc) == offer.id()) out.push_back({h.player, h.id, proto::SaveAnswer::keep});
  }
  return out;
}

OfferBook::Got OfferBook::once_more(std::uint64_t now_us, proto::SaveOfferAnswer& answer) {
  Heard* h = heard(getting_->player, getting_->id);
  if (h != nullptr && h->takes < kMaxTakes) {
    ++h->takes;
    getting_->last_us = now_us;
    getting_->in = Assembler{};
    answer = {h->player, h->id, proto::SaveAnswer::take};
    return Got::again;
  }
  std::erase_if(heard_, [&](const Heard& o) { return o.player == getting_->player && o.id == getting_->id; });
  getting_.reset();
  return Got::failed;
}

OfferBook::Got OfferBook::part(const proto::SavePart& part, std::uint64_t now_us, proto::SaveOfferAnswer& answer) {
  if (!getting_ || part.reason != proto::SaveReason::offered || part.player_number != getting_->player) return Got::nothing;
  const Heard* h = heard(getting_->player, getting_->id);
  if (h == nullptr || part.crc32 != h->crc || part.total_size != h->size) return Got::nothing;   // (another one's)
  switch (getting_->in.add(part, getting_->player)) {
  case Assembler::Result::refused:
    return Got::nothing;
  case Assembler::Result::partial:
    getting_->last_us = now_us;
    return Got::nothing;
  case Assembler::Result::bad_crc:
    return once_more(now_us, answer);
  case Assembler::Result::complete:
    break;
  }
  bytes_ = getting_->in.take();
  const std::uint32_t crc = h->crc;
  const std::uint64_t game = h->game;
  std::erase_if(heard_, [&](const Heard& o) { return o.crc == crc && o.game == game; });
  getting_.reset();
  return Got::whole;
}

OfferBook::Got OfferBook::wait(std::uint64_t now_us, proto::SaveOfferAnswer& answer) {
  if (!getting_ || now_us < getting_->last_us + kPartWaitUs) return Got::nothing;
  return once_more(now_us, answer);
}

OfferBook::Got OfferBook::left(std::uint8_t player) {
  std::erase_if(heard_, [&](const Heard& h) { return h.player == player; });
  if (!getting_ || getting_->player != player) return Got::nothing;
  getting_.reset();
  return Got::failed;
}

void OfferBook::clear() {
  heard_.clear();
  getting_.reset();
  bytes_.clear();
}

bool store_offered(const GroupOffer& offer, std::span<const std::uint8_t> packed, std::string& why) {
  auto slot = unpack(packed);
  if (!slot) return why = "it is not a save slot", false;
  const PackedSlot copy{std::move(*slot), crc32(packed)};
  if (hex8(copy.crc) != offer.id()) return why = "it is not the save that was offered", false;
  if (const auto there = packed_slot(offer.save.dir); there && there->crc == copy.crc && load_group_tag(offer.save.dir)) return true;
  return store_copy(offer.save.dir, copy, offer.save.tag, why);
}

void forget_group_save(const KeptSave& copy, const fs::path& coop_dir) {
  if (const auto newest = is_coop_dir(coop_dir) ? newest_slot(coop_dir) : std::nullopt) {
    if (const auto crc = slot_crc(*newest); crc && hex8(*crc) == copy.dir.filename().string()) drop_group_tag(coop_dir);
  }
  std::error_code ec;
  fs::remove_all(copy.dir, ec);
}

}  // namespace coop::host::save
