// SPDX-License-Identifier: MIT
// squadala-steam-link: a separate program, MIT-licensed (steam_link/LICENSE), not part of the GPL co-op code.
// squadala-steam-link --control <port> [--dll <path>] [--guest-port <port>]
//   The game's module starts it: control lines over 127.0.0.1 UDP to and from the game's <port> (README.md).
// squadala-steam-link --selftest [<code>] [--dll <path>] [--seconds <n>]
//   Phase 0's check by hand on two PCs with Steam open.
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <vector>
#include <memory>
#include <string>
#include <thread>

#ifdef _WIN32
#include <windows.h>
#include <timeapi.h>
#endif

#include "find_dll.hpp"
#include "link.hpp"
#include "selftest.hpp"
#include "steam_flat.hpp"
#include "udp.hpp"
#include "udp_steam.hpp"

namespace {

std::uint64_t now_ms() {
  return static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
          .count());
}

void err(const std::string& s) { std::fprintf(stderr, "squadala-steam-link: %s\n", s.c_str()); }

constexpr const char* kPrefix = "SQSL 1 ";
constexpr std::uint64_t kAliveMs = 15000;

// The link's loop: control lines in, Link::step, the relay state each second, quit when the game goes quiet.
int run_link(sqsl::SteamPort& steam, sqsl::Udp& control, std::uint16_t control_port, std::uint16_t guest_port,
             const std::function<void(const std::string&)>& say, const std::function<std::string()>& relay_state,
             std::vector<const sqsl::Udp*> more) {
  sqsl::LinkConfig config;
  config.say = say;
  config.log = err;
  config.now_ms = now_ms;
  config.guest_port = guest_port;
  sqsl::Link link(steam, config);
  std::uint64_t alive = now_ms(), relay_said = 0;
  std::string relay;
  char buf[2048];
  while (!link.done()) {
    std::vector<const sqsl::Udp*> wait = link.sockets();
    wait.push_back(&control);
    wait.insert(wait.end(), more.begin(), more.end());
    sqsl::wait_readable(wait, 1);
    std::uint16_t from = 0;
    for (int n = 0; n < 16; ++n) {
      const int size = control.receive(buf, sizeof buf, from);
      if (size == -1) break;
      if (size < 0 || from != control_port) continue;   // only the game that started this program
      std::string line(buf, static_cast<std::size_t>(size));
      if (line.rfind(kPrefix, 0) != 0) continue;
      line.erase(0, std::char_traits<char>::length(kPrefix));
      alive = now_ms();
      if (line != "ALIVE") link.command(line);
    }
    link.step();
    const std::uint64_t t = now_ms();
    if (t - relay_said >= 1000) {
      relay_said = t;
      const std::string state = relay_state();
      if (state != relay) {
        relay = state;
        say("RELAY " + relay);
      }
    }
    if (t - alive > kAliveMs) {
      err("the game went quiet: quitting");
      link.command("QUIT");
    }
  }
  return 0;
}

int usage() {
  std::fprintf(stderr,
               "usage: squadala-steam-link --control <port> [--dll <path>] [--guest-port <port>]\n"
               "       squadala-steam-link --selftest [<code>] [--dll <path>] [--seconds <n>]\n");
  return 2;
}

}  // namespace

int main(int argc, char** argv) {
  std::string dll, code;
  unsigned long control_port = 0, guest_port = 0, seconds = 120;
  bool selftest = false;
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    const bool more = i + 1 < argc;
    if (a == "--control" && more) control_port = std::strtoul(argv[++i], nullptr, 10);
    else if (a == "--guest-port" && more) guest_port = std::strtoul(argv[++i], nullptr, 10);
    else if (a == "--dll" && more) dll = argv[++i];
    else if (a == "--seconds" && more) seconds = std::strtoul(argv[++i], nullptr, 10);
    else if (a == "--selftest") {
      selftest = true;
      if (more && argv[i + 1][0] != '-') code = argv[++i];
    } else return usage();
  }
  if (!selftest && (control_port == 0 || control_port > 65535 || guest_port > 65535)) return usage();
#ifdef _WIN32
  timeBeginPeriod(1);   // 1 ms waits, not 15.6 ms: the tunnel's added delay stays about 1 ms
#endif
  std::string why;
  if (!sqsl::net_start(why)) {
    err(why);
    return 1;
  }
  sqsl::Udp control;
  const auto say = [&](const std::string& line) {
    const std::string text = kPrefix + line;
    if (control.is_open()) control.send_to(static_cast<std::uint16_t>(control_port), text.data(), text.size());
    err(line);
  };
  if (!selftest && !control.open(0, why)) {
    err(why);
    return 1;
  }
  // A fake Steam over 127.0.0.1 UDP (udp_steam.hpp): only with OOT_COOP_TEST=1 and a fake member id (a two-game run on
  // one PC); never for the self test.
  sqsl::FakeSteamConfig fake;
  if (!selftest && sqsl::fake_steam_wanted([](const char* name) { return std::getenv(name); }, fake)) {
    sqsl::UdpSteam udp_steam(fake);
    if (!udp_steam.open(why)) {
      say("FAIL fake Steam: " + why);
      return 1;
    }
    say("STEAM on");
    err("fake Steam (OOT_COOP_TEST): member " + std::to_string(fake.id) + ", delay " + std::to_string(fake.delay_ms) + " ms");
    return run_link(udp_steam, control, static_cast<std::uint16_t>(control_port), static_cast<std::uint16_t>(guest_port),
                    say, [] { return std::string("fake"); }, {&udp_steam.socket()});
  }
  if (dll.empty()) dll = sqsl::find_steam_library();
  if (dll.empty()) {
    const std::string w = std::string("no ") + sqsl::steam_library_name() +
                          " next to this program and no Spacewar installed (steam://install/480)";
    if (selftest) err(w); else say("FAIL " + w);
    return 1;
  }
  auto steam = sqsl::FlatSteam::open(dll, why);
  if (!steam) {
    if (selftest) err(why); else say("FAIL " + why);
    return 1;
  }
  if (selftest) {
    sqsl::SelftestConfig c;
    c.code = code;
    c.seconds = seconds;
    c.print = [](const std::string& s) { std::printf("%s\n", s.c_str()); std::fflush(stdout); };
    c.now_ms = now_ms;
    c.wait = [] { std::this_thread::sleep_for(std::chrono::milliseconds(1)); };
    c.relay_state = [&] { return steam->relay_state(); };
    std::printf("Steam library: %s\n", dll.c_str());
    return sqsl::run_selftest(*steam, c);
  }
  say("STEAM on");
  return run_link(*steam, control, static_cast<std::uint16_t>(control_port), static_cast<std::uint16_t>(guest_port), say,
                  [&steam] { return steam->relay_state(); }, {});
}
