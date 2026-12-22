// coop_test: the stage 0 test tool (docs/plan.md, stage 1 step 0, items 5
// and 6; docs/soak.md says how to run it). Runs the real server and test
// clients in one process, or only one of the two, and reports what the
// traffic did.

#include <algorithm>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <enet/enet.h>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <timeapi.h>
#endif

#include "enet_server.hpp"
#include "options.hpp"
#include "probe.hpp"
#include "test_link.hpp"

namespace {

using namespace coop::test_tool;
using Clock = std::chrono::steady_clock;

constexpr std::uint32_t kDrainMs = 1000;    // after the last send, for what is in flight
constexpr std::uint32_t kGoodbyeMs = 200;   // after stop(), for the goodbyes to go out

std::atomic<bool> g_stop{false};

void on_signal(int) { g_stop = true; }

double seconds_since(Clock::time_point start) {
  return std::chrono::duration<double>(Clock::now() - start).count();
}

void print_server(const coop::server::EnetServer& server) {
  const coop::server::Stats& s = server.session().stats();
  std::printf("server: players %zu, relayed %llu, dropped %llu, rate limited %llu\n",
              server.session().player_count(), static_cast<unsigned long long>(s.relayed),
              static_cast<unsigned long long>(s.dropped()),
              static_cast<unsigned long long>(s.rate_limited));
}

void print_loop(const Spread& loop_ms) {
  std::printf("loop: pass every min %.3f avg %.3f max %.3f ms (%llu passes)\n", loop_ms.min,
              loop_ms.avg(), loop_ms.max, static_cast<unsigned long long>(loop_ms.count));
  std::fflush(stdout);
}

// Reliable messages a local sender sent to `receiver` that never came: the
// gaps inside what arrived are counted by the receiver itself; this adds the
// ones after the last that arrived. Only meaningful once the traffic drained.
std::uint64_t trailing_lost(const Probe& receiver,
                            const std::vector<std::unique_ptr<Probe>>& probes) {
  std::uint64_t lost = 0;
  for (const auto& sender : probes) {
    if (sender.get() == &receiver || sender->number() == 0) continue;
    auto sent = sender->last_reliable_sent();
    auto got = receiver.last_reliable_from(sender->number());
    if (sent && got && *sent > *got) lost += *sent - *got;
  }
  return lost;
}

void print_report(const char* title, Clock::time_point start,
                  const std::vector<std::unique_ptr<Probe>>& probes,
                  const coop::server::EnetServer* server, bool final_report) {
  std::printf("== coop_test %s report at %.1f s ==\n", title, seconds_since(start));
  for (const auto& probe : probes) {
    probe->print(stdout, final_report ? trailing_lost(*probe, probes) : 0);
  }
  if (server != nullptr) print_server(*server);
  std::fflush(stdout);
}

// The final verdict; prints why it failed.
bool passed(const std::vector<std::unique_ptr<Probe>>& probes) {
  bool ok = true;
  auto fail = [&ok](const std::string& why) {
    std::printf("fail: %s\n", why.c_str());
    ok = false;
  };
  for (const auto& probe : probes) {
    const std::string who = "client \"" + probe->config().nickname + "\"";
    if (probe->refused()) {
      fail(who + " was refused");
      continue;
    }
    if (probe->client().state() != coop::net::State::connected) {
      fail(who + " is not connected at the end");
    }
    if (probe->disconnects() != 0) fail(who + " was dropped and had to reconnect");
    const std::uint64_t lost = probe->reliable().lost + trailing_lost(*probe, probes);
    if (lost != 0) fail(who + " lost " + std::to_string(lost) + " reliable messages");
    for (const auto& other : probes) {
      if (other.get() == probe.get() || other->number() == 0) continue;
      const auto& heard = probe->heard_from();
      if (std::find(heard.begin(), heard.end(), other->number()) == heard.end()) {
        fail(who + " never heard from \"" + other->config().nickname + "\"");
      }
    }
  }
  return ok;
}

int run_server_only(const Options& options, coop::server::EnetServer& server) {
  const Clock::time_point start = Clock::now();
  Clock::time_point next_report = start + std::chrono::seconds(options.report_every);
  while (!g_stop) {
    server.service(1);
    const Clock::time_point now = Clock::now();
    if (options.seconds != 0 && now - start >= std::chrono::seconds(options.seconds)) break;
    if (options.report_every != 0 && now >= next_report) {
      next_report += std::chrono::seconds(options.report_every);
      std::printf("== coop_test server report at %.1f s ==\n", seconds_since(start));
      print_server(server);
      std::fflush(stdout);
    }
  }
  std::printf("== coop_test final report at %.1f s ==\n", seconds_since(start));
  print_server(server);
  return 0;
}

int run_clients(const Options& options, coop::server::EnetServer* server) {
  std::vector<std::unique_ptr<Probe>> probes;
  for (int i = 0; i < options.clients; ++i) {
    ProbeConfig config;
    config.host = options.connect_host ? *options.connect_host : "127.0.0.1";
    config.port = options.connect_host ? options.connect_port : server->port();
    config.nickname = options.name + std::to_string(i + 1);
    config.password = options.password;
    config.player_id = options.player_id;
    probes.push_back(std::make_unique<Probe>(config));
    if (!probes.back()->start()) {
      std::fprintf(stderr, "coop_test: client %d could not start ENet\n", i + 1);
      return 1;
    }
  }
  std::printf("coop_test: %d clients to %s:%u for %s, shown %llu ms behind\n", options.clients,
              probes.front()->config().host.c_str(),
              static_cast<unsigned>(probes.front()->config().port),
              options.seconds == 0 ? "until Ctrl+C"
                                   : (std::to_string(options.seconds) + " s").c_str(),
              static_cast<unsigned long long>(coop::presence::Settings{}.show_delay_us / 1000));
  std::fflush(stdout);

  Spread loop_ms;  // time from one pass over everything to the next
  auto step_all = [&](bool sending) {
    if (server != nullptr) server->service(0);
    for (auto& probe : probes) probe->step(sending);
  };

  const Clock::time_point start = Clock::now();
  Clock::time_point next_report = start + std::chrono::seconds(options.report_every);
  Clock::time_point last_pass = start;
  while (!g_stop) {
    step_all(true);
    const Clock::time_point now = Clock::now();
    loop_ms.add(std::chrono::duration<double, std::milli>(now - last_pass).count());
    last_pass = now;
    if (options.seconds != 0 && now - start >= std::chrono::seconds(options.seconds)) break;
    if (options.report_every != 0 && now >= next_report) {
      next_report += std::chrono::seconds(options.report_every);
      print_report("interim", start, probes, server, false);
      print_loop(loop_ms);
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }

  // Let what is in flight arrive before counting it as lost.
  const Clock::time_point drain_end = Clock::now() + std::chrono::milliseconds(kDrainMs);
  while (Clock::now() < drain_end) {
    step_all(false);
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }

  print_report("final", start, probes, server, true);
  print_loop(loop_ms);
  const bool ok = passed(probes);
  std::printf("result: %s\n", ok ? "PASS" : "FAIL");
  std::fflush(stdout);

  for (auto& probe : probes) probe->stop();
  const Clock::time_point goodbye_end = Clock::now() + std::chrono::milliseconds(kGoodbyeMs);
  while (server != nullptr && Clock::now() < goodbye_end) server->service(1);
  return ok ? 0 : 1;
}


// design-sync-smoothness-0152 P0: the link-profile table (--profile). For each profile, a fresh server in this process
// and every client behind its own test line of that profile (server/test_link.hpp: datagrams delayed, jittered on
// their own so they overtake, lost, stalled); the clients draw each other as a game does (each player's own show
// delay from its samples' ages). One markdown row a profile, for the later phases' before/after. On simulated time
// (SimClock, one millisecond a pass): in real time a busy PC's own stalls drowned the line's (lan: 36 % held).
double percentile(std::vector<double> values, double p) {
  if (values.empty()) return 0;
  std::sort(values.begin(), values.end());
  const auto at = static_cast<std::size_t>(p * static_cast<double>(values.size() - 1) + 0.5);
  return values[std::min(at, values.size() - 1)];
}

int run_profiles(const Options& options) {
  const std::uint32_t seconds = options.seconds == 0 ? 60 : options.seconds;
  std::printf("coop_test: %d clients, %u simulated s a profile\n", options.clients, static_cast<unsigned>(seconds));
  std::printf(
      "| profile | shown error p50 / p95 (units) | interpolated / run-on / held %% | largest step ratio | "
      "samples lost / out of order | clock moves, max ms, held ms | datagrams lost / overtaken | connected |\n"
      "|---|---|---|---|---|---|---|---|\n");
  std::fflush(stdout);
  bool ok = true;
  for (const std::string& name : options.profiles) {
    if (g_stop) break;
    const coop::server::LinkProfile* profile = coop::server::find_link_profile(name);
    if (profile == nullptr) return 2;
    coop::server::SimClock clock;
    clock.enet();
    const auto now_us = [&clock] { return clock.ms * 1000u; };
    coop::server::ServerOptions server_options;
    server_options.now_us = now_us;
    server_options.port = 0;
    server_options.bind = 0x7F000001u;
    server_options.session.join_password = options.password;
    server_options.session.seed_gate = false;
    coop::server::EnetServer server(server_options);
    if (!server.start()) {
      std::fprintf(stderr, "coop_test: the server could not listen\n");
      return 1;
    }
    std::vector<std::unique_ptr<coop::server::TestLink>> links;
    std::vector<std::unique_ptr<Probe>> probes;
    for (int i = 0; i < options.clients; ++i) {
      links.push_back(std::make_unique<coop::server::TestLink>(server.port(), [&clock] { return clock.ms; }, *profile,
                                                                static_cast<std::uint32_t>(11 + i)));
      if (!links.back()->ok()) {
        std::fprintf(stderr, "coop_test: a test line could not open its sockets\n");
        return 1;
      }
      ProbeConfig config;
      config.host = "127.0.0.1";
      config.port = links.back()->port();
      config.nickname = options.name + std::to_string(i + 1);
      config.password = options.password;
      config.player_id = options.player_id;
      config.aged_delay = true;
      config.now_us = now_us;
      probes.push_back(std::make_unique<Probe>(config));
      if (!probes.back()->start()) {
        std::fprintf(stderr, "coop_test: client %d could not start ENet\n", i + 1);
        return 1;
      }
    }
    auto pass = [&](bool sending) {
      clock.step();
      clock.enet();
      server.service(0);
      clock.after();
      for (auto& link : links) link->service();
      for (auto& probe : probes) {
        clock.enet();
        probe->step(sending);
        clock.after();
      }
      for (auto& link : links) link->service();
    };
    for (std::uint32_t t = 0; t < seconds * 1000 && !g_stop; ++t) pass(true);
    for (std::uint32_t t = 0; t < kDrainMs; ++t) pass(false);
    ShownError shown;
    SequenceCounts samples;
    coop::net::ClockMoves moves;
    bool connected = true;
    for (const auto& probe : probes) {
      shown += probe->shown();
      samples += probe->samples();
      moves += probe->client().clock_moves();
      connected = connected && probe->client().state() == coop::net::State::connected && probe->disconnects() == 0;
    }
    std::uint64_t datagrams = 0, lost = 0, overtaken = 0;
    for (const auto& link : links) {
      datagrams += link->datagrams();
      lost += link->lost();
      overtaken += link->overtaken();
    }
    const double frames = static_cast<double>(shown.interpolated + shown.extrapolated + shown.held);
    const auto pct = [frames](std::uint64_t n) { return frames > 0 ? 100.0 * static_cast<double>(n) / frames : 0.0; };
    const double sample_total = static_cast<double>(samples.received + samples.lost);
    std::printf("| %s (%u ms, +-%u, %.1f %%%s) | %.2f / %.2f | %.1f / %.1f / %.1f | %.2f | %.2f %% / %llu | %u, %llu, "
                "%llu | %.2f %% / %.2f %% | %s |\n",
                std::string(profile->name).c_str(), profile->round_trip_ms, profile->jitter_ms, profile->loss_pct,
                profile->spike_every_ms != 0
                    ? (", " + std::to_string(profile->spike_ms) + " ms stall every " +
                       std::to_string(profile->spike_every_ms / 1000) + " s")
                          .c_str()
                    : "",
                percentile(shown.errors, 0.5), percentile(shown.errors, 0.95), pct(shown.interpolated),
                pct(shown.extrapolated), pct(shown.held), shown.step_ratio_max,
                sample_total > 0 ? 100.0 * static_cast<double>(samples.lost) / sample_total : 0.0,
                static_cast<unsigned long long>(samples.out_of_order), moves.moves,
                static_cast<unsigned long long>(moves.max_move_us / 1000),
                static_cast<unsigned long long>(moves.held_us / 1000),
                datagrams ? 100.0 * static_cast<double>(lost) / static_cast<double>(datagrams) : 0.0,
                datagrams ? 100.0 * static_cast<double>(overtaken) / static_cast<double>(datagrams) : 0.0,
                connected ? "yes" : "NO");
    std::fflush(stdout);
    ok = ok && connected;
    for (auto& probe : probes) probe->stop();
    for (std::uint32_t t = 0; t < kGoodbyeMs; ++t) pass(false);
  }
  return ok ? 0 : 1;
}

}  // namespace

int main(int argc, char** argv) {
  std::vector<std::string> args(argv + 1, argv + argc);
  std::string error;
  auto options = parse_options(args, error);
  if (!options) {
    std::fprintf(stderr, "coop_test: %s\n%s", error.c_str(), usage());
    return 2;
  }
  if (options->help) {
    std::printf("%s", usage());
    return 0;
  }

  if (enet_initialize() != 0) {
    std::fprintf(stderr, "coop_test: ENet failed to start\n");
    return 1;
  }
#ifdef _WIN32
  // Sleeps of 1 ms instead of the default 15.6 ms, so 60 a second is 60.
  timeBeginPeriod(1);
#endif
  std::signal(SIGINT, on_signal);
  std::signal(SIGTERM, on_signal);

  int exit_code = 0;
  if (!options->profiles.empty()) {
    if (options->server_only || options->connect_host) {
      std::fprintf(stderr, "coop_test: --profile runs its own server and clients\n");
      exit_code = 2;
    } else {
      exit_code = run_profiles(*options);
    }
  } else {
    std::unique_ptr<coop::server::EnetServer> server;
    if (!options->connect_host) {
      coop::server::ServerOptions server_options;
      server_options.port = options->port;
      // Its own clients are on this PC: listen on 127.0.0.1 only (a listener on all addresses makes the Windows
      // firewall ask). --server-only is for other PCs to join: all addresses.
      if (!options->server_only) server_options.bind = 0x7F000001u;
      server_options.session.join_password = options->password;
      // (its probes send no MOD_LIST: the seed gate, docs/seed-gate.md, would hold the second one for the host's)
      server_options.session.seed_gate = false;
      server_options.session.log = [](const std::string& text) {
        std::printf("server: %s\n", text.c_str());
        std::fflush(stdout);
      };
      server = std::make_unique<coop::server::EnetServer>(server_options);
      if (!server->start()) {
        std::fprintf(stderr, "coop_test: cannot listen on port %u\n",
                     static_cast<unsigned>(options->port));
        exit_code = 1;
      } else {
        std::printf("server: listening on port %u\n", static_cast<unsigned>(server->port()));
        std::fflush(stdout);
      }
    }
    if (exit_code == 0) {
      exit_code = options->server_only ? run_server_only(*options, *server)
                                       : run_clients(*options, server.get());
    }
  }

#ifdef _WIN32
  timeEndPeriod(1);
#endif
  enet_deinitialize();
  return exit_code;
}
