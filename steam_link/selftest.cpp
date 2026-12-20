// SPDX-License-Identifier: MIT
// squadala-steam-link: a separate program, MIT-licensed (steam_link/LICENSE), not part of the GPL co-op code.
#include "selftest.hpp"

#include <cstring>
#include <vector>

#include "code.hpp"

namespace sqsl {
namespace {
constexpr std::uint32_t kSizes[3] = {1100, 1200, 1400};

struct Probe {
  std::uint32_t serial;
  std::uint32_t size_index;
  std::uint64_t sent_ms;
};
}  // namespace

int run_selftest(SteamPort& steam, const SelftestConfig& c) {
  const auto print = [&](const std::string& s) {
    if (c.print) c.print(s);
  };
  const bool first = c.code.empty();
  SteamId lobby = 0, other = 0;
  std::vector<SteamEvent> events;
  std::vector<SteamMessage> got;
  const std::uint64_t start = c.now_ms();
  if (first) {
    steam.create_lobby(LobbyType::kInvisible, 2);
  } else {
    const auto id = parse_steam_code(c.code);
    if (!id) {
      print("that is not a self-test code");
      return 1;
    }
    steam.join_lobby(*id);
  }
  steam.set_status("Squadala co-op: Steam self test");
  print("rich presence 'status' set to 'Squadala co-op: Steam self test': ask a friend what Steam shows for you");
  std::uint64_t sent[3] = {}, back[3] = {}, echoed = 0, rtt_total = 0, rtt_count = 0;
  std::uint64_t said_at = start, probe_at = 0;
  std::uint32_t serial = 0;
  std::string relay;
  bool ready = false;
  while (c.now_ms() - start < c.seconds * 1000) {
    const std::uint64_t now = c.now_ms();
    events.clear();
    steam.poll(events);
    for (const SteamEvent& e : events) {
      if (e.kind == SteamEvent::Kind::kLobbyCreated) {
        if (!e.ok) {
          print("FAIL Steam did not make a lobby");
          return 1;
        }
        lobby = e.id;
        steam.set_lobby_data(lobby, kSelftestTag, "1");
        print("self-test code " + steam_code(lobby) + " : on the other PC run  squadala-steam-link --selftest " +
              steam_code(lobby));
      } else if (e.kind == SteamEvent::Kind::kLobbyEntered) {
        if (!e.ok || steam.lobby_data(e.id, kSelftestTag) != "1") {
          print("FAIL that code is not an open self-test lobby");
          return 1;
        }
        lobby = e.id;
        other = steam.lobby_owner(lobby);
        ready = true;
        print("in the lobby; probing the other PC through Steam's relays");
      } else if (e.kind == SteamEvent::Kind::kSessionRequest) {
        if (lobby != 0 && steam.lobby_member(lobby, e.id)) {
          steam.accept(e.id);
          other = e.id;
          print("the other PC is here");
        }
      }
    }
    got.clear();
    steam.receive(kSelftestChannel, got, 64);
    for (const SteamMessage& m : got) {
      if (m.peer != other || m.data.size() < sizeof(Probe)) continue;
      if (first) {
        ++echoed;
        steam.send(m.peer, kSelftestChannel, m.data.data(), m.data.size(), false);
      } else {
        Probe p;
        std::memcpy(&p, m.data.data(), sizeof p);
        if (p.size_index < 3 && m.data.size() == kSizes[p.size_index]) {
          ++back[p.size_index];
          rtt_total += now - p.sent_ms;
          ++rtt_count;
        }
      }
    }
    if (!first && ready && now - probe_at >= 100) {
      probe_at = now;
      Probe p{++serial, serial % 3, now};
      std::vector<std::uint8_t> data(kSizes[p.size_index], 0x5A);
      std::memcpy(data.data(), &p, sizeof p);
      steam.send(other, kSelftestChannel, data.data(), data.size(), false);
      ++sent[p.size_index];
    }
    if (now - said_at >= 5000) {
      said_at = now;
      if (c.relay_state) relay = c.relay_state();
      if (first) {
        print("relay " + relay + " | echoed " + std::to_string(echoed) + " probes");
      } else {
        std::string line = "relay " + relay + " | round trip " +
                           (rtt_count ? std::to_string(rtt_total / rtt_count) + " ms" : std::string("-"));
        for (int i = 0; i < 3; ++i) {
          line += " | " + std::to_string(kSizes[i]) + " B sent " + std::to_string(sent[i]) + " back " +
                  std::to_string(back[i]);
        }
        print(line);
      }
    }
    if (c.wait) c.wait();
  }
  steam.clear_status();
  if (lobby != 0) steam.leave_lobby(lobby);
  if (first) return 0;
  const bool ok = back[0] + back[1] > 0;
  print(ok ? "SELFTEST OK: probes went through Steam's relays (no address of the other PC was used or shown)"
           : "SELFTEST FAIL: no probe came back");
  return ok ? 0 : 1;
}

}  // namespace sqsl
