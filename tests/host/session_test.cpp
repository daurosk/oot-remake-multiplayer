// coop::host::Session end to end: the real server on 127.0.0.1, real
// clients, and a fake game (FakeMemory for the player, a FlagStore map for
// the flags) behind each session.

#include <doctest/doctest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <enet/enet.h>

#include "coop/host/session.hpp"
#include "enet_server.hpp"
#include "fake_memory.hpp"

using namespace coop::host;
namespace proto = coop::protocol;
namespace net = coop::net;

namespace {

constexpr FlagKey kChest{0x1000u, 0};
constexpr FlagKey kDoor{0x2000u, 0};
constexpr FlagKey kKey{0x3000u, 2};

proto::FlagEntry entry(FlagKey key, std::uint32_t value) {
  return {key, proto::FlagKind::boolean, value};
}

// The game's flags. Only the emulator thread touches it.
class FakeStore : public FlagStore {
 public:
  FakeStore() {
    for (FlagKey k : {kChest, kDoor, kKey}) set(k, 0);
  }
  std::map<FlagKey, proto::FlagEntry> values;
  void set(FlagKey key, std::uint32_t value) { values[key] = entry(key, value); }
  std::uint32_t get(FlagKey key) const { return values.at(key).value; }
  std::optional<proto::FlagEntry> read(FlagKey key) override {
    const auto it = values.find(key);
    if (it == values.end()) return std::nullopt;
    return it->second;
  }
  bool write(const proto::FlagEntry& e) override {
    if (!values.contains(key_of(e))) return false;
    values[key_of(e)] = e;
    return true;
  }
};

struct EnetLife {
  EnetLife() { REQUIRE(enet_initialize() == 0); }
  ~EnetLife() { enet_deinitialize(); }
};

net::ClientConfig config_for(std::uint16_t port, const std::string& name, std::uint32_t timeout_ms = 0) {
  net::ClientConfig c;
  if (timeout_ms != 0) c.timeout_ms = c.host_silence_timeout_ms = timeout_ms;  // the server's loss noticed sooner
  c.host = "127.0.0.1";
  c.port = port;
  c.hello.build_id = "coop-tests 0";
  c.hello.game_build_id = "e0f3ccfaf50065ae";
  c.hello.game_version = "1.1.1";
  c.hello.nickname = name;
  c.join_password = "test-pass";  // every session has one (and is encrypted)
  c.retry_first_ms = 50;
  c.retry_max_ms = 400;
  return c;
}

SessionSettings with_flags() {
  SessionSettings s;
  s.shared = SharedFlags({kChest, kDoor, kKey});
  return s;
}

// One player: a client, its session, and its game.
struct Peer {
  Peer(std::uint16_t port, const std::string& name, SessionSettings settings = with_flags(),
       std::uint32_t timeout_ms = 0)
      : client(config_for(port, name, timeout_ms)), session(client, std::move(settings)) {
    test::make_game(memory);
    REQUIRE(client.start());
  }
  // One emulated frame, then one network round, on one thread.
  void step() {
    last = session.frame(memory, &store);
    session.service();
  }
  bool synced() {
    return session.with_client([](net::Client& c) { return c.synced(); });
  }
  std::uint8_t number() {
    return session.with_client([](net::Client& c) { return c.player_number(); });
  }

  net::Client client;
  Session session;
  test::FakeMemory memory;
  FakeStore store;
  FrameReport last;
};

coop::server::ServerOptions any_port() {
  coop::server::ServerOptions o;
  o.port = 0;
  o.bind = 0x7F000001u;  // 127.0.0.1 only: a test listens on no other address
  o.session.join_password = "test-pass";
  o.session.seed_gate = false;  // (these games send no MOD_LIST)
  return o;
}

// The limit of a wait for something that must come. It only ends a test whose event never comes: the 3 and 8 s here
// before could run out on a loaded PC with nothing wrong (fix-flaky-ctest-rest-0152).
constexpr std::chrono::seconds kNeverComes{120};

bool pump(coop::server::EnetServer& server, const std::vector<Peer*>& peers,
          const std::function<bool()>& done, std::chrono::milliseconds limit = kNeverComes) {
  const auto end = std::chrono::steady_clock::now() + limit;
  while (std::chrono::steady_clock::now() < end) {
    server.service(1);
    for (Peer* p : peers) p->step();
    if (done()) return true;
  }
  return false;
}

// Joins `p` and waits until it is welcomed and has the host's table.
void join(coop::server::EnetServer& server, std::vector<Peer*>& peers, Peer& p) {
  peers.push_back(&p);
  REQUIRE(pump(server, peers, [&] { return p.last.connected && p.synced(); }));
}

}  // namespace

TEST_CASE("session: two players share a flag through the host, both ways") {
  EnetLife enet;
  coop::server::EnetServer server(any_port());
  REQUIRE(server.start());
  std::vector<Peer*> peers;

  Peer a(server.port(), "Link");
  join(server, peers, a);
  REQUIRE(pump(server, peers, [&] { return a.last.hosting; }));
  // The first player hosts and sends its table, all three flags.
  REQUIRE(pump(server, peers, [&] { return server.session().flag_count() == 3; }));

  Peer b(server.port(), "Zelda");
  join(server, peers, b);
  CHECK_FALSE(b.last.hosting);

  // A player's change goes to the host, whose answer reaches both games.
  b.store.set(kChest, 1);
  REQUIRE(pump(server, peers, [&] {
    return a.store.get(kChest) == 1 && b.session.flags()->pending() == 0;
  }));
  // The host's change reaches the player.
  a.store.set(kDoor, 1);
  REQUIRE(pump(server, peers, [&] { return b.store.get(kDoor) == 1; }));

  // Nothing echoes: each side sent its one change and nothing more.
  pump(server, peers, [] { return false; }, std::chrono::milliseconds(200));
  CHECK(a.session.flags()->stats().changes_sent == 1);
  CHECK(b.session.flags()->stats().changes_sent == 1);
  CHECK(a.store.get(kKey) == 0);
  CHECK(b.store.get(kKey) == 0);
  CHECK(server.session().stats().flag_clashes == 0);
  CHECK(server.session().stats().dropped() == 0);
}

TEST_CASE("rca-trial-outsider-flags-0144: a host in a run sends no flag digest (the heal is off by rule)") {
  EnetLife enet;
  coop::server::EnetServer server(any_port());
  REQUIRE(server.start());
  std::vector<Peer*> peers;
  Peer a(server.port(), "Link");
  // In the run from the start (set_run is passed on while not connected): a host settled kSettledUs before the run
  // began says its one "sending" line while the test waits for hosting, never again, and the check at home cannot
  // see it (1 in 4 runs on gcc and clang).
  a.session.set_run(true);
  join(server, peers, a);
  REQUIRE(pump(server, peers, [&] { return a.last.hosting; }));
  bool digest = false;
  const auto saw_digest = [&] {
    for (const auto& line : a.last.heal_lines) digest |= line.find("sending the flag digest") != std::string::npos;
    return digest;
  };
  // FlagHeal::kSettledUs (3 s) and more: settled, a host would send its first digest by now.
  pump(server, peers, saw_digest, std::chrono::milliseconds(4000));
  CHECK_FALSE(digest);
  // Home again: the digest comes (the check above can see one).
  a.session.set_run(false);
  CHECK(pump(server, peers, saw_digest));
}

TEST_CASE("session: a new host sends its table, and a later joiner gets it") {
  EnetLife enet;
  coop::server::EnetServer server(any_port());
  REQUIRE(server.start());
  std::vector<Peer*> peers;

  auto a = std::make_unique<Peer>(server.port(), "Link");
  join(server, peers, *a);
  REQUIRE(pump(server, peers, [&] { return a->last.hosting; }));
  Peer b(server.port(), "Zelda");
  join(server, peers, b);
  a->store.set(kDoor, 1);
  REQUIRE(pump(server, peers, [&] { return b.store.get(kDoor) == 1; }));

  // The host leaves: the player takes over and sends the whole table.
  const auto parts_before = server.session().stats().snapshot_parts;
  a->session.with_client([](net::Client& c) { c.stop(); });
  peers = {&b};
  a.reset();
  REQUIRE(pump(server, peers, [&] { return b.last.hosting; }));
  REQUIRE(pump(server, peers, [&] {
    return server.session().stats().snapshot_parts > parts_before;
  }));
  CHECK(server.session().stats().flag_clashes == 0);

  // The new host's changes go out as the truth and reach a new joiner.
  b.store.set(kChest, 1);
  pump(server, peers, [] { return false; }, std::chrono::milliseconds(100));
  Peer c(server.port(), "Saria");
  join(server, peers, c);
  REQUIRE(pump(server, peers, [&] {
    return c.store.get(kDoor) == 1 && c.store.get(kChest) == 1;
  }));
  CHECK_FALSE(c.last.hosting);
  b.store.set(kKey, 1);
  REQUIRE(pump(server, peers, [&] { return c.store.get(kKey) == 1; }));
  CHECK(b.session.flags()->pending() == 0);
  CHECK(server.session().stats().dropped() == 0);
}

TEST_CASE("design-reset-fence-seq-0144: a guest's change right after the host's save load stays (its ack came first)") {
  EnetLife enet;
  coop::server::EnetServer server(any_port());
  REQUIRE(server.start());
  std::vector<Peer*> peers;
  Peer a(server.port(), "Link");
  join(server, peers, a);
  REQUIRE(pump(server, peers, [&] { return a.last.hosting; }));
  REQUIRE(pump(server, peers, [&] { return server.session().flag_count() == 3; }));
  Peer b(server.port(), "Zelda");
  join(server, peers, b);
  a.store.set(kChest, 1);
  REQUIRE(pump(server, peers, [&] { return b.store.get(kChest) == 1; }));

  // The host loads a save with the chest closed: its FLAG_RESET, as its build sends it after the load.
  a.store.set(kChest, 0);
  const std::vector<proto::FlagEntry> save{entry(kChest, 0)};
  REQUIRE(a.session.with_client([&](net::Client& c) { return c.send_flag_reset(save); }));
  REQUIRE(pump(server, peers, [&] {
    // Two acks of the guest's: its join's (phase 2: after its snapshot), then the reset's.
    return b.store.get(kChest) == 0 && server.session().stats().load_acks == 2;
  }));
  CHECK(b.session.flags()->stats().load_acks_sent == 2);
  // The guest opens it again the moment it can: kept on both games, nothing refused, no time waited.
  b.store.set(kChest, 1);
  REQUIRE(pump(server, peers, [&] { return a.store.get(kChest) == 1 && b.session.flags()->pending() == 0; }));
  CHECK(b.store.get(kChest) == 1);
  CHECK(server.session().stats().reset_fenced == 0);
  CHECK(server.session().stats().reset_fence_timed_out == 0);
  CHECK(server.session().stats().load_ack_refused == 0);
}

TEST_CASE("session: samples reach the other player's presence") {
  EnetLife enet;
  coop::server::EnetServer server(any_port());
  REQUIRE(server.start());
  std::vector<Peer*> peers;

  Peer a(server.port(), "Link", SessionSettings{});  // no flags shared
  join(server, peers, a);
  Peer b(server.port(), "Zelda", SessionSettings{});
  join(server, peers, b);
  CHECK(a.session.flags() == nullptr);
  const std::uint8_t na = a.number();

  // The newest buffered sample of `number` in `peer`'s presence, if any.
  auto newest = [](Peer& peer, std::uint8_t number) {
    return peer.session.with_presence([&](coop::presence::Presence& p) {
      std::optional<coop::presence::Sample> s;
      if (const auto* player = p.player(number); player && !player->samples().empty()) {
        s = player->samples().back();
      }
      return s;
    });
  };
  REQUIRE(pump(server, peers, [&] {
    const auto s = newest(b, na);
    return s && s->position == proto::Vec3{1.0f, 2.0f, 3.0f};
  }));
  CHECK(b.session.with_presence([&](coop::presence::Presence& p) {
    return p.player(na)->scene() == std::optional<std::string>("spot00");
  }));

  // A moves; B sees it.
  a.memory.put_vec3(test::Layout{}.game_ui + addr::kGameUiPosition, {5.0f, 2.0f, 3.0f});
  REQUIRE(pump(server, peers, [&] {
    const auto s = newest(b, na);
    return s && s->position[0] == 5.0f;
  }));
  CHECK(a.session.sampler().last_sample().has_value());
}

TEST_CASE("session: a held game keeps sending its still player, so the other's puppet stays") {
  EnetLife enet;
  coop::server::EnetServer server(any_port());
  REQUIRE(server.start());
  std::vector<Peer*> peers;
  Peer a(server.port(), "Link", SessionSettings{});
  join(server, peers, a);
  Peer b(server.port(), "Zelda", SessionSettings{});
  join(server, peers, b);
  const std::uint8_t na = a.number();

  // How B draws A now (Presence::shown, as the puppet planner): the pose's fade, 0 with none (no puppet then).
  auto fade_of_a = [&] {
    const std::uint64_t now = b.session.with_client([](net::Client& c) { return c.server_now_us(); });
    return b.session.with_presence([&](coop::presence::Presence& p) {
      const auto pose = p.shown(na, now);
      return pose ? pose->fade : 0.0f;
    });
  };
  REQUIRE(pump(server, peers, [&] { return fade_of_a() == 1.0f; }));

  // A is held (the play-test bridge's hold): no frame(), only its network thread's service(). Checked by what B
  // receives, not by B's fade at wall-clock moments: the fade starts 250 ms after A's newest sample and the keep-alive
  // comes every 200 ms, so a 50 ms stall of this test's own loop (a sanitizer run) read as 0.99 (CI, tsan). The fade
  // of a still sample is presence_test's "extrapolation stops at its limit, then holds and fades"; the keep-alive's
  // pace is sampler_test's.
  const auto server_now_b = [&] { return b.session.with_client([](net::Client& c) { return c.server_now_us(); }); };
  // B's newest sample of A, when it is stamped at `since` or later in the server's clock.
  const auto newest_since = [&](std::uint64_t since) {
    return b.session.with_presence([&](coop::presence::Presence& p) {
      std::optional<coop::presence::Sample> s;
      if (const auto* player = p.player(na); player && !player->samples().empty() &&
                                             player->samples().back().time.server_time_us >= since) {
        s = player->samples().back();
      }
      return s;
    });
  };
  // Steps until `done` (kNeverComes at most: a fail, not a hang), A by service() only.
  const auto service_until = [&](const std::function<bool()>& done) {
    const auto end = std::chrono::steady_clock::now() + kNeverComes;
    while (std::chrono::steady_clock::now() < end) {
      server.service(1);
      a.session.service();
      b.step();
      if (done()) return true;
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return false;
  };
  a.session.set_held(true);
  // Held for longer than extrapolation and fade (400 ms) and the 1 s settle: B still gets A's still player, stamped
  // afresh (without the keep-alive B's newest stays at the hold's start).
  const std::uint64_t held_from = server_now_b();
  std::optional<coop::presence::Sample> kept;
  REQUIRE(service_until([&] { return (kept = newest_since(held_from + 1'500'000)).has_value(); }));
  CHECK(kept->velocity == proto::Vec3{0.0f, 0.0f, 0.0f});

  // Not held and no frame (a game stopped some other way): A fades out, as before.
  a.session.set_held(false);
  CHECK(service_until([&] { return fade_of_a() == 0.0f; }));
}

TEST_CASE("session: a reconnect while held sends the status and equipment again") {
  EnetLife enet;
  // The old server has run an hour: its clock (time since it started) is far ahead of the new one's.
  const auto started = std::chrono::steady_clock::now();
  auto server = std::make_unique<coop::server::EnetServer>([&] {
    auto o = any_port();
    o.now_us = [started] {
      const auto ran = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - started);
      return static_cast<std::uint64_t>(ran.count()) + 3'600'000'000ull;
    };
    return o;
  }());
  REQUIRE(server->start());
  const std::uint16_t port = server->port();
  std::vector<Peer*> peers;
  Peer a(port, "Link", SessionSettings{}, 1000);  // a short timeout: the lost server is noticed sooner
  a.session.set_color(0x00ff00ffu);               // so A has equipment to send
  join(*server, peers, a);
  // B counts A's status and equipment messages.
  std::atomic<int> statuses{0}, equips{0};
  SessionSettings bs;
  bs.on_event = [&](const net::Event& e, net::Client&) {
    if (e.kind != net::EventKind::message) return;
    if (const auto* st = std::get_if<proto::PlayerStatus>(&e.message); st && st->player_number == a.number()) ++statuses;
    if (const auto* eq = std::get_if<proto::PlayerEquip>(&e.message); eq && eq->player_number == a.number()) ++equips;
  };
  Peer b(port, "Zelda", bs, 1000);
  join(*server, peers, b);
  REQUIRE(pump(*server, peers, [&] { return b.session.with_presence([&](coop::presence::Presence& p) {
    return p.player(a.number()) != nullptr && !p.player(a.number())->samples().empty();
  }); }));

  // A is held; the server restarts. B connects again first, so it is there
  // when A's WELCOME comes and A sends its status and equipment.
  a.session.set_held(true);
  server.reset();
  server = std::make_unique<coop::server::EnetServer>([&] {
    auto o = any_port();
    o.port = port;
    return o;
  }());
  REQUIRE(server->start());
  const auto connected = [](Peer& p) {
    return p.session.with_client([](net::Client& c) { return c.state() == net::State::connected; });
  };
  const auto run_until = [&](bool with_a, const std::function<bool()>& done) {
    const auto end = std::chrono::steady_clock::now() + kNeverComes;
    while (std::chrono::steady_clock::now() < end) {
      server->service(1);
      if (with_a) a.session.service();
      b.step();
      if (done()) return true;
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return false;
  };
  bool lost = false;
  REQUIRE(run_until(false, [&] {
    lost = lost || !connected(b);
    return lost && connected(b);
  }));
  statuses = 0;
  equips = 0;
  CHECK(run_until(true, [&] { return connected(a) && statuses > 0 && equips > 0; }));
  CHECK(statuses.load() > 0);
  CHECK(equips.load() > 0);

  // B keeps showing A: held, A's keep-alive goes on in the new server's clock; released, A's frames send again.
  const auto fade_of_a = [&] {
    const std::uint64_t now = b.session.with_client([](net::Client& c) { return c.server_now_us(); });
    return b.session.with_presence([&](coop::presence::Presence& p) {
      const auto pose = p.shown(a.number(), now);
      return pose ? pose->fade : 0.0f;
    });
  };
  REQUIRE(run_until(true, [&] { return fade_of_a() == 1.0f; }));
  // Checked by what B receives, not by B's fade at wall-clock moments (a sanitizer run's stall of this loop read as
  // 0.99 on CI): B keeps getting A's samples, stamped afresh in the new server's clock.
  const auto server_now_b = [&] { return b.session.with_client([](net::Client& c) { return c.server_now_us(); }); };
  const auto fresh_since = [&](std::uint64_t since) {
    return b.session.with_presence([&](coop::presence::Presence& p) {
      const auto* player = p.player(a.number());
      return player != nullptr && !player->samples().empty() && player->samples().back().time.server_time_us >= since;
    });
  };
  const auto step_until = [&](bool frames, const std::function<bool()>& done) {
    const auto end = std::chrono::steady_clock::now() + kNeverComes;
    while (std::chrono::steady_clock::now() < end) {
      server->service(1);
      if (frames) a.step();
      else a.session.service();
      b.step();
      if (done()) return true;
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return false;
  };
  const std::uint64_t held_from = server_now_b();
  CHECK(step_until(false, [&] { return fresh_since(held_from + 1'500'000); }));
  a.session.set_held(false);
  const std::uint64_t released = server_now_b();
  CHECK(step_until(true, [&] { return fresh_since(released + 500'000); }));
  // Released, A walks: B's copy follows (a sample stamped in the old server's clock would keep it in place).
  const auto x_of_a = [&] {
    const std::uint64_t now = b.session.with_client([](net::Client& c) { return c.server_now_us(); });
    return b.session.with_presence([&](coop::presence::Presence& p) {
      const auto pose = p.shown(a.number(), now);
      return pose ? pose->position[0] : 0.0f;
    });
  };
  // A's place comes from the time walked, not from the steps done: a 2 ms sleep takes up to 15.6 ms on Windows.
  const auto walk_start = std::chrono::steady_clock::now();
  // Until B's copy is well on its way: one stamped in the old clock never leaves its place, however long A walks.
  for (auto now = walk_start; x_of_a() <= 20.0f && now < walk_start + kNeverComes; now = std::chrono::steady_clock::now()) {
    const float x = 1.0f + 40.0f * std::chrono::duration<float>(now - walk_start).count();
    a.memory.put_vec3(test::Layout{}.game_ui + addr::kGameUiPosition, {x, 2.0f, 3.0f});
    server->service(1);
    a.step();
    b.step();
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  CHECK(x_of_a() > 20.0f);
}

TEST_CASE("session: a frame thread and a network thread per player share a flag") {
  EnetLife enet;
  coop::server::EnetServer server(any_port());
  REQUIRE(server.start());
  Peer a(server.port(), "Link");
  Peer b(server.port(), "Zelda");

  std::atomic<bool> stop{false};
  std::thread server_thread([&] {
    while (!stop) server.service(1);
  });
  auto net_loop = [&](Peer& p) {
    return std::thread([&] {
      while (!stop) {
        p.session.service();
        p.session.wait(2);
      }
    });
  };
  std::thread net_a = net_loop(a);
  // B joins once A hosts, so A is player 1.
  auto frames = [&](const std::function<bool()>& done, bool with_b) {
    const auto end = std::chrono::steady_clock::now() + kNeverComes;
    while (std::chrono::steady_clock::now() < end) {
      a.last = a.session.frame(a.memory, &a.store);
      if (with_b) b.last = b.session.frame(b.memory, &b.store);
      if (done()) return true;
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return false;
  };
  bool ok = frames([&] { return a.last.hosting; }, false);
  std::thread net_b = net_loop(b);
  ok = ok && frames([&] { return b.last.connected && b.synced(); }, true);
  if (ok) {
    b.store.set(kKey, 1);
    ok = frames([&] { return a.store.get(kKey) == 1 && b.session.flags()->pending() == 0; }, true);
  }
  if (ok) {
    a.store.set(kChest, 1);
    ok = frames([&] { return b.store.get(kChest) == 1; }, true);
  }
  // The window's view from a third thread while it runs.
  const auto players =
      a.session.with_client([](net::Client& c) { return c.players().size(); });

  stop = true;
  a.session.wake();
  b.session.wake();
  net_a.join();
  net_b.join();
  server_thread.join();
  CHECK(ok);
  CHECK(players == 2);
}

TEST_CASE("session: reset sends the status again on the next connected frame") {
  EnetLife enet;
  coop::server::EnetServer server(any_port());
  REQUIRE(server.start());
  std::vector<Peer*> peers;

  Peer a(server.port(), "Link", SessionSettings{});
  join(server, peers, a);
  REQUIRE(pump(server, peers, [&] { return a.session.sampler().last_sample().has_value(); }));

  // A new game process: the reset is applied on the next connected frame,
  // before that frame's reading (none here: no Link), so only the status
  // `loading` was sent since, no sample.
  a.session.reset();
  const auto report = a.session.frame(std::nullopt, nullptr);
  CHECK(report.connected);
  CHECK(report.queued == 1);
  CHECK(a.session.sampler().status_flags() == coop::protocol::status::loading);
  CHECK_FALSE(a.session.sampler().last_sample().has_value());

  // The next reading goes out as a status (loading over) and a sample at once.
  const auto again = a.session.frame(a.memory, nullptr);
  CHECK(again.queued == 2);
  CHECK(a.session.sampler().last_sample().has_value());
  CHECK(a.session.with_client([](net::Client& c) { return c.state() == net::State::connected; }));
}

TEST_CASE("session: a long hold of the network lock is kept with its caller's line (row 544)") {
  EnetLife enet;
  coop::server::EnetServer server(any_port());
  REQUIRE(server.start());
  Peer a(server.port(), "Link", SessionSettings{});
  // A short hold is not kept.
  a.session.with_client([](net::Client&) {});
  CHECK_FALSE(a.session.take_slow_hold().has_value());
  // A hold past kSlowHoldMs is, with this file's name and the call's line.
  const int line = __LINE__ + 1;
  a.session.with_client([](net::Client&) { std::this_thread::sleep_for(std::chrono::milliseconds(Session::kSlowHoldMs + 50)); });
  const auto slow = a.session.take_slow_hold();
  REQUIRE(slow.has_value());
  CHECK(slow->ms >= Session::kSlowHoldMs);
  CHECK(slow->where == "session_test.cpp:" + std::to_string(line));
  // Taken once.
  CHECK_FALSE(a.session.take_slow_hold().has_value());
}

// ---- design-progress-loss-0152 phase 3: a count change is added once, over drops and host changes ----

namespace {
constexpr FlagKey kKeys{0x5000u, 0};
constexpr FlagKey kHearts{0xfbe01da1u, 0};  // PlayerStatus.MaxLife: a max rule whose rises add up (share_containers)

class CountStore : public FakeStore {
 public:
  CountStore() {
    keys(0);
    hearts(12);
  }
  bool is_count(FlagKey key) override { return key == kKeys; }
  bool is_max(FlagKey key) override { return key == kHearts; }
  bool write_exact(const proto::FlagEntry& e) override { return FakeStore::write(e); }
  bool write(const proto::FlagEntry& e) override {
    if (key_of(e) == kHearts) {
      const int value = static_cast<int>(e.value);
      hearts(e.kind == proto::FlagKind::count_delta ? hearts() + value : std::max(hearts(), value));
      return true;
    }
    if (e.kind != proto::FlagKind::count_delta) return FakeStore::write(e);
    keys(std::max(0, keys() + static_cast<int>(e.value)));
    return true;
  }
  void keys(int n) { values[kKeys] = proto::FlagEntry{kKeys, proto::FlagKind::int32, static_cast<std::uint32_t>(n)}; }
  int keys() const { return static_cast<int>(values.at(kKeys).value); }
  void hearts(int n) { values[kHearts] = proto::FlagEntry{kHearts, proto::FlagKind::int32, static_cast<std::uint32_t>(n)}; }
  int hearts() const { return static_cast<int>(values.at(kHearts).value); }
};

struct CountPeer {
  static SessionSettings settings() {
    SessionSettings s;
    s.shared = SharedFlags({kChest, kDoor, kKey, kKeys, kHearts});
    return s;
  }
  CountPeer(std::uint16_t port, const std::string& name)
      : client(config_for(port, name, 300)), session(client, settings()) {
    test::make_game(memory);
    session.share_containers(kHearts);
    REQUIRE(client.start());
  }
  void step() {
    last = session.frame(no_link ? std::optional<PlayerReading>() : PlayerReader(memory).read(), &store);
    session.service();
  }
  bool up() { return last.connected && client.synced(); }
  net::Client client;
  Session session;
  test::FakeMemory memory;
  CountStore store;
  FrameReport last;
  bool no_link = false;
};

struct CountGame {
  EnetLife enet;
  coop::server::EnetServer server{any_port()};
  std::vector<std::unique_ptr<CountPeer>> peers;

  explicit CountGame(int players) {
    REQUIRE(server.start());
    for (int i = 0; i < players; ++i) {
      peers.push_back(std::make_unique<CountPeer>(server.port(), "P" + std::to_string(i + 1)));
      REQUIRE(until([&] { return peers.back()->up(); }));
      if (i == 0) REQUIRE(until([&] { return peers[0]->last.hosting && server.session().flag_count() == 5; }));
    }
  }
  bool until(const std::function<bool()>& done, int ms = 6000) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    while (std::chrono::steady_clock::now() < end) {
      server.service(1);
      for (auto& p : peers) p->step();
      if (done()) return true;
    }
    return false;
  }
  void find(int player, int by = 1) { peers[static_cast<std::size_t>(player)]->store.keys(keys(player) + by); }
  int keys(int player) const { return peers[static_cast<std::size_t>(player)]->store.keys(); }
  // The server goes silent until `player` has lost it: what that game sent before is still read after, its answer lost.
  void cut(int player) {
    CountPeer& p = *peers[static_cast<std::size_t>(player)];
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    do {
      p.step();
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    } while (p.last.connected && std::chrono::steady_clock::now() < end);
    REQUIRE_FALSE(p.last.connected);
  }
  bool settled(int total) {
    const bool there = until([&] {
      return std::ranges::all_of(peers, [&](const auto& p) {
        return p->up() && p->store.keys() == total && p->client.counts_owed() == 0;
      });
    }, 9000);
    if (!there) {
      for (const auto& p : peers) MESSAGE("keys " << p->store.keys() << ", owed " << p->client.counts_owed());
    }
    // And it stays so.
    return there && !until([&] {
      return std::ranges::any_of(peers, [&](const auto& p) { return p->store.keys() != total; });
    }, 300);
  }
};
}  // namespace

TEST_CASE("session counts: gains and uses of three players at once add up") {
  CountGame g(3);
  g.find(0, 3);
  REQUIRE(g.settled(3));
  g.find(0, -1);
  g.find(1, 1);
  g.find(2, 1);
  g.until([] { return false; }, 20);
  g.find(1, 1);
  g.find(1, -1);
  g.find(2, -1);
  CHECK(g.settled(3));
  CHECK(g.server.session().stats().dropped() == 0);
}

TEST_CASE("session counts: a key found right before a guest's connection drops, and one in the drop, are both there once (H1)") {
  CountGame g(2);
  g.find(0, 2);
  REQUIRE(g.settled(2));
  g.find(1);
  g.cut(1);
  g.find(1);  // it plays on
  CHECK(g.settled(4));
  CHECK(g.server.session().stats().count_repeats >= 1);  // the first one's ack was the one lost
}

TEST_CASE("session counts: a save the game loaded in the drop is not play, the key found before it is (H4)") {
  CountGame g(2);
  g.find(0, 5);
  REQUIRE(g.settled(5));
  CountPeer& guest = *g.peers[1];
  g.cut(1);
  const auto steps = [&](int n) {
    for (int i = 0; i < n; ++i) guest.session.frame(guest.no_link ? std::optional<PlayerReading>()
                                                                  : PlayerReader(guest.memory).read(), &guest.store);
  };
  g.find(1);
  steps(3);
  guest.no_link = true;
  steps(3);
  guest.store.keys(1);  // an older save of its own
  SUBCASE("in play again before it is back in") {
    steps(2);
    guest.no_link = false;
    steps(3);
  }
  SUBCASE("still loading as it is back in") {
    g.until([&] { return guest.up(); });
    guest.no_link = false;
  }
  CHECK(g.settled(6));
}

TEST_CASE("session counts: the host leaves with a guest's key on its way: the next host, or that guest as host, has it (H1)") {
  for (const int finder : {1, 2}) {  // 1 hosts next
    CAPTURE(finder);
    CountGame g(3);
    g.find(0, 2);
    REQUIRE(g.settled(2));
    g.find(finder);
    g.peers[static_cast<std::size_t>(finder)]->step();
    g.peers[0]->client.stop();
    g.peers.erase(g.peers.begin());
    CHECK(g.settled(3));
    g.find(0, -1);  // and play goes on
    CHECK(g.settled(2));
  }
}

TEST_CASE("session counts: many drops with changes on all sides lose nothing and add nothing twice") {
  CountGame g(3);
  g.find(0, 20);
  REQUIRE(g.settled(20));
  int total = 20;
  std::uint32_t random = 12345;
  const auto next = [&](int n) {
    random = random * 1664525u + 1013904223u;
    return static_cast<int>((random >> 16) % static_cast<std::uint32_t>(n));
  };
  for (int round = 0; round < 8; ++round) {
    const auto play = [&] {
      for (int i = 0; i < 3; ++i) {
        const int who = next(3);
        const int by = next(3) == 0 ? -1 : 1;
        g.find(who, by);
        total += by;
        g.peers[static_cast<std::size_t>(who)]->step();
        g.until([] { return false; }, next(4));
      }
    };
    play();
    const int who = 1 + next(2);
    g.cut(who);
    g.find(who);
    ++total;
    if (next(2) == 0) g.until([&] { return g.peers[static_cast<std::size_t>(who)]->up(); });
    play();
  }
  CHECK(g.settled(total));
}

TEST_CASE("session counts: the host's own key use around its own drop is there once (fix-progress-loss-count-drops-0152)") {
  for (const bool before : {true, false}) {
    CAPTURE(before);
    CountGame g(3);
    g.find(0, 5);
    REQUIRE(g.settled(5));
    if (before) g.find(0, -1);  // stated as its connection goes: the answer is lost
    g.cut(0);
    if (!before) g.find(0, -1);  // in the drop
    CHECK(g.settled(4));
    g.find(0);  // and play goes on, whoever hosts now
    g.find(1, -1);
    g.find(2);
    CHECK(g.settled(5));
  }
}

TEST_CASE("session counts: a host's key and what it did with it on a dead link reach the group together (fix-host-away-key-short-0152)") {
  for (const int players : {3, 1}) {  // the next host takes over; alone, it hosts again
    for (const int by : {-1, 1}) {    // a door opened with a key; a key's chest (a one-time pickup)
      CAPTURE(players);
      CAPTURE(by);
      CountGame g(players);
      const FlagKey kTaken = FlagKey::key64_flag(0x7700ull);
      const auto pickup = [&](CountPeer& p) {
        p.store.set(kTaken, 0);
        CHECK(p.session.share_pickup(kTaken));
      };
      for (auto& p : g.peers) pickup(*p);
      g.find(0, 3);
      REQUIRE(g.settled(3));
      CountPeer& host = *g.peers[0];
      const FlagKey what = by < 0 ? kDoor : kTaken;
      // The link is dead and the game does not know: nothing it states now arrives.
      g.find(0, by);
      host.store.set(what, 1);
      host.session.frame(PlayerReader(host.memory).read(), &host.store);
      const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(5);
      while (host.client.state() == net::State::connected && std::chrono::steady_clock::now() < end) {
        host.client.service(1);
      }
      REQUIRE(host.client.state() != net::State::connected);
      CHECK(g.settled(3 + by));
      const auto open = [&] {
        return std::ranges::all_of(g.peers, [&](const auto& p) { return p->store.get(what) == 1; });
      };
      CHECK(g.until(open));
      CHECK_FALSE(g.until([&] { return !open(); }, 300));
      // Whoever joins now gets both.
      g.peers.push_back(std::make_unique<CountPeer>(g.server.port(), "Late"));
      pickup(*g.peers.back());
      CHECK(g.until([&] { return g.peers.back()->up() && open(); }));
      CHECK(g.settled(3 + by));
    }
  }
}

TEST_CASE("session counts: a heart container whose answer was lost in a drop is there once, for its finder too") {
  CountGame g(2);
  REQUIRE(g.settled(0));
  CountStore& guest = g.peers[1]->store;
  guest.hearts(16);
  g.cut(1);
  CHECK(g.settled(0));
  CHECK(g.server.session().stats().count_repeats >= 1);
  CHECK(g.peers[0]->store.hearts() == 16);
  CHECK(guest.hearts() == 16);  // was 20: the owed rise on top of the total that had it, and a max rule never lowers
  // Two at once still give two.
  g.peers[0]->store.hearts(20);
  guest.hearts(20);
  CHECK(g.until([&] { return g.peers[0]->store.hearts() == 24 && guest.hearts() == 24; }));
  CHECK(g.settled(0));
  CHECK(guest.hearts() == 24);
}

TEST_CASE("session counts: a rejoined finder keeps its key while the host's answer waits (the host's game loads)") {
  CountGame g(2);
  g.find(0, 2);
  REQUIRE(g.settled(2));
  CountPeer& guest = *g.peers[1];
  g.peers[0]->no_link = true;
  g.until([] { return false; }, 100);
  g.find(1);
  g.cut(1);
  REQUIRE(g.until([&] { return guest.up() && g.peers[0]->up(); }));
  // Was 2 here: the join snapshot took the key back until the host's load was over.
  CHECK_FALSE(g.until([&] { return g.keys(1) != 3; }, 400));
  CHECK(guest.client.counts_owed() == 1);
  g.peers[0]->no_link = false;
  CHECK(g.settled(3));
}
