// SPDX-License-Identifier: MIT
// squadala-steam-link: a separate program, MIT-licensed (steam_link/LICENSE), not part of the GPL co-op code.
#include "udp_steam.hpp"

#include <chrono>
#include <cstdlib>
#include <cstring>

namespace sqsl {

namespace {
constexpr std::size_t kHeader = 9;   // u64 from (little-endian), u8 channel

bool read_number(const char* s, std::uint64_t max, std::uint64_t& out) {
  if (s == nullptr || *s == '\0') return false;
  std::uint64_t v = 0;
  for (; *s != '\0'; ++s) {
    if (*s < '0' || *s > '9') return false;
    const std::uint64_t d = static_cast<std::uint64_t>(*s - '0');
    if (v > (max - d) / 10) return false;
    v = v * 10 + d;
  }
  out = v;
  return true;
}
}  // namespace

bool fake_steam_wanted(const std::function<const char*(const char*)>& env, FakeSteamConfig& out) {
  const char* test = env("OOT_COOP_TEST");
  if (test == nullptr || std::strcmp(test, "1") != 0) return false;
  std::uint64_t id = 0, base = 47000, delay = 0;
  if (!read_number(env("OOT_COOP_FAKE_STEAM_ID"), ~std::uint64_t{0}, id) || id == 0) return false;
  if (const char* b = env("OOT_COOP_FAKE_STEAM_BASE"); b != nullptr && (!read_number(b, 64535, base) || base == 0)) {
    return false;
  }
  if (const char* d = env("OOT_COOP_FAKE_STEAM_DELAY_MS"); d != nullptr && !read_number(d, 60000, delay)) return false;
  out.id = id;
  out.base_port = static_cast<std::uint16_t>(base);
  out.delay_ms = delay;
  return true;
}

UdpSteam::UdpSteam(FakeSteamConfig config) : config_(std::move(config)) {}

bool UdpSteam::open(std::string& why) { return sock_.open(port_of(config_.id), why); }

std::uint16_t UdpSteam::port_of(SteamId id) const {
  return static_cast<std::uint16_t>(config_.base_port + id % 1000);
}

std::uint64_t UdpSteam::now() const {
  if (config_.now_ms) return config_.now_ms();
  return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                        std::chrono::steady_clock::now().time_since_epoch())
                                        .count());
}

void UdpSteam::pump() {
  const std::uint64_t t = now();
  while (!out_.empty() && out_.front().due <= t) {
    const Held& h = out_.front();
    std::vector<std::uint8_t> d(kHeader);
    for (int i = 0; i < 8; ++i) d[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(config_.id >> (8 * i));
    d[8] = static_cast<std::uint8_t>(h.channel);
    d.insert(d.end(), h.data.begin(), h.data.end());
    sock_.send_to(port_of(h.peer), d.data(), d.size());
    out_.pop_front();
  }
  std::uint8_t buf[4096];
  std::uint16_t from = 0;
  for (int n = 0; n < 256; ++n) {
    const int size = sock_.receive(buf, sizeof buf, from);
    if (size == -1) break;
    if (size < static_cast<int>(kHeader)) continue;
    SteamId peer = 0;
    for (int i = 0; i < 8; ++i) peer |= static_cast<SteamId>(buf[i]) << (8 * i);
    if (peer == 0 || from != port_of(peer)) continue;   // (a member speaks from its own port only)
    in_.push_back(Held{t + config_.delay_ms, peer, buf[8], std::vector<std::uint8_t>(buf + kHeader, buf + size)});
  }
}

void UdpSteam::poll(std::vector<SteamEvent>& out) {
  pump();
  const std::uint64_t t = now();
  for (const Held& h : in_) {
    if (h.due > t) break;
    if (!talked_.count(h.peer) && !accepted_.count(h.peer) && asked_.insert(h.peer).second) {
      events_.push_back({SteamEvent::Kind::kSessionRequest, true, h.peer});
    }
  }
  out.insert(out.end(), events_.begin(), events_.end());
  events_.clear();
}

bool UdpSteam::send(SteamId peer, int channel, const void* data, std::size_t size, bool) {
  talked_.insert(peer);
  const auto* d = static_cast<const std::uint8_t*>(data);
  out_.push_back(Held{now(), peer, channel, std::vector<std::uint8_t>(d, d + size)});   // (the delay: on arrival)
  pump();
  return true;
}

void UdpSteam::receive(int channel, std::vector<SteamMessage>& out, int max) {
  pump();
  const std::uint64_t t = now();
  for (auto it = in_.begin(); it != in_.end() && static_cast<int>(out.size()) < max;) {
    if (it->due > t) break;
    if (it->channel != channel || (!talked_.count(it->peer) && !accepted_.count(it->peer))) {
      ++it;   // another channel, or held until accepted
      continue;
    }
    out.push_back({it->peer, std::move(it->data)});
    it = in_.erase(it);
  }
}

void UdpSteam::accept(SteamId peer) { accepted_.insert(peer); }

void UdpSteam::close(SteamId peer) {
  accepted_.erase(peer);
  talked_.erase(peer);
  asked_.erase(peer);
  std::erase_if(in_, [peer](const Held& h) { return h.peer == peer; });
}

void UdpSteam::create_lobby(LobbyType, int) {
  lobby_ = 0x0186000000000000ull | (config_.id & 0xffffffffull);
  events_.push_back({SteamEvent::Kind::kLobbyCreated, true, lobby_});
}

void UdpSteam::join_lobby(SteamId lobby) { events_.push_back({SteamEvent::Kind::kLobbyEntered, false, lobby}); }

bool UdpSteam::set_lobby_data(SteamId lobby, const std::string& key, const std::string& value) {
  if (lobby != lobby_) return false;
  lobby_data_[key] = value;
  return true;
}

std::string UdpSteam::lobby_data(SteamId lobby, const std::string& key) {
  if (lobby != lobby_) return {};
  const auto it = lobby_data_.find(key);
  return it == lobby_data_.end() ? std::string() : it->second;
}

}  // namespace sqsl
