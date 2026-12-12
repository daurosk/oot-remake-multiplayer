#include "coop/host/save_transfer.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cstring>
#include <fstream>
#include <iterator>
#include <mutex>
#include <system_error>
#include <utility>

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
    if (!out) return false;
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

Assembler::Result Assembler::add(const proto::SavePart& part, std::uint8_t host_number) {
  if (host_number == 0 || part.player_number != host_number) return Result::refused;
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

std::vector<Planner::Send> Planner::due(std::optional<Time> newest, std::uint64_t now_us) {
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
  // A round: its asks wait for the save asked for, until the time limit (then the save on disk, as before).
  bool fresh = false;
  if (round_) {
    fresh = *newest > round_->since;
    const bool cooled = round_->cooled.has_value();
    if (!fresh && cooled) {   // (row 583: the save that started the game's cooldown, if it is that recent)
      fresh = *newest >= *round_->cooled - std::chrono::microseconds(kRecentSaveUs);
    }
    const std::uint64_t waited = now_us - round_->start_us;
    if (!fresh && !cooled && !round_->off) {
      if (waited < kFreshSaveUs) return out;
      if (round_->will_save && waited < kFreshSaveCapUs) return out;   // (row 600/620: the game saves soon)
    }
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
    out.push_back({p, proto::SaveReason::join, false, fresh || fresh_owed_.count(p) != 0});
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
  if (a.received() == 0 && s.last_part_us <= s.asked_us) return true;  // (nothing at all came)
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
}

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
  if (!is_coop_dir(p)) return p;
  const std::string name = p.filename().string();
  return p.parent_path() / name.substr(0, name.size() - kCoopSuffix.size());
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

std::string_view supplies_text(StartSupplies level) {
  switch (level) {
    case StartSupplies::off: return "off";
    case StartSupplies::ammo: return "ammo";
    case StartSupplies::ammo_potion: return "ammo+potion";
  }
  return "?";
}

WriteResult write_coop_save(const fs::path& coop_dir, const SaveSlot& host_slot, const fs::path& own_dir,
                            int* own_kept, const std::function<void(std::vector<std::uint8_t>&)>& fix,
                            StartSupplies supplies, std::vector<OwnValue>* given) {
  if (own_kept != nullptr) *own_kept = -1;
  if (given != nullptr) given->clear();
  if (!is_coop_dir(coop_dir) || is_coop_dir(own_dir) || host_slot.files.empty()) return WriteResult::not_coop;
  std::error_code ec;
  if (fs::equivalent(coop_dir, own_dir, ec)) return WriteResult::not_coop;
  fs::create_directories(coop_dir, ec);
  if (ec) return WriteResult::failed;
  // Row 249: the guest's own values (from the slot there now, else as kept at the last clear) in the host's save.
  // Row 328: none kept yet (the first join here): a new player's values, never the host's wallet, bags and bottles.
  keep_own_values(coop_dir);
  SaveSlot slot = host_slot;
  const auto kept = kept_values(coop_dir);
  const auto extras = extra_own_values();
  std::optional<std::string> trusted_text;
  for (auto& f : slot.files) {
    if (f.name != kSlotFiles[0]) continue;
    std::vector<OwnValue> own = kept ? kept->values : new_player_values(f.bytes, supplies);
    // (join with items: row 328's start, to tell what the level raised; read before our values go in)
    const std::vector<OwnValue> plain =
        !kept && given != nullptr && supplies != StartSupplies::off ? new_player_values(f.bytes) : std::vector<OwnValue>{};
    if (!extras.empty()) {
      // Row 519 (3.5): Character Select's saved values (the pick, its options) are each player's own too. From the
      // kept file when it vouches for them (head 2); else (a first join here, or a slot from before this fix, which
      // holds the host's) from our own solo save; neither has the pick: Link (0), never the host's pick.
      own = item_values(own, extras);
      std::vector<OwnValue> mine;
      if (kept && kept->trusted) {
        for (const auto& v : kept->values) {
          if (is_extra(extras, v.hash)) mine.push_back(v);
        }
      } else if (const auto solo = newest_slot(own_dir)) {
        if (const auto bytes = read_file(*solo / std::string(kSlotFiles[0]))) mine = read_extra_values(*bytes, extras);
      }
      static const std::uint32_t pick = flag_hash("CharacterMenu_SelectedCharacter");
      const bool has_pick = std::any_of(mine.begin(), mine.end(), [](const OwnValue& v) { return v.hash == pick; });
      if (is_extra(extras, pick) && !has_pick) mine.push_back({pick, 0});
      own.insert(own.end(), mine.begin(), mine.end());
    }
    const int n = put_own_values(f.bytes, own);
    if (own_kept != nullptr) *own_kept = kept ? n : -1;
    if (!plain.empty()) {
      // (a value the level raised AND the save took: a bottle the save does not have keeps its old content, not ours)
      given->clear();
      const std::vector<OwnValue> now = read_own_values(f.bytes);
      for (const auto& v : own) {
        const auto was = std::find_if(plain.begin(), plain.end(), [&](const OwnValue& p) { return p.hash == v.hash; });
        const auto is = std::find_if(now.begin(), now.end(), [&](const OwnValue& p) { return p.hash == v.hash; });
        if (was != plain.end() && was->value != v.value && is != now.end() && is->value == v.value) given->push_back(v);
      }
    }
    // Rows 239-241: the save put right (a pick with no model here -> Link) after our own values are in (3.5(3)).
    if (fix) fix(f.bytes);
    // (row 519 3.5: the kept file vouches for the extras only once every slot holds them: written after the slots)
    if (!extras.empty()) trusted_text = own_values_text(read_own_values(f.bytes), true);
  }
  // The player's own settings, so the game does not start as on a new console.
  for (const char* name : {"option.sav", "account.sav"}) {
    const fs::path to = coop_dir / name;
    if (fs::exists(to, ec)) continue;
    const fs::path from = own_dir / name;
    if (fs::is_regular_file(from, ec)) fs::copy_file(from, to, ec);
  }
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
    const fs::path dir = coop_dir / name;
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
    // Whole, then in place: slot_NN is the old slot or the new one, never half of one. The old one is moved to
    // slot_NN.old first and put back if the new one cannot go in (a file the game holds open on Windows).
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
    if (!ok) return WriteResult::failed;
    if (had_old) fs::remove_all(old, rec);
  }
  // From now on every co-op slot descends from a write that put our own extras: the kept file vouches for them (head 2).
  // Only now: a slot write that failed above puts the old slot back (the host's pick, from an older build), which a
  // head-2 file would make trusted at the next join (review-fix-519-c1 CHANGE 1).
  if (trusted_text) {
    write_file(coop_dir / std::string(kOwnValuesFile),
               std::span(reinterpret_cast<const std::uint8_t*>(trusted_text->data()), trusted_text->size()));
  }
  return WriteResult::written;
}

int clear_coop_slots(const fs::path& coop_dir) {
  if (!is_coop_dir(coop_dir)) return -1;
  std::error_code ec;
  if (!fs::is_directory(coop_dir, ec)) return 0;
  keep_own_values(coop_dir);  // (row 249: the guest's own values outlive its slots)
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
  return n;
}

PendingStep pending_step(bool slot_in, bool title_up, bool in_game) {
  return slot_in && title_up && !in_game ? PendingStep::go : PendingStep::keep;
}

bool old_coop_first(bool pending, bool title_up, bool in_game, bool on_pending_dir) {
  return pending && title_up && !in_game && on_pending_dir;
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

bool home_due(bool on_coop_dir, bool title_menu, bool in_game, bool held) {
  return on_coop_dir && title_menu && !in_game && !held;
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

int put_own_values(std::vector<std::uint8_t>& progress, std::span<const OwnValue> own) {
  static const std::uint32_t life_hash = flag_hash("PlayerStatus.Life");
  const auto extras = extra_own_values();
  int n = 0;
  for (const auto& v : own) {
    if (is_extra(extras, v.hash)) {  // (row 519 3.5: written where the host's save has it, as the type it has there)
      const auto at = extra_value_at(progress, v.hash);
      if (!at) continue;
      for (std::size_t i = 0; i < 4; ++i) progress[at->offset + i] = static_cast<std::uint8_t>(v.value >> (8 * i));
      ++n;
      continue;
    }
    const ItemFlag* f = find_item(v.hash);
    if (f == nullptr || !per_player_value(*f)) continue;  // (only per-player values, whatever the file says)
    const auto at = save_value_at(progress, v.hash);
    if (!at) continue;
    std::uint32_t value = v.value;
    const auto limit = std::find_if(own_limits().begin(), own_limits().end(),
                                    [&](const OwnLimit& l) { return l.value == v.hash; });
    if (limit != own_limits().end()) {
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

std::vector<OwnValue> new_player_values(std::span<const std::uint8_t> progress, StartSupplies supplies) {
  static const std::uint32_t life = flag_hash("PlayerStatus.Life"), max_life = flag_hash("PlayerStatus.MaxLife");
  static const std::uint32_t mp = flag_hash("PlayerStatus.MP"), mp_max = flag_hash("PlayerStatus.MPMax");
  // An empty bottle's BottleItem: the Enum value "Empty" (murmur3 0xbe69de49, what every bottle of a save with no
  // bottle content holds).
  static const std::uint32_t empty = flag_hash("Empty");
  // Join with items: the BottleItem Enum value "RedPotion" (GameDataList's value list for BottleItem: 0xeaba6067).
  static const std::uint32_t red_potion = flag_hash("RedPotion");
  // The ammo a level fills (each with its capacity in own_limits; never rupees, Bombchus or Magic Beans).
  static const std::array<std::uint32_t, 5> ammo{
      flag_hash("PouchData.Item_Arrow_Normal.StockNum"), flag_hash("PouchData.Item_DekuSeed.StockNum"),
      flag_hash("PouchData.Item_Bomb.StockNum"), flag_hash("PouchData.Item_DekuStick.StockNum"),
      flag_hash("PouchData.Item_DekuNut.StockNum")};
  const auto full = [&](std::uint32_t hash) -> std::uint32_t {  // as much as this save's capacity (0: none, unread)
    const auto limit = std::find_if(own_limits().begin(), own_limits().end(),
                                    [&](const OwnLimit& l) { return l.value == hash; });
    if (limit == own_limits().end() || limit->cap == 0) return 0;
    const auto cap = save_value_at(progress, limit->cap, kSaveTypeInt);
    if (!cap) return 0;
    return static_cast<std::uint32_t>(std::max<std::int32_t>(0, static_cast<std::int32_t>(get_u32(progress, cap->offset))));
  };
  // The potion's bottle: the first (A..E, own_limits' order) whose IsValid this save has true.
  std::uint32_t potion_in = 0;
  if (supplies == StartSupplies::ammo_potion) {
    for (const auto& l : own_limits()) {
      if (l.needs == 0) continue;
      const auto valid = save_value_at(progress, l.needs, kSaveTypeBool);
      if (valid && get_u32(progress, valid->offset) != 0) {
        potion_in = l.value;
        break;
      }
    }
  }
  const bool fill = supplies == StartSupplies::ammo || supplies == StartSupplies::ammo_potion;
  std::vector<OwnValue> out;
  for (const auto& f : item_flags()) {
    if (!per_player_value(f) || !save_value_at(progress, f.hash)) continue;
    if (f.hash == life || f.hash == mp) {
      // Full: as much as this save's (shared) MaxLife / MPMax; nothing when that cannot be read.
      const auto most = save_value_at(progress, f.hash == life ? max_life : mp_max, kSaveTypeInt);
      if (most) out.push_back({f.hash, get_u32(progress, most->offset)});
    } else if (f.kind == proto::FlagKind::uint32 && f.name.ends_with(".BottleItem")) {
      out.push_back({f.hash, potion_in != 0 && f.hash == potion_in ? red_potion : empty});
    } else if (fill && std::find(ammo.begin(), ammo.end(), f.hash) != ammo.end()) {
      out.push_back({f.hash, full(f.hash)});
    } else {
      out.push_back({f.hash, 0});  // rupees and every ammo count (Bombchus and Magic Beans at every level)
    }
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

}  // namespace coop::host::save
