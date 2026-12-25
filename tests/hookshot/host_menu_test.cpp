// CoopHostMenu (hookshot/src/coop_host_menu.h): Host and Join from the game's
// menu, without the game. The menu's host thread runs the real server; the
// "game" is a real co-op client (coop::net::Client) the connect hook points
// at it, pumped by the test.

#include <doctest/doctest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <new>
#include <mutex>
#include <optional>
#include <random>
#include <string>
#include <thread>
#include <variant>
#include <vector>

#include <enet/enet.h>

#include "coop/net/client.hpp"
#include "coop/protocol/difficulty.hpp"
#include "coop/protocol/join_password.hpp"
#include "coop_host_menu.h"
#include "coop/protocol/messages.hpp"
#include "coop_off_frame.h"
#include "coop_steam_link.h"
#include "coop_steam_way.h"
#include "coop_title_menu.h"
#include "host_service.hpp"
#include "nat_codes.hpp"
#include "nat_net.hpp"
#include "relay.hpp"
#include "relay_link.hpp"
#include "stun.hpp"
#include "test_limits.hpp"

namespace nat = coop::server::nat;
using CoopHostMenu::Target;

namespace {

struct EnetLife {
    EnetLife() { REQUIRE(enet_initialize() == 0); }
    ~EnetLife() { enet_deinitialize(); }
};

// Answers every STUN Binding request with the sender's own address (or answer_as: a router's in front of it).
struct FakeStun {
    ENetSocket socket = ENET_SOCKET_NULL;
    std::optional<nat::Addr> answer_as;
    FakeStun() {
        socket = enet_socket_create(ENET_SOCKET_TYPE_DATAGRAM);
        ENetAddress local = nat::to_enet(nat::Addr{0x7F000001u, 0});
        REQUIRE(enet_socket_bind(socket, &local) == 0);
        enet_socket_set_option(socket, ENET_SOCKOPT_NONBLOCK, 1);
    }
    ~FakeStun() { enet_socket_destroy(socket); }
    nat::Addr address() const {
        ENetAddress a{};
        enet_socket_get_address(socket, &a);
        return nat::Addr{0x7F000001u, a.port};
    }
    void pump() {
        std::uint8_t data[512];
        for (;;) {
            ENetAddress from{};
            ENetBuffer in;
            in.data = data;
            in.dataLength = sizeof data;
            const int n = enet_socket_receive(socket, &from, &in, 1);
            if (n < 20) {
                return;
            }
            const nat::Addr who = answer_as.value_or(nat::from_enet(from));
            const auto port = static_cast<std::uint16_t>(who.port ^ 0x2112);
            const std::uint32_t ip = who.ip ^ nat::kStunCookie;
            std::vector<std::uint8_t> out = {0x01, 0x01, 0x00, 0x0C, 0x21, 0x12, 0xA4, 0x42};
            out.insert(out.end(), data + 8, data + 20);
            const std::vector<std::uint8_t> attr = {
                0x00, 0x20, 0x00, 0x08, 0x00, 0x01, static_cast<std::uint8_t>(port >> 8),
                static_cast<std::uint8_t>(port), static_cast<std::uint8_t>(ip >> 24),
                static_cast<std::uint8_t>(ip >> 16), static_cast<std::uint8_t>(ip >> 8), static_cast<std::uint8_t>(ip)};
            out.insert(out.end(), attr.begin(), attr.end());
            ENetBuffer reply;
            reply.data = out.data();
            reply.dataLength = out.size();
            enet_socket_send(socket, &from, &reply, 1);
        }
    }
};

// The menu's last log lines (its host thread's server among them), named when a wait runs out: a red run then
// says what the server did last instead of only that the state never came.
struct MenuLog {
    std::mutex mutex;
    std::vector<std::string> lines;
    void add(const std::string& line) {
        std::lock_guard lock(mutex);
        if (lines.size() >= 12) lines.erase(lines.begin());
        lines.push_back(line);
    }
    std::vector<std::string> last() {
        std::lock_guard lock(mutex);
        return lines;
    }
};
MenuLog& menu_log() {
    static MenuLog log;
    return log;
}

// The game: what the connect hook was told, and a real client started there.
struct Game {
    std::mutex mutex;
    std::optional<Target> asked;
    int connects = 0;
    std::atomic<int> disconnects{0};
    std::unique_ptr<coop::net::Client> client;

    CoopHostMenu::Hooks hooks() {
        CoopHostMenu::Hooks h;
        h.seed_gate = false;  // (these games send no MOD_LIST)
        h.connect = [this](const Target& t) {
            std::lock_guard lock(mutex);
            asked = t;
            ++connects;
            return true;
        };
        h.disconnect = [this] { ++disconnects; };
        h.default_name = [] { return std::string("Saria"); };
        h.log = [](const std::string& line) { menu_log().add(line); };
        h.stun_servers = std::vector<nat::Addr>{};  // no internet in tests
        return h;
    }
    std::optional<Target> target() {
        std::lock_guard lock(mutex);
        return asked;
    }
    // Starts the real client where the hook was pointed. timeout_ms: both its link limits (0: the client's own).
    void start_client(std::uint32_t timeout_ms = 0) {
        const auto t = target();
        REQUIRE(t.has_value());
        coop::net::ClientConfig config;
        config.host = t->server;
        config.port = t->port;
        config.hello.build_id = "host menu test";
        config.hello.game_build_id = "e0f3ccfaf50065ae";
        config.hello.game_version = "1.1.1";
        config.hello.nickname = t->name;
        config.join_password = t->password;
        if (timeout_ms != 0) {
            config.timeout_ms = timeout_ms;
            config.host_silence_timeout_ms = timeout_ms;
        }
        client = std::make_unique<coop::net::Client>(std::move(config));
        REQUIRE(client->start());
    }
};

HosCoopStatus status_of(const CoopHostMenu::Menu& menu) {
    HosCoopStatus s{};
    s.size = sizeof s;
    menu.Status(&s);
    return s;
}

// Waits for `done`, pumping what the test owns. Every caller waits for something that must come, and none says how fast:
// `ms` is what it takes on an idle PC, and the limit only ends a test whose event never comes. (At `ms` itself, 3 to
// 8 s, a PC with 30 compilers running ran out of it before the menu's threads had their turns: a different case red in
// nearly every full run, fix-flaky-ctest-trio-0152.) Run out, it names the menu's last log lines.
constexpr int kNeverComesMs = 120'000;
bool wait_for(const std::function<bool()>& done, int ms, const std::function<void()>& pump = {}) {
    const int limit = (std::max)(coop_test::limit_ms(ms), kNeverComesMs);
    const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(limit);
    while (std::chrono::steady_clock::now() < until) {
        if (pump) {
            pump();
        }
        if (done()) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    if (done()) {
        return true;
    }
    MESSAGE("waited " << limit << " ms; the menu's last log lines:");
    for (const auto& line : menu_log().last()) MESSAGE("  " << line);
    return false;
}

// A join is done when BOTH sides say so: the host's server counts the player when it sends WELCOME, but the
// game's client is connected only once it has read that WELCOME in a later service(). Waiting on the host's
// count alone and then checking the client raced (CI: guest state 2 'handshaking' == 3 'connected').
bool wait_joined(const CoopHostMenu::Menu& host, std::size_t players, const std::vector<coop::net::Client*>& clients,
                 int ms, const std::function<void()>& pump) {
    const bool ok = wait_for(
        [&] {
            if (status_of(host).players != players) return false;
            for (auto* c : clients) {
                if (c->state() != coop::net::State::connected) return false;
            }
            return true;
        },
        ms, pump);
    if (!ok) {
        MESSAGE("host players " << status_of(host).players << ", wanted " << players);
        for (auto* c : clients) MESSAGE("client state " << static_cast<int>(c->state()) << ", wanted 3 (connected)");
    }
    return ok;
}

// A port nothing listens on now, nor on the 4 after it (Host tries those too). The CI runners on one PC share the
// network, so a fixed port in a test clashes with the same test (or coop_test) on another runner. Not one the system
// hands out for port 0 either (Linux from 32768, Windows from 49152): the next such socket of any program on the PC
// took it, and those after it, before Host had it ("cannot listen on port 49281 or the 4 after it").
std::uint16_t free_port() {
    EnetLife enet;
    std::random_device random;
    for (int tries = 0; tries < 1000; ++tries) {
        const auto port = static_cast<std::uint16_t>(20000 + random() % 1500 * 5);  // (below 27500: not the default 27510)
        bool free = true;
        for (std::uint16_t i = 0; free && i < 5; ++i) {
            const ENetSocket socket = enet_socket_create(ENET_SOCKET_TYPE_DATAGRAM);
            ENetAddress local = nat::to_enet(nat::Addr{0x7F000001u, static_cast<std::uint16_t>(port + i)});  // loopback only (bind_guard: no firewall prompt)
            free = enet_socket_bind(socket, &local) == 0;
            enet_socket_destroy(socket);
        }
        if (free) return port;
    }
    FAIL("no free port in 1000 tries");
    return 0;
}

HosCoopHostOptions host_options() {
    HosCoopHostOptions o{};
    o.size = sizeof o;
    o.port = free_port();  // (0 is the menu's default, 27510: only the first Host test asks for that)
    return o;
}

} // namespace

TEST_CASE("host menu: Host makes a password, runs the server and points this game at it, and the game joins") {
    EnetLife enet;
    Game game;
    CoopHostMenu::Menu menu(game.hooks());
    CHECK(status_of(menu).state == HOS_COOP_IDLE);
    HosCoopHostOptions o = host_options();
    o.port = 0;  // 27510, or one of the next few
    REQUIRE(menu.HostStart(&o) == 1);
    REQUIRE(wait_for([&] { return status_of(menu).state == HOS_COOP_HOSTING && game.target().has_value(); }, 3000));
    const HosCoopStatus s = status_of(menu);
    CHECK(s.port >= 27510);
    CHECK(s.port < 27515);
    CHECK(nat::is_made_password(s.password));  // a new random one: nobody types it
    CHECK(s.no_invite == 1);    // (owner8: no invite round asked, so none is coming: the menu's code row is not shown)
    CHECK(s.invite_done == 0);  // (and no "No code could be made" either: nothing was tried)
    {   // (a new join password too short: refused, with the reason for the note and the log, and not the password in it)
        std::string why;
        CHECK(menu.SetPassword("abc", &why) == 0);
        CHECK(why == "the join password is shorter than 6 characters");
        CHECK(std::string(status_of(menu).message) == why);
        CHECK(std::string(status_of(menu).password) == s.password);   // (the old one stays)
    }
    const Target t = *game.target();
    CHECK(t.server == "127.0.0.1");
    CHECK(t.port == s.port);
    CHECK(t.name == "Saria");  // coop.ini's, as none was given
    CHECK(t.password == std::string(s.password));

    game.start_client();
    REQUIRE(wait_joined(menu, 1, {game.client.get()}, 5000, [&] { game.client->service(1); }));

    // A second Host while hosting is refused, and says why.
    CHECK(menu.HostStart(&o) == 0);
    CHECK(std::string(status_of(menu).message).find("already hosting") != std::string::npos);
    CHECK(status_of(menu).problem == HOS_COOP_PROBLEM_ALREADY_RUNNING);
    // No invite was asked for, so no answer code is taken.
    CHECK(menu.Answer("ABCDE-FGHJK") == 0);

    game.client->stop();
    menu.Leave();
    CHECK(game.disconnects == 1);
    CHECK(status_of(menu).state == HOS_COOP_IDLE);
    CHECK(status_of(menu).password[0] == '\0');
    menu.Leave();  // twice is fine
    CHECK(game.disconnects == 1);
}

TEST_CASE("host menu: Host with a bad password or name is refused before anything listens") {
    Game game;
    CoopHostMenu::Menu menu(game.hooks());
    HosCoopHostOptions o = host_options();
    o.password = "has a space";
    CHECK(menu.HostStart(&o) == 0);
    CHECK(status_of(menu).state == HOS_COOP_FAILED);
    CHECK(std::string(status_of(menu).message).find("join password") != std::string::npos);
    CHECK(status_of(menu).problem == HOS_COOP_PROBLEM_BAD_PASSWORD);
    o.password = nullptr;
    o.name = "a name far longer than sixteen";
    CHECK(menu.HostStart(&o) == 0);
    CHECK(std::string(status_of(menu).message).find("16 characters") != std::string::npos);
    CHECK(status_of(menu).problem == HOS_COOP_PROBLEM_BAD_NAME);
    CHECK(game.connects == 0);
}

TEST_CASE("host menu: an older caller's smaller struct is read only as far as it goes") {
    EnetLife enet;
    Game game;
    CoopHostMenu::Menu menu(game.hooks());
    HosCoopHostOptions o = host_options();
    o.name = "Malon";
    o.upnp = 1;  // past the size below: not read, so no router is asked
    o.size = static_cast<std::uint32_t>(offsetof(HosCoopHostOptions, upnp));
    REQUIRE(menu.HostStart(&o) == 1);
    REQUIRE(wait_for([&] { return game.target().has_value(); }, 3000));
    CHECK(game.target()->name == "Malon");
    CHECK(status_of(menu).upnp_open == 0);
    // A status struct of an older caller is filled only as far as it goes.
    HosCoopStatus older{};  // ("small" is a macro in windows.h)
    std::memset(&older, 0x7f, sizeof older);
    older.size = static_cast<std::uint32_t>(offsetof(HosCoopStatus, invite));
    menu.Status(&older);
    CHECK(older.state == HOS_COOP_HOSTING);
    CHECK(older.invite[0] == 0x7f);  // not touched
    menu.Leave();
}

TEST_CASE("host menu: a join refused for a name no PC has (looked up off the game's threads) says why, nothing connects") {
    Game game;
    CoopHostMenu::Menu menu(game.hooks());
    CHECK(menu.Refuse("'nopc' is neither an invite code nor an address this PC can find", HOS_COOP_PROBLEM_NO_TARGET) == 0);
    CHECK(status_of(menu).state == HOS_COOP_FAILED);
    CHECK(status_of(menu).problem == HOS_COOP_PROBLEM_NO_TARGET);
    CHECK(std::string(status_of(menu).message).find("nopc") != std::string::npos);
    CHECK_FALSE(game.target().has_value());
    // A Join after it starts afresh (the failure is kept only until the next start).
    HosCoopJoinOptions o{};
    o.size = sizeof o;
    o.target = "127.0.0.1:27600";
    o.password = "pw-direct";
    REQUIRE(menu.Join(&o) == 1);
    CHECK(status_of(menu).state == HOS_COOP_CONNECTED);
    menu.Leave();
}

TEST_CASE("host menu: Join by address needs the password, and with it the game connects there") {
    Game game;
    CoopHostMenu::Menu menu(game.hooks());
    HosCoopJoinOptions o{};
    o.size = sizeof o;
    o.target = "";
    CHECK(menu.Join(&o) == 0);
    CHECK(std::string(status_of(menu).message).find("invite code") != std::string::npos);
    o.target = "127.0.0.1:27600";
    CHECK(menu.Join(&o) == 0);
    CHECK(std::string(status_of(menu).message).find("join password") != std::string::npos);
    CHECK(status_of(menu).problem == HOS_COOP_PROBLEM_NO_PASSWORD);
    o.password = "pw-direct";
    o.name = "Link";
    REQUIRE(menu.Join(&o) == 1);
    CHECK(status_of(menu).state == HOS_COOP_CONNECTED);
    const Target t = *game.target();
    CHECK(t.server == "127.0.0.1");
    CHECK(t.port == 27600);
    CHECK(t.name == "Link");
    CHECK(t.password == "pw-direct");
    menu.Leave();
    CHECK(game.disconnects == 1);
    CHECK(status_of(menu).state == HOS_COOP_IDLE);
}

TEST_CASE("host menu: Join a game on this network with no password: the same-network key (docs/protocol.md)") {
    Game game;
    CoopHostMenu::Menu menu(game.hooks());
    HosCoopJoinOptions o{};
    o.size = sizeof o;
    o.name = "Link";
    o.target = "192.168.1.20:27600";
    REQUIRE(menu.Join(&o) == 1);
    CHECK(status_of(menu).state == HOS_COOP_CONNECTED);
    CHECK(game.target()->password == std::string(coop::protocol::kSameNetworkPassword));
    menu.Leave();
    // A password typed is used as it is.
    o.password = "pw-direct";
    REQUIRE(menu.Join(&o) == 1);
    CHECK(game.target()->password == "pw-direct");
    menu.Leave();
    // An internet address still needs one (127.0.0.1 too: above).
    o.password = nullptr;
    o.target = "8.8.4.4:27600";
    CHECK(menu.Join(&o) == 0);
    CHECK(status_of(menu).problem == HOS_COOP_PROBLEM_NO_PASSWORD);
}

TEST_CASE("host menu: Join with a room name through a relay: the relay lets this PC in, the game connects to it "
          "(issue 261)") {
    namespace relay = coop::server::relay;
    EnetLife enet;
    relay::RelayServer relay_server(0, 0x7F000001u, relay::RelayConfig{});  // (127.0.0.1 only)
    REQUIRE(relay_server.start());
    const std::uint16_t relay_port = relay_server.port();
    relay::RelayLinkConfig lc;
    lc.relay_host = "127.0.0.1";
    lc.relay_port = relay_port;
    lc.bind = 0x7F000001u;  // (127.0.0.1 only)
    lc.server_port = 1;  // no game server here: only the room is held
    lc.room = "forest-gang";
    std::atomic<bool> room_held{false};  // (set on the serving thread: link.room() is that thread's to read)
    lc.on_room = [&room_held](const std::string&) { room_held = true; };
    relay::RelayLink link(lc);
    std::string why;
    REQUIRE(link.start(why));
    std::atomic<bool> done{false};
    std::thread serve([&] {
        while (!done) {
            relay_server.service(5);
            link.service();
        }
    });
    REQUIRE(wait_for([&] { return room_held.load(); }, 3000));

    Game game;
    std::mutex log_mutex;
    std::vector<std::string> log;
    CoopHostMenu::Hooks hooks = game.hooks();
    hooks.log = [&](const std::string& line) {
        std::lock_guard lock(log_mutex);
        log.push_back(line);
    };
    const auto logged = [&](const std::string& has, const std::string& asker) {
        std::lock_guard lock(log_mutex);
        for (const auto& line : log) {
            if (line.rfind("coop: join: ", 0) == 0 && line.find(has) != std::string::npos &&
                line.find("(asked by " + asker + ")") != std::string::npos) {
                return true;
            }
        }
        return false;
    };
    CoopHostMenu::Menu menu(hooks);
    const std::string target = "Forest-Gang@127.0.0.1:" + std::to_string(relay_port);
    HosCoopJoinOptions o{};
    o.size = sizeof o;
    o.target = target.c_str();
    CHECK(menu.Join(&o) == 0);  // a relay join needs the host's password too
    CHECK(status_of(menu).problem == HOS_COOP_PROBLEM_NO_PASSWORD);
    o.password = "pw-room";
    o.name = "Link";
    REQUIRE(menu.Join(&o) == 1);
    REQUIRE(wait_for([&] { return status_of(menu).state == HOS_COOP_CONNECTED; }, 5000));
    const Target t = *game.target();
    CHECK(t.server == "127.0.0.1");
    CHECK(t.port == relay_port);
    CHECK(t.password == "pw-room");
    CHECK(std::string(status_of(menu).message).find("forest-gang") == std::string::npos);  // as typed
    CHECK(std::string(status_of(menu).message).find("Forest-Gang") != std::string::npos);
    menu.Leave();
    CHECK(game.disconnects == 1);

    // A room nobody holds: refused with the relay's reason.
    const std::string wrong = "lake-gang@127.0.0.1:" + std::to_string(relay_port);
    o.target = wrong.c_str();
    REQUIRE(menu.Join(&o) == 1);
    REQUIRE(wait_for([&] { return status_of(menu).state == HOS_COOP_FAILED; }, 5000));
    CHECK(status_of(menu).problem == HOS_COOP_PROBLEM_RELAY_JOIN);
    CHECK(std::string(status_of(menu).message).find("no join code or room \"lake-gang\"") != std::string::npos);
    CHECK(logged("lake-gang", "the menu's Join"));
    menu.Leave();
    // Row 1218: an automatic ask says so.
    REQUIRE(menu.Join(&o, "auto-rejoin, at the game's start") == 1);
    REQUIRE(wait_for([&] { return status_of(menu).state == HOS_COOP_FAILED; }, 5000));
    CHECK(logged("lake-gang", "auto-rejoin, at the game's start"));
    menu.Leave();

    done = true;
    serve.join();
    link.stop();
}

TEST_CASE("host menu: a private room's copied line joins when pasted: the password goes with it (private-lobby-fix)") {
    namespace relay = coop::server::relay;
    EnetLife enet;
    relay::RelayServer relay_server(0, 0x7F000001u, relay::RelayConfig{});  // (127.0.0.1 only)
    REQUIRE(relay_server.start());
    const std::uint16_t relay_port = relay_server.port();
    relay::RelayLinkConfig lc;
    lc.relay_host = "127.0.0.1";
    lc.relay_port = relay_port;
    lc.bind = 0x7F000001u;
    lc.server_port = 1;  // no game server here: only the room is held
    lc.room = "Drumstick";
    std::atomic<bool> room_held{false};
    lc.on_room = [&room_held](const std::string&) { room_held = true; };
    relay::RelayLink link(lc);
    std::string why;
    REQUIRE(link.start(why));
    std::atomic<bool> done{false};
    std::thread serve([&] {
        while (!done) {
            relay_server.service(5);
            link.service();
        }
    });
    REQUIRE(wait_for([&] { return room_held.load(); }, 3000));

    // What the host's status holds (relay_room, as host_service sets it) and its random join password.
    const std::string relay_room = "Drumstick@127.0.0.1:" + std::to_string(relay_port);
    const std::string password = coop::server::nat::make_password();
    // The friend pastes what the host copied (CoopPause's Join: ReadJoin, then the host menu's Join).
    const auto join_with = [&](CoopHostMenu::Menu& menu, const std::string& pasted) {
        const auto target = CoopTitleMenu::ReadJoin(pasted, {});
        const auto* address = std::get_if<CoopTitleMenu::JoinAddress>(&target);
        REQUIRE(address != nullptr);
        HosCoopJoinOptions o{};
        o.size = sizeof o;
        o.name = "Link";
        o.target = address->server.c_str();
        o.password = address->password.empty() ? nullptr : address->password.c_str();
        return menu.Join(&o);
    };

    Game game;
    CoopHostMenu::Menu menu(game.hooks());
    // The bug: the room line alone (what 0.11.12 and before copied) is refused before the relay is ever asked.
    CHECK(CoopTitleMenu::RelayLineWithoutPassword(relay_room));
    CHECK(join_with(menu, relay_room) == 0);
    CHECK(status_of(menu).problem == HOS_COOP_PROBLEM_NO_PASSWORD);   // (refused here: the relay never asked)

    // The fix: the line the host copies now has the password after it; pasted, it reaches the relay and the game
    // connects with the host's password.
    const std::string shared = CoopTitleMenu::RelayShareLine(relay_room, password);
    CHECK(shared == relay_room + " " + password);
    CHECK_FALSE(CoopTitleMenu::RelayLineWithoutPassword(shared));
    REQUIRE(join_with(menu, shared) == 1);
    REQUIRE(wait_for([&] { return status_of(menu).state == HOS_COOP_CONNECTED; }, 5000));
    CHECK(game.target()->password == password);
    CHECK(game.target()->port == relay_port);
    menu.Leave();
    // Pasted with the room in another case, or from a chat with spaces around it: the same room.
    REQUIRE(join_with(menu, "  " + CoopTitleMenu::RelayShareLine("drumstick@127.0.0.1:" + std::to_string(relay_port),
                                                                  password) + "  ") == 1);
    REQUIRE(wait_for([&] { return status_of(menu).state == HOS_COOP_CONNECTED; }, 5000));
    CHECK(game.target()->password == password);
    menu.Leave();

    done = true;
    serve.join();
    link.stop();
    // (read once the serving thread is done) The relay heard only the two joins with the password, both right: the
    // line without it never reached the relay, so nothing of it was in the relay's journal or counts.
    CHECK(relay_server.relay().stats().lookups_wrong == 0);
    CHECK(relay_server.relay().stats().lookups_ok >= 2);
}

TEST_CASE("host menu: a broken invite code is explained, not used as an address") {
    Game game;
    CoopHostMenu::Menu menu(game.hooks());
    HosCoopJoinOptions o{};
    o.size = sizeof o;
    o.target = "ABCDE-FGHJK-LMNPQ-RSTUV-WXYZ2-34567";  // the right letters, not a real code
    CHECK(menu.Join(&o) == 0);
    CHECK(status_of(menu).state == HOS_COOP_FAILED);
    CHECK(game.connects == 0);
}

TEST_CASE("host menu: Host with an invite code, and a second game joins with only that code, through its helper") {
    EnetLife enet;
    FakeStun stun;
    Game host_game;
    CoopHostMenu::Hooks hh = host_game.hooks();
    std::mutex log_mutex;
    std::vector<std::string> log;
    hh.log = [&](const std::string& line) {
        std::lock_guard lock(log_mutex);
        log.push_back(line);
    };
    hh.stun_servers = std::vector<nat::Addr>{stun.address()};
    hh.allow_private = true;  // 127.0.0.1 is not an internet address
    CoopHostMenu::Menu host(hh);
    HosCoopHostOptions o = host_options();
    o.invite = 1;
    REQUIRE(host.HostStart(&o) == 1);
    REQUIRE(wait_for([&] { return status_of(host).invite_done != 0; }, 5000, [&] { stun.pump(); }));
    const HosCoopStatus hs = status_of(host);
    CHECK(hs.no_invite == 0);
    REQUIRE(hs.invite[0] != '\0');
    const nat::InviteRead read = nat::read_invite(hs.invite);
    // 127.0.0.1 is not an internet address: read, but refused for a real join.
    REQUIRE(read.error == nat::CodeError::kNotPublic);
    CHECK(read.invite.host.ip == 0x7F000001u);
    CHECK(read.invite.host.port == hs.port);
    CHECK(read.invite.password == std::string(hs.password));
    host_game.start_client();

    Game guest_game;
    CoopHostMenu::Hooks gh = guest_game.hooks();
    gh.log = hh.log;
    gh.stun_servers = std::vector<nat::Addr>{stun.address()};
    gh.helper_port = 0;  // any free one
    gh.allow_private = true;  // the invite holds 127.0.0.1
    CoopHostMenu::Menu guest(gh);
    HosCoopJoinOptions j{};
    j.size = sizeof j;
    j.target = hs.invite;
    j.name = "Navi";
    REQUIRE(guest.Join(&j) == 1);
    // The host's server answers the helper's signed probe: no answer code.
    REQUIRE(wait_for([&] { return status_of(guest).state == HOS_COOP_CONNECTED; }, 8000,
                     [&] {
                         stun.pump();
                         host_game.client->service(0);
                     }));
    CHECK(status_of(guest).answer[0] == '\0');
    const Target t = *guest_game.target();
    CHECK(t.server == "127.0.0.1");
    CHECK(t.port != hs.port);  // the helper's port, not the host's
    CHECK(t.password == std::string(hs.password));
    guest_game.start_client();
    REQUIRE(wait_joined(host, 2, {host_game.client.get(), guest_game.client.get()}, 8000, [&] {
        host_game.client->service(0);
        guest_game.client->service(0);
    }));

    guest_game.client->stop();
    guest.Leave();
    host_game.client->stop();
    host.Leave();
    CHECK(guest_game.disconnects == 1);
    CHECK(host_game.disconnects == 1);
    // The game's log never holds the invite code or the join password.
    std::lock_guard lock(log_mutex);
    CHECK_FALSE(log.empty());
    for (const auto& line : log) {
        CHECK(line.find(hs.invite) == std::string::npos);
        CHECK(line.find(hs.password) == std::string::npos);
    }
}

// A host's router as a UDP proxy on 127.0.0.1 in front of its server: what reaches it goes to the server, the server's
// answers go back to whoever sent last. cut: everything is dropped (a direct way that died).
struct CutProxy {
    ENetSocket socket = ENET_SOCKET_NULL;
    nat::Addr server;
    std::optional<nat::Addr> client;
    std::atomic<bool> cut{false};
    std::atomic<int> forwarded{0};
    explicit CutProxy(nat::Addr to) : server(to) {
        socket = enet_socket_create(ENET_SOCKET_TYPE_DATAGRAM);
        ENetAddress local = nat::to_enet(nat::Addr{0x7F000001u, 0});
        REQUIRE(enet_socket_bind(socket, &local) == 0);
        enet_socket_set_option(socket, ENET_SOCKOPT_NONBLOCK, 1);
    }
    ~CutProxy() { enet_socket_destroy(socket); }
    nat::Addr address() const {
        ENetAddress a{};
        enet_socket_get_address(socket, &a);
        return nat::Addr{0x7F000001u, a.port};
    }
    void pump() {
        std::uint8_t data[4096];
        for (;;) {
            ENetAddress from{};
            ENetBuffer in;
            in.data = data;
            in.dataLength = sizeof data;
            const int n = enet_socket_receive(socket, &from, &in, 1);
            if (n <= 0) {
                return;
            }
            if (cut) {
                continue;
            }
            const nat::Addr who = nat::from_enet(from);
            std::optional<nat::Addr> to;
            if (who == server) {
                to = client;
            } else {
                client = who;
                to = server;
            }
            if (!to) {
                continue;
            }
            ENetAddress out = nat::to_enet(*to);
            ENetBuffer buffer;
            buffer.data = data;
            buffer.dataLength = static_cast<std::size_t>(n);
            enet_socket_send(socket, &out, &buffer, 1);
            ++forwarded;
        }
    }
};

// design-room-direct-way-0144 fault C (test 6): Menu A hosts a private room with an invite, Menu B joins by the
// room's name and password and gets the direct way (through A's "router", the proxy). The proxy is cut: B's helper
// goes to the relay after the client's own silence time, and B's client is in again through the relay on the same
// 127.0.0.1 port, with one "silent" line and no new connect.
TEST_CASE("host menu: a room's direct way that dies goes back to the relay, same 127.0.0.1 port") {
    namespace relay = coop::server::relay;
    EnetLife enet;
    relay::RelayServer relay_server(0, 0x7F000001u, relay::RelayConfig{});  // (127.0.0.1 only)
    REQUIRE(relay_server.start());
    const std::uint16_t relay_port = relay_server.port();
    HosCoopHostOptions o = host_options();
    CutProxy proxy(nat::Addr{0x7F000001u, o.port});
    FakeStun host_stun;
    host_stun.answer_as = proxy.address();   // (the host's internet address: its router, the proxy)
    FakeStun guest_stun;
    guest_stun.answer_as = nat::Addr{0x7F000001u, free_port()};   // (nobody there: the host's punches go nowhere)
    std::atomic<bool> done{false};
    std::thread serve([&] {
        while (!done) {
            relay_server.service(1);
            host_stun.pump();
            guest_stun.pump();
            proxy.pump();
        }
    });
    struct Stop {
        std::atomic<bool>& done;
        std::thread& serve;
        ~Stop() {
            done = true;
            if (serve.joinable()) serve.join();
        }
    } stop_serving{done, serve};

    std::mutex log_mutex;
    std::vector<std::string> log;
    const auto lines_with = [&](const std::string& part) {
        std::lock_guard lock(log_mutex);
        int n = 0;
        for (const auto& line : log) n += line.find(part) != std::string::npos ? 1 : 0;
        return n;
    };
    Game host_game;
    CoopHostMenu::Hooks hh = host_game.hooks();
    hh.log = [&](const std::string& line) {
        std::lock_guard lock(log_mutex);
        log.push_back(line);
    };
    hh.stun_servers = std::vector<nat::Addr>{host_stun.address()};
    hh.allow_private = true;  // 127.0.0.1 is not an internet address
    CoopHostMenu::Menu host(hh);
    const std::string relay_via = "127.0.0.1:" + std::to_string(relay_port);
    o.invite = 1;
    o.relay_via = relay_via.c_str();
    o.relay_room = "Forest-Gang";
    REQUIRE(host.HostStart(&o) == 1);
    REQUIRE(wait_for([&] { return status_of(host).invite_done != 0 && status_of(host).relay_room[0] != '\0'; }, 8000));
    const HosCoopStatus hs = status_of(host);
    REQUIRE(hs.invite[0] != '\0');
    host_game.start_client();

    Game guest_game;
    CoopHostMenu::Hooks gh = guest_game.hooks();
    gh.log = hh.log;
    gh.stun_servers = std::vector<nat::Addr>{guest_stun.address()};
    gh.helper_port = 0;  // any free one
    gh.allow_private = true;
    gh.direct_silence_ms = 1500;
    CoopHostMenu::Menu guest(gh);
    const std::string target = "Forest-Gang@" + relay_via;
    HosCoopJoinOptions j{};
    j.size = sizeof j;
    j.target = target.c_str();
    j.password = hs.password;
    j.name = "Navi";
    REQUIRE(guest.Join(&j) == 1);
    REQUIRE(wait_for([&] { return status_of(guest).state == HOS_COOP_CONNECTED; }, 15000,
                     [&] { host_game.client->service(0); }));
    const Target t = *guest_game.target();
    CHECK(t.server == "127.0.0.1");
    CHECK(t.port != relay_port);
    CHECK(t.first_way == "straight");
    CHECK(lines_with("coop: join: direct way: result straight, ") == 1);
    guest_game.start_client(1500);
    REQUIRE(wait_joined(host, 2, {host_game.client.get(), guest_game.client.get()}, 10000, [&] {
        host_game.client->service(0);
        guest_game.client->service(0);
    }));
    CHECK(proxy.forwarded > 0);
    CHECK(relay_server.relay().stats().to_host == 0);   // (read racily, but a count: no game datagram on the relay yet)

    // The direct way dies.
    proxy.cut = true;
    bool dropped = false;
    REQUIRE(wait_for(
        [&] {
            return dropped && guest_game.client->state() == coop::net::State::connected &&
                   lines_with("now through the relay") == 1;
        },
        30000,
        [&] {
            host_game.client->service(0);
            guest_game.client->service(0);
            if (guest_game.client->state() != coop::net::State::connected) dropped = true;
        }));
    CHECK(lines_with("coop: join: direct way: silent ") == 1);
    CHECK(guest_game.connects == 1);   // (the same 127.0.0.1 port: no new connect)
    {
        std::lock_guard lock(log_mutex);
        for (const auto& line : log) {
            if (line.rfind("coop: join: direct way", 0) != 0) continue;
            CAPTURE(line);
            CHECK(line.find("127.0.0.1") == std::string::npos);   // (no address in a room's lines)
        }
    }

    guest_game.client->stop();
    guest.Leave();
    host_game.client->stop();
    host.Leave();
    done = true;
    serve.join();
    CHECK(relay_server.relay().stats().to_host > 0);   // (B's game went through the relay at the end)
}

TEST_CASE("host menu: CopyText cuts to fit and always ends the string") {
    char out[6];
    CoopHostMenu::CopyText(out, sizeof out, "abcdefgh");
    CHECK(std::string(out) == "abcde");
    CoopHostMenu::CopyText(out, sizeof out, "ab");
    CHECK(std::string(out) == "ab");
}

TEST_CASE("host menu: Host takes up to 16 players by default, as coop_server") {
    CHECK(CoopHostMenu::HostMaxPlayers(0) == 16);  // none asked: the server's default (kDefaultMaxPlayers)
    CHECK(CoopHostMenu::HostMaxPlayers(4) == 4);
    CHECK(CoopHostMenu::HostMaxPlayers(16) == 16);
    CHECK(CoopHostMenu::HostMaxPlayers(40) == 16);  // more than the protocol has numbers for
}

// HosCoopHostOptions::difficulty (the lobby's, picked as it was made) as the server's start choice.
TEST_CASE("host menu: the lobby's difficulty from the host options, scaled for an older caller") {
    using coop::protocol::DifficultyPreset;
    CHECK(CoopHostMenu::HostDifficulty(0, 0, 0, 0) == coop::protocol::DifficultyChoice{});   // (older caller: 0)
    CHECK(CoopHostMenu::HostDifficulty(9, 100, 100, 100) == coop::protocol::DifficultyChoice{});
    const auto easy = CoopHostMenu::HostDifficulty(1, 0, 0, 0);
    CHECK(easy.auto_scale);   // (scaled unless the host turned it off)
    CHECK(easy.preset == DifficultyPreset::easy);
    CHECK_FALSE(CoopHostMenu::HostDifficulty(3, 0, 0, 0, true).auto_scale);
    CHECK(CoopHostMenu::HostDifficulty(2, 0, 0, 0).preset == DifficultyPreset::normal);
    CHECK(CoopHostMenu::HostDifficulty(3, 0, 0, 0).preset == DifficultyPreset::hard);
    const auto custom = CoopHostMenu::HostDifficulty(4, 150, 900, 100);
    CHECK(custom.preset == DifficultyPreset::custom);
    CHECK(custom.custom == coop::protocol::DifficultyValues{150, 400, 100, 150, 400});   // (within the sliders' ends)
    // The struct's tail: an older caller's size stops before it.
    CHECK(offsetof(HosCoopHostOptions, difficulty) >= offsetof(HosCoopHostOptions, bans_file) + sizeof(const char*));
}

TEST_CASE("host menu: the same helper nonce and port for the same invite on this PC, others differ") {
    const coop::server::nat::Addr host{0xCB007105u, 27510};
    const auto a = CoopHostMenu::RejoinIds("pc-one", "PW", host);
    const auto b = CoopHostMenu::RejoinIds("pc-one", "PW", host);
    CHECK(a.nonce == b.nonce);
    CHECK(a.public_port == b.public_port);
    CHECK(a.public_port >= 40000);
    CHECK(a.public_port < 60000);
    CHECK(CoopHostMenu::RejoinIds("pc-two", "PW", host).nonce != a.nonce);   // two friends, one invite
    CHECK(CoopHostMenu::RejoinIds("pc-one", "PW2", host).nonce != a.nonce);  // another session
}

TEST_CASE("host menu: Paste answer code says plainly what was wrong with the clipboard") {
    using CoopHostMenu::ReadPastedAnswer;
    namespace nat = coop::server::nat;
    constexpr std::uint64_t now = 1'800'000'000;
    nat::Answer a;
    a.guest = nat::Addr{0xC6336402u, 40001};
    a.nonce = {1, 2, 3, 4, 5, 6, 7, 8};
    a.time = static_cast<std::uint32_t>(now);
    const std::string answer = nat::make_answer(a, "join-pw");
    const std::string invite = nat::make_invite(nat::Invite{nat::Addr{0xCB007105u, 27510}, "join-pw"}).value();

    const auto taken = ReadPastedAnswer("ROXAS \xE2\x80\x94 Today at 9:41 PM\n`" + answer + "`", invite, "join-pw", now);
    CHECK(taken.ok);
    CHECK(taken.line.find("taken") != std::string::npos);

    const auto locked = ReadPastedAnswer(std::nullopt, invite, "join-pw", now);
    CHECK_FALSE(locked.ok);
    CHECK(locked.line.find("could not be read") != std::string::npos);
    for (const std::string& empty : {std::string(), std::string(" \r\n"), std::string("\xE2\x80\x8B")}) {
        const auto e = ReadPastedAnswer(empty, invite, "join-pw", now);
        CHECK_FALSE(e.ok);
        CHECK(e.line.find("clipboard is empty") != std::string::npos);
    }
    const auto own = ReadPastedAnswer(invite, invite, "join-pw", now);
    CHECK_FALSE(own.ok);
    CHECK(own.line.find("your own invite code") != std::string::npos);
    const auto own_in_chat = ReadPastedAnswer("me: " + invite, invite, "join-pw", now);
    CHECK(own_in_chat.line.find("your own invite code") != std::string::npos);
    const auto other_invite =
        ReadPastedAnswer(nat::make_invite(nat::Invite{nat::Addr{0xCB007106u, 27510}, "x"}).value(), invite, "join-pw", now);
    CHECK(other_invite.line.find("invite code, not an answer code") != std::string::npos);
    const auto cjk = ReadPastedAnswer("\xE3\x81\x93\xE3\x82\x93 \xF0\x9F\x98\x80", invite, "join-pw", now);   // not empty
    CHECK(cjk.line.find("No answer code found") != std::string::npos);
    const auto words = ReadPastedAnswer("send me the code pls", invite, "join-pw", now);
    CHECK(words.line.find("No answer code found") != std::string::npos);
    const auto stale = ReadPastedAnswer(answer, invite, "join-pw", now + 3600);
    CHECK(stale.line.find("10 minutes") != std::string::npos);
    const auto old_invite = ReadPastedAnswer(answer, invite, "other-pw", now);
    CHECK(old_invite.line.find("another invite code") != std::string::npos);
}

TEST_CASE("host menu: Host on a custom port: a manual IP and port join gets in with the host's own password only") {
    EnetLife enet;
    Game host_game, join_game;
    CoopHostMenu::Menu host_menu(host_game.hooks());
    CoopHostMenu::Menu join_menu(join_game.hooks());

    HosCoopHostOptions ho = host_options();
    ho.port = free_port();
    const std::uint16_t asked = ho.port;
    ho.password = "pr230-secret";   // server_password; with none it is random, inside the invite code
    REQUIRE(host_menu.HostStart(&ho) == 1);
    REQUIRE(wait_for([&] { return status_of(host_menu).state == HOS_COOP_HOSTING; }, 3000));
    CHECK(status_of(host_menu).port == asked);

    const std::string addr = "127.0.0.1:" + std::to_string(status_of(host_menu).port);
    HosCoopJoinOptions jo{};
    jo.size = sizeof jo;
    jo.name = "Link";
    jo.target = addr.c_str();
    jo.password = "pr230-secret";
    REQUIRE(join_menu.Join(&jo) == 1);
    REQUIRE(wait_for([&] { return status_of(join_menu).state == HOS_COOP_CONNECTED && join_game.target().has_value(); }, 3000));
    CHECK(join_game.target()->server == "127.0.0.1");
    CHECK(join_game.target()->port == asked);
    join_game.start_client();
    REQUIRE(wait_joined(host_menu, 1, {join_game.client.get()}, 5000, [&] { join_game.client->service(1); }));

    join_game.client->stop();
    join_menu.Leave();
    host_menu.Leave();
}

TEST_CASE("host menu: with approve_joins the host's game is asked about a new player, and its answer lets them in") {
    EnetLife enet;
    Game game;
    CoopHostMenu::Menu menu(game.hooks());
    HosCoopHostOptions o = host_options();
    o.approve_joins = 1;
    REQUIRE(menu.HostStart(&o) == 1);
    REQUIRE(wait_for([&] { return status_of(menu).state == HOS_COOP_HOSTING && game.target().has_value(); }, 3000));
    game.start_client();
    // The host's own game is never asked about: it is the first in.
    // (and the host's count of 1 seen, so the players == 1 check below is not a stale 0 from the host thread)
    REQUIRE(wait_joined(menu, 1, {game.client.get()}, 5000, [&] { game.client->service(1); }));

    const Target t = *game.target();
    coop::net::ClientConfig config;
    config.host = t.server;
    config.port = t.port;
    config.hello.build_id = "host menu test";
    config.hello.game_build_id = "e0f3ccfaf50065ae";
    config.hello.game_version = "1.1.1";
    config.hello.nickname = "Riley";
    config.join_password = t.password;
    coop::net::Client riley(std::move(config));
    REQUIRE(riley.start());
    std::optional<coop::protocol::JoinKnock> asked;
    bool waiting = false;
    REQUIRE(wait_for([&] { return asked.has_value() && waiting; }, 5000, [&] {
        game.client->service(1);
        riley.service(1);
        while (auto e = game.client->next_event()) {
            if (const auto* k = std::get_if<coop::protocol::JoinKnock>(&e->message)) asked = *k;
        }
        while (auto e = riley.next_event()) {
            waiting = waiting || e->kind == coop::net::EventKind::waiting_for_host;
        }
    }));
    CHECK(asked->nickname == "Riley");
    CHECK(riley.state() == coop::net::State::handshaking);
    CHECK(status_of(menu).players == 1);
    REQUIRE(game.client->send(coop::protocol::JoinAllow{asked->knock, true, false}));
    REQUIRE(wait_joined(menu, 2, {game.client.get(), &riley}, 5000, [&] {
        game.client->service(1);
        riley.service(1);
    }));
    riley.stop();
    game.client->stop();
    menu.Leave();
}

TEST_CASE("host menu: the process memory line reads this process's numbers (row 260)") {
  const std::string line = CoopHostMenu::ProcessMemoryText();
  CHECK(line.rfind("process:", 0) == 0);
#ifdef _WIN32
  CHECK(line.find(" private ") != std::string::npos);
  CHECK(line.find(", handles ") != std::string::npos);
  // fps-spike-0121: the periodic line walks no heap (each walk froze the game 80-100 ms)
  CHECK(line.find("heaps") == std::string::npos);
  // Row 271: the heap split, on demand only (OOT_COOP_MEMORY_HEAPS=1): every heap summed, and private outside them
  const std::string heaps = CoopHostMenu::ProcessHeapsText();
  CHECK(heaps.rfind("all ", 0) == 0);
  CHECK(heaps.find(" heaps: allocated ") != std::string::npos);
  CHECK(heaps.find("; outside the heaps ") != std::string::npos);
#else
  CHECK(line.find("VmRSS") != std::string::npos);
#endif
  CHECK(CoopHostMenu::kMemoryLineMs == 30'000);
}

TEST_CASE("host menu: the memory line stays cheap with a big heap, the heap split is opt-in (fps-spike-0121)") {
  // ~64 MB in 1M small blocks: HeapSummary walks them (tens of ms, ~170 ms at the game's 1.1 GB); the counters do not
  std::vector<std::unique_ptr<char[]>> blocks;
  blocks.reserve(1'000'000);
  for (int i = 0; i < 1'000'000; ++i) {
    blocks.emplace_back(new char[48 + (i % 5) * 8]);
  }
  // The fastest of 10 reads: a loaded PC can stop this thread in some of them, but a heap walk is in every one.
  double ms = 1e9;
  for (int i = 0; i < 10; ++i) {
    const auto t0 = std::chrono::steady_clock::now();
    const std::string text = CoopHostMenu::ProcessMemoryText();
    ms = (std::min)(ms, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    CHECK_FALSE(text.empty());
  }
  CHECK(ms < 5.0);   // ~0.01 ms here; a heap walk alone is more than 5 ms
  CHECK(std::string(CoopHostMenu::kMemoryHeapsEnv) == "OOT_COOP_MEMORY_HEAPS");
#ifdef _WIN32
  CHECK(CoopHostMenu::MemoryHeapsOn() == (std::getenv("OOT_COOP_MEMORY_HEAPS") != nullptr &&
                                          std::string(std::getenv("OOT_COOP_MEMORY_HEAPS")) == "1"));
#endif
}

TEST_CASE("host menu: every game's memory line is due once a minute, the first at once (row 271)") {
  std::uint64_t next = 0;
  CHECK(CoopHostMenu::MemoryLineDue(5'000, next));
  CHECK(next == 5'000 + CoopHostMenu::kGameMemoryLineMs);
  CHECK_FALSE(CoopHostMenu::MemoryLineDue(5'001, next));
  CHECK_FALSE(CoopHostMenu::MemoryLineDue(64'999, next));
  CHECK(CoopHostMenu::MemoryLineDue(65'000, next));
  CHECK(next == 125'000);
  CHECK(CoopHostMenu::kGameMemoryLineMs == 60'000);
}

TEST_CASE("host menu: the PC's free commit reads a number (issue #242)") {
  const auto free_mb = CoopHostMenu::CommitFreeMb();
  REQUIRE(free_mb.has_value());   // Windows: GlobalMemoryStatusEx; Linux: /proc/meminfo
  CHECK(*free_mb > 0);
}

TEST_CASE("host menu: an allocation failure in the memory line's job ends the job, not the game (issue #242)") {
  // The once-a-minute memory line (and #242's low-memory warning) runs in a CoopOffFrame::Slot job: a std::bad_alloc
  // near the commit limit is caught there; the next minute's job starts as usual.
  CoopOffFrame::Slot slot;
  std::atomic<int> ran{0};
  REQUIRE(slot.Start([&ran] {
    ++ran;
    throw std::bad_alloc();
  }));
  for (int i = 0; i < 500 && slot.Busy(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(2));
  CHECK_FALSE(slot.Busy());
  REQUIRE(slot.Start([&ran] { ++ran; }));
  for (int i = 0; i < 500 && slot.Busy(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(2));
  CHECK(ran.load() == 2);
}

TEST_CASE("host menu: the autotest's in-game host reads PORT:PASSWORD and nothing else (row 260)") {
  const auto ok = CoopHostMenu::ParseTestHost("27520:autotest-pass");
  REQUIRE(ok.has_value());
  CHECK(ok->first == 27520);
  CHECK(ok->second == "autotest-pass");
  CHECK(CoopHostMenu::ParseTestHost("1:x").has_value());
  CHECK(CoopHostMenu::ParseTestHost("65535:" + std::string(64, 'p')).has_value());
  CHECK_FALSE(CoopHostMenu::ParseTestHost(""));
  CHECK_FALSE(CoopHostMenu::ParseTestHost("27520"));
  CHECK_FALSE(CoopHostMenu::ParseTestHost("27520:"));
  CHECK_FALSE(CoopHostMenu::ParseTestHost(":pass"));
  CHECK_FALSE(CoopHostMenu::ParseTestHost("0:pass"));
  CHECK_FALSE(CoopHostMenu::ParseTestHost("65536:pass"));
  CHECK_FALSE(CoopHostMenu::ParseTestHost("123456:pass"));
  CHECK_FALSE(CoopHostMenu::ParseTestHost("27x20:pass"));
  CHECK_FALSE(CoopHostMenu::ParseTestHost("27520:two words"));
  CHECK_FALSE(CoopHostMenu::ParseTestHost("27520:" + std::string(65, 'p')));
  CHECK(std::string(CoopHostMenu::kTestHostEnv) == "LICHII_COOP_TEST_HOST");
}

// Rows 608/610: Stop hosting / Leave in the Multiplayer menu froze the game 201 ms: Leave joined the host thread,
// which serves 200 ms after our own client's goodbye, on the game's thread under CoopPause's g_mutex. LeaveSoon only
// asks; the next start's thread waits for the old one, so the port is never bound twice.
TEST_CASE("host menu: LeaveSoon returns at once, and Host right after starts only once the old goodbye is out") {
    EnetLife enet;
    Game game;
    std::atomic<int> disconnects_at_second_connect{-1};
    CoopHostMenu::Hooks h = game.hooks();
    h.connect = [&](const Target& t) {
        std::lock_guard lock(game.mutex);
        game.asked = t;
        if (++game.connects == 2) disconnects_at_second_connect = game.disconnects.load();
        return true;
    };
    // The old session's end is held in its goodbye until the test lets it go: a LeaveSoon or HostStart that waited for
    // it would only be back once the hold gives up (no "< 20 ms", which a loaded PC's scheduler alone passes).
    std::atomic<bool> may_end{false}, gave_up{false};
    h.disconnect = [&] {
        ++game.disconnects;
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        while (!may_end && !gave_up) {
            if (std::chrono::steady_clock::now() >= until) gave_up = true;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    };
    CoopHostMenu::Menu menu(std::move(h));
    HosCoopHostOptions o = host_options();
    REQUIRE(menu.HostStart(&o) == 1);
    REQUIRE(wait_for([&] { return status_of(menu).state == HOS_COOP_HOSTING && game.target().has_value(); }, 3000));

    using clock = std::chrono::steady_clock;
    const auto ms_since = [](clock::time_point t) {
        return std::chrono::duration_cast<std::chrono::milliseconds>(clock::now() - t).count();
    };
    const std::uint16_t first_port = status_of(menu).port;
    menu.LeaveSoon();
    CHECK_FALSE(gave_up);                          // (back while the old session is still held)
    CHECK(status_of(menu).state == HOS_COOP_IDLE);

    REQUIRE(menu.HostStart(&o) == 1);  // the same port
    CHECK_FALSE(gave_up);
    {
        std::lock_guard lock(game.mutex);
        CHECK(game.connects == 1);                 // (the new session waits for the old one's end, on its own thread)
    }
    const auto let_go = clock::now();
    may_end = true;
    REQUIRE(wait_for([&] {
        std::lock_guard lock(game.mutex);
        return game.connects == 2;
    }, 3000));
    CHECK(ms_since(let_go) >= 150);                // the old session served its goodbye first
    CHECK(disconnects_at_second_connect == 1);     // and its disconnect came before this connect, once
    REQUIRE(wait_for([&] { return status_of(menu).state == HOS_COOP_HOSTING; }, 3000));
    // bound: the old server was closed first. (Another program can take the free port before the first Host does; that
    // one then sits on the next port, and this says nothing.)
    if (first_port == o.port) CHECK(status_of(menu).port == o.port);

    menu.LeaveSoon();
    menu.LeaveSoon();  // twice is fine
    menu.Leave();      // waits for the end
    CHECK(game.disconnects == 2);
    CHECK(status_of(menu).state == HOS_COOP_IDLE);
}

// fix-menu-step-stall-0152: a session by a plain address has no thread of its own; its goodbye (CoopHook::End joins the
// network's thread) ran on the game's thread, under the menu's lock.
TEST_CASE("host menu: LeaveSoon from a plain address returns at once too, and the next start waits for its goodbye") {
    EnetLife enet;
    Game game;
    std::atomic<bool> may_end{false}, gave_up{false};
    CoopHostMenu::Hooks h = game.hooks();
    h.disconnect = [&] {
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        while (!may_end && !gave_up) {
            if (std::chrono::steady_clock::now() >= until) gave_up = true;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        ++game.disconnects;
    };
    CoopHostMenu::Menu menu(std::move(h));
    HosCoopJoinOptions j{};
    j.size = sizeof j;
    j.target = "127.0.0.1:27600";
    j.password = "pw-direct";
    REQUIRE(menu.Join(&j) == 1);
    menu.LeaveSoon();
    CHECK_FALSE(gave_up);
    CHECK(game.disconnects == 0);   // (still saying goodbye)
    CHECK(status_of(menu).state == HOS_COOP_IDLE);
    HosCoopHostOptions o = host_options();
    REQUIRE(menu.HostStart(&o) == 1);
    CHECK_FALSE(gave_up);
    {
        std::lock_guard lock(game.mutex);
        CHECK(game.connects == 1);   // (the join's: the host's own waits)
    }
    may_end = true;
    REQUIRE(wait_for([&] { return status_of(menu).state == HOS_COOP_HOSTING; }, 3000));
    CHECK(game.disconnects == 1);
    menu.Leave();
    CHECK(game.disconnects == 2);
    CHECK(status_of(menu).state == HOS_COOP_IDLE);
}

TEST_CASE("host menu: a Host stopped before the old session ended never starts") {
    EnetLife enet;
    Game game;
    CoopHostMenu::Menu menu(game.hooks());
    HosCoopHostOptions o = host_options();
    REQUIRE(menu.HostStart(&o) == 1);
    REQUIRE(wait_for([&] { return status_of(menu).state == HOS_COOP_HOSTING && game.target().has_value(); }, 3000));
    menu.LeaveSoon();
    REQUIRE(menu.HostStart(&o) == 1);
    menu.LeaveSoon();   // (the old one is still saying goodbye)
    CHECK(status_of(menu).state == HOS_COOP_IDLE);
    menu.Leave();
    CHECK(game.connects == 1);
    CHECK(game.disconnects == 1);
    CHECK(status_of(menu).state == HOS_COOP_IDLE);
}

TEST_CASE("host menu: the server's problem as the menu's number: a port the router forwards already is its own") {
    using coop::server::HostProblem;
    using CoopHostMenu::ProblemOf;
    CHECK(ProblemOf(HostProblem::kNone) == HOS_COOP_PROBLEM_NONE);
    CHECK(ProblemOf(HostProblem::kNoPassword) == HOS_COOP_PROBLEM_NO_PASSWORD);
    CHECK(ProblemOf(HostProblem::kPortTaken) == HOS_COOP_PROBLEM_PORT_TAKEN);
    CHECK(ProblemOf(HostProblem::kUpnp) == HOS_COOP_PROBLEM_UPNP_REFUSED);
    CHECK(ProblemOf(HostProblem::kUpnpPortTaken) == HOS_COOP_PROBLEM_UPNP_PORT_TAKEN);
    CHECK(ProblemOf(HostProblem::kRelay) == HOS_COOP_PROBLEM_RELAY_FAILED);
    CHECK(ProblemOf(HostProblem::kNoInvite) == HOS_COOP_PROBLEM_NO_INVITE_CODE);
    CHECK(ProblemOf(HostProblem::kSymmetric) == HOS_COOP_PROBLEM_SYMMETRIC_NAT);
}

namespace {

// A fake squadala-steam-link (design-steam-relay-0144): answers the module's control lines over 127.0.0.1 as the
// program does (steam_link/README.md), so Host and Join are tested without Steam.
struct FakeSteamLink {
    std::mutex mutex;
    std::vector<std::string> heard;
    std::string answer_host = "READY S-01G00000ABCDE";
    std::string after_host;   // (said right after answer_host: a link that stops once its lobby was ready)
    std::string answer_join = "OPEN 27999";
    std::string answer_meet = "ME 200";              // (Steam ways: MEET's answer)
    std::string answer_dial = "OPEN 27998 27997";    // (and DIAL's)
    std::string answer_link = "LINK 27996";          // (and LINK's, Addendum 0151)
    std::vector<std::string> to_say;                 // (tell: said on the helper's next idle round)
    std::vector<std::string> answer_friends;   // (FRIENDS: these lines, then "FRIENDS <n>")
    std::atomic<int> friends_asked{0};
    std::atomic<bool> stop{false};
    std::thread thread;
    ~FakeSteamLink() {
        stop = true;
        if (thread.joinable()) thread.join();
    }
    CoopHostMenu::Hooks add(CoopHostMenu::Hooks h) {
        h.steam_helper = [] { return std::string("squadala-steam-link"); };
        h.steam_spawn = [this](const std::vector<std::string>& args, std::string& why) {
            if (args.size() != 3 || args[1] != "--control" || thread.joinable()) {
                why = "bad start";
                return false;
            }
            const auto port = static_cast<std::uint16_t>(std::stoi(args[2]));
            thread = std::thread([this, port] { run(port); });
            return true;
        };
        return h;
    }
    void run(std::uint16_t control) {
        const ENetSocket s = enet_socket_create(ENET_SOCKET_TYPE_DATAGRAM);
        ENetAddress local = nat::to_enet(nat::Addr{0x7F000001u, 0});
        enet_socket_bind(s, &local);
        enet_socket_set_option(s, ENET_SOCKOPT_NONBLOCK, 1);
        const ENetAddress to = nat::to_enet(nat::Addr{0x7F000001u, control});
        const auto say = [&](const std::string& line) {
            std::string text = "SQSL 1 " + line;
            ENetBuffer b;
            b.data = text.data();
            b.dataLength = text.size();
            enet_socket_send(s, &to, &b, 1);
        };
        say("STEAM on");
        while (!stop) {
            char data[512];
            ENetAddress from{};
            ENetBuffer b;
            b.data = data;
            b.dataLength = sizeof data;
            const int n = enet_socket_receive(s, &from, &b, 1);
            if (n <= 0) {
                std::vector<std::string> now;
                {
                    std::lock_guard lock(mutex);
                    now.swap(to_say);
                }
                for (const std::string& l : now) say(l);
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
                continue;
            }
            std::string line(data, static_cast<std::size_t>(n));
            if (line.rfind("SQSL 1 ", 0) != 0) continue;
            line.erase(0, 7);
            {
                std::lock_guard lock(mutex);
                heard.push_back(line);
            }
            if (line.rfind("HOST ", 0) == 0) {
                say(answer_host);
                if (!after_host.empty()) say(after_host);
            } else if (line.rfind("JOIN ", 0) == 0) {
                say(answer_join);
            } else if (line == "FRIENDS") {
                ++friends_asked;
                for (const std::string& f : answer_friends) say(f);
                say("FRIENDS " + std::to_string(answer_friends.size()));
            } else if (line.rfind("MEET ", 0) == 0) {
                say(answer_meet);
            } else if (line.rfind("DIAL ", 0) == 0) {
                say(answer_dial);
            } else if (line == "LINK") {
                say(answer_link);
            } else if (line == "QUIT") {
                break;
            }
        }
        enet_socket_destroy(s);
    }
    void tell(const std::string& l) {
        std::lock_guard lock(mutex);
        to_say.push_back(l);
    }
    std::string line(const std::string& head) {
        std::lock_guard lock(mutex);
        for (const std::string& l : heard) {
            if (l.rfind(head, 0) == 0) return l;
        }
        return {};
    }
    std::size_t count(const std::string& exact) {
        std::lock_guard lock(mutex);
        return static_cast<std::size_t>(std::count(heard.begin(), heard.end(), exact));
    }
};

}  // namespace

TEST_CASE("host menu: a Steam code is S- and 13 letters or digits, typed loosely, and never a name to look up") {
    CHECK(CoopSteamLink::IsSteamCode("S-01G00000ABCDE"));
    CHECK(CoopSteamLink::IsSteamCode(" s-01g00-000abcde "));
    CHECK(CoopSteamLink::IsSteamCode("S-0IG0O000ABCDE"));   // (I/L read as 1, O as 0)
    CHECK_FALSE(CoopSteamLink::IsSteamCode("S-01G00000ABCD"));   // 12
    CHECK_FALSE(CoopSteamLink::IsSteamCode("S-Z1G00000ABCDE"));  // more than 64 bits
    CHECK_FALSE(CoopSteamLink::IsSteamCode("S-01G00000ABCDU"));  // U is no symbol
    CHECK_FALSE(CoopSteamLink::IsSteamCode("01G00000ABCDE"));
    CHECK_FALSE(CoopTitleMenu::NeedsNameLookup("S-01G00000ABCDE"));
    CHECK(CoopTitleMenu::NeedsNameLookup("s-host.example"));
    // The host's line: the Steam code first when there is one, the join password after it when copied.
    CHECK(CoopTitleMenu::HostShareText("room@r", "CODE@r", "INV", "pw", true, "S-01G00000ABCDE") == "S-01G00000ABCDE pw");
    CHECK(CoopTitleMenu::HostShareText("room@r", "CODE@r", "INV", "pw", false, "S-01G00000ABCDE") == "S-01G00000ABCDE");
    CHECK(CoopTitleMenu::HostShareText("room@r", "", "", "pw", false) == "room@r");
    CHECK(std::string(CoopTitleMenu::HostShareWords("room@r", "", "S-01G00000ABCDE")) == "Steam code");
    const auto read = CoopTitleMenu::ReadJoin("S-01G00000ABCDE pw-steam", {});
    REQUIRE(std::holds_alternative<CoopTitleMenu::JoinAddress>(read));
    CHECK(std::get<CoopTitleMenu::JoinAddress>(read).server == "S-01G00000ABCDE");
    CHECK(std::get<CoopTitleMenu::JoinAddress>(read).password == "pw-steam");
}

TEST_CASE("host menu: Host asks the Steam link for a lobby on its server's port and shows the Steam code, and Leave quits it") {
    EnetLife enet;
    Game game;
    FakeSteamLink fake;
    CoopHostMenu::Menu menu(fake.add(game.hooks()));
    HosCoopHostOptions o = host_options();
    REQUIRE(menu.HostStart(&o) == 1);
    REQUIRE(wait_for([&] { return status_of(menu).steam_state == HOS_COOP_STEAM_READY; }, 5000));
    const HosCoopStatus st = status_of(menu);
    CHECK(st.state == HOS_COOP_HOSTING);
    CHECK(std::string(st.steam_code) == "S-01G00000ABCDE");
    CHECK(fake.line("HOST ") == "HOST " + std::to_string(st.port) + " friends " +
                                    std::to_string(coop::protocol::kProtocolVersion) + " - Saria");   // (no room: "-")
    CHECK(fake.line("HOST ").find(st.password) == std::string::npos);   // (the password never goes to Steam)
    menu.Leave();
    CHECK(wait_for([&] { return !fake.line("QUIT").empty(); }, 3000));
}

namespace {

// design-lobby-sections-0144 phase 2: a Steam-friends-only host's options, with a relay, a room, UPnP and an invite
// asked as well (all of them must be shut), and the menu's log kept.
struct FriendsOnlyHost {
    Game game;
    FakeSteamLink fake;
    std::mutex log_mutex;
    std::vector<std::string> log;
    HosCoopHostOptions o = host_options();
    CoopHostMenu::Hooks hooks() {
        CoopHostMenu::Hooks h = fake.add(game.hooks());
        h.log = [this](const std::string& line) {
            std::lock_guard lock(log_mutex);
            log.push_back(line);
        };
        o.friends_only = 1;
        o.public_game = 1;   // (friends only wins)
        o.relay_via = "127.0.0.1:1";
        o.relay_room = "forest-gang";
        o.upnp = 1;
        o.invite = 1;
        o.same_network_open = 1;
        return h;
    }
    bool logged(const std::string& has) {
        std::lock_guard lock(log_mutex);
        return std::any_of(log.begin(), log.end(), [&](const std::string& l) { return l.find(has) != std::string::npos; });
    }
};

}  // namespace

TEST_CASE("host menu: Steam friends only: 127.0.0.1, no invite, relay, UPnP or LAN way, and the Steam link still starts") {
    EnetLife enet;
    FriendsOnlyHost f;
    CoopHostMenu::Menu menu(f.hooks());
    REQUIRE(menu.HostStart(&f.o) == 1);
    REQUIRE(wait_for([&] { return status_of(menu).steam_state == HOS_COOP_STEAM_READY; }, 5000));
    const HosCoopStatus st = status_of(menu);
    CHECK(st.state == HOS_COOP_HOSTING);
    CHECK(f.logged("Steam friends only: listening on 127.0.0.1"));
    CHECK(f.fake.line("HOST ") == "HOST " + std::to_string(st.port) + " friendsonly " +
                                      std::to_string(coop::protocol::kProtocolVersion) + " - Saria");
    CHECK(st.no_invite == 1);
    CHECK(st.same_network_open == 0);
    CHECK(st.upnp_open == 0);
    CHECK(std::string(st.relay_code).empty());
    CHECK(std::string(st.relay_room).empty());
    CHECK_FALSE(coop::protocol::is_public_join_password(st.password));   // (not a public game's: a password of its own)
    CHECK(std::string(st.steam_code) == "S-01G00000ABCDE");
    menu.Leave();
    CHECK(wait_for([&] { return !f.fake.line("QUIT").empty(); }, 3000));
}

TEST_CASE("host menu: Steam friends only: a Steam link failing before its lobby is ready stops hosting with its reason") {
    EnetLife enet;
    FriendsOnlyHost f;
    f.fake.answer_host = "FAIL Steam friends only needs a newer Steam";
    CoopHostMenu::Menu menu(f.hooks());
    REQUIRE(menu.HostStart(&f.o) == 1);
    REQUIRE(wait_for([&] { return status_of(menu).state == HOS_COOP_FAILED; }, 5000));
    const HosCoopStatus st = status_of(menu);
    CHECK(st.problem == HOS_COOP_PROBLEM_STEAM);
    CHECK(std::string(st.message) == "Steam: Steam friends only needs a newer Steam");
    CHECK(f.game.disconnects.load() == 1);   // (its own game left the server it had joined)
}

TEST_CASE("host menu: Steam friends only: a Steam link lost after its lobby was ready leaves the game running, door shut") {
    EnetLife enet;
    FriendsOnlyHost f;
    f.fake.after_host = "FAIL Steam is not running any more";
    CoopHostMenu::Menu menu(f.hooks());
    REQUIRE(menu.HostStart(&f.o) == 1);
    REQUIRE(wait_for([&] { return status_of(menu).steam_state == HOS_COOP_STEAM_FAILED; }, 5000));
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    const HosCoopStatus st = status_of(menu);
    CHECK(st.state == HOS_COOP_HOSTING);
    CHECK(std::string(st.message) == "Steam stopped: host again to let friends in");
    CHECK(f.game.disconnects.load() == 0);
    menu.Leave();
}

TEST_CASE("host menu: Steam friends only without the Steam link program is refused, never an open game") {
    EnetLife enet;
    Game game;
    CoopHostMenu::Menu menu(game.hooks());   // (no steam_helper)
    HosCoopHostOptions o = host_options();
    o.friends_only = 1;
    CHECK(menu.HostStart(&o) == 0);
    const HosCoopStatus st = status_of(menu);
    CHECK(st.state == HOS_COOP_FAILED);
    CHECK(st.problem == HOS_COOP_PROBLEM_STEAM);
    CHECK_FALSE(game.target().has_value());
}

TEST_CASE("host menu: an older caller's options (no friends_only field) host as before") {
    EnetLife enet;
    Game game;
    CoopHostMenu::Menu menu(game.hooks());   // (no Steam link program either)
    HosCoopHostOptions o = host_options();
    o.friends_only = 1;   // (past the size an older caller gives: never read)
    o.size = static_cast<std::uint32_t>(offsetof(HosCoopHostOptions, friends_only));
    REQUIRE(menu.HostStart(&o) == 1);
    CHECK(wait_for([&] { return status_of(menu).state == HOS_COOP_HOSTING; }, 3000));
    menu.Leave();
}

TEST_CASE("host menu: Steam not running: the host still hosts, the Steam code stays empty") {
    EnetLife enet;
    Game game;
    FakeSteamLink fake;
    fake.answer_host = "FAIL Steam did not start (is Steam running and signed in?)";
    CoopHostMenu::Menu menu(fake.add(game.hooks()));
    HosCoopHostOptions o = host_options();
    REQUIRE(menu.HostStart(&o) == 1);
    REQUIRE(wait_for([&] { return status_of(menu).steam_state == HOS_COOP_STEAM_FAILED; }, 5000));
    CHECK(status_of(menu).state == HOS_COOP_HOSTING);
    CHECK(std::string(status_of(menu).steam_code).empty());
    menu.Leave();
}

TEST_CASE("host menu: Join with a Steam code: the link enters the lobby and the game connects to its 127.0.0.1 port") {
    EnetLife enet;
    Game game;
    {
        CoopHostMenu::Menu none(game.hooks());   // (no Steam link program next to the module)
        HosCoopJoinOptions o{};
        o.size = sizeof o;
        o.target = "S-01G00000ABCDE";
        o.password = "pw-steam";
        CHECK(none.Join(&o) == 0);
        CHECK(status_of(none).problem == HOS_COOP_PROBLEM_STEAM);
    }
    FakeSteamLink fake;
    CoopHostMenu::Menu menu(fake.add(game.hooks()));
    HosCoopJoinOptions o{};
    o.size = sizeof o;
    o.target = "S-01G00000ABCDE";
    CHECK(menu.Join(&o) == 0);
    CHECK(status_of(menu).problem == HOS_COOP_PROBLEM_NO_PASSWORD);
    o.password = "pw-steam";
    o.name = "Link";
    REQUIRE(menu.Join(&o) == 1);
    REQUIRE(wait_for([&] { return status_of(menu).state == HOS_COOP_CONNECTED; }, 5000));
    const Target t = *game.target();
    CHECK(t.server == "127.0.0.1");
    CHECK(t.port == 27999);
    CHECK(t.name == "Link");
    CHECK(t.password == "pw-steam");
    CHECK(t.steam_link_port == 0);   // (an older helper: no guest link port)
    CHECK(fake.line("JOIN ") == "JOIN S-01G00000ABCDE " + std::to_string(coop::protocol::kProtocolVersion));
    menu.Leave();
    CHECK(game.disconnects == 1);
    CHECK(wait_for([&] { return !fake.line("QUIT").empty(); }, 3000));
}

TEST_CASE("host menu: the Steam link's PEER and OPEN lines: ports and members read, anything else refused") {
    std::uint16_t port = 0, link = 0;
    std::uint64_t member = 0;
    REQUIRE(CoopSteamLink::ParsePeerLine("PEER 2 in 52001 76561197960287930", port, member));
    CHECK(port == 52001);
    CHECK(member == 76561197960287930ull);
    REQUIRE(CoopSteamLink::ParsePeerLine("PEER 2 out 52001", port, member));
    CHECK(port == 52001);
    CHECK(member == 0);
    CHECK_FALSE(CoopSteamLink::ParsePeerLine("PEER 2 in", port, member));            // (an older helper)
    CHECK_FALSE(CoopSteamLink::ParsePeerLine("PEER 2 in 52001", port, member));      // no member
    CHECK_FALSE(CoopSteamLink::ParsePeerLine("PEER 2 in 70000 5", port, member));    // no port
    CHECK_FALSE(CoopSteamLink::ParsePeerLine("PEER 2 in 52001 0", port, member));
    CHECK_FALSE(CoopSteamLink::ParsePeerLine("PEER 2 in 52001 99999999999999999999999", port, member));
    CHECK_FALSE(CoopSteamLink::ParsePeerLine("PING 2 52001", port, member));
    REQUIRE(CoopSteamLink::ParseOpenLine("OPEN 27999 28001", port, link));
    CHECK(port == 27999);
    CHECK(link == 28001);
    REQUIRE(CoopSteamLink::ParseOpenLine("OPEN 27999", port, link));
    CHECK(link == 0);
    REQUIRE(CoopSteamLink::ParseOpenLine("OPEN 27999 x", port, link));
    CHECK(link == 0);
    CHECK_FALSE(CoopSteamLink::ParseOpenLine("OPEN 0", port, link));
    CHECK_FALSE(CoopSteamLink::ParseOpenLine("READY S-01G00000ABCDE", port, link));
}

TEST_CASE("host menu: a Steam join with a guest link port hands it to the game's co-op") {
    EnetLife enet;
    Game game;
    FakeSteamLink fake;
    fake.answer_join = "OPEN 27999 28001";
    CoopHostMenu::Menu menu(fake.add(game.hooks()));
    HosCoopJoinOptions o{};
    o.size = sizeof o;
    o.target = "S-01G00000ABCDE";
    o.password = "pw-steam";
    o.name = "Link";
    REQUIRE(menu.Join(&o) == 1);
    REQUIRE(wait_for([&] { return status_of(menu).state == HOS_COOP_CONNECTED; }, 5000));
    CHECK(game.target()->port == 27999);
    CHECK(game.target()->steam_link_port == 28001);
    menu.Leave();
}

TEST_CASE("host menu: a Steam join the link refuses says why") {
    EnetLife enet;
    Game game;
    FakeSteamLink fake;
    fake.answer_join = "FAIL that Steam code is not a Squadala co-op game";
    CoopHostMenu::Menu menu(fake.add(game.hooks()));
    HosCoopJoinOptions o{};
    o.size = sizeof o;
    o.target = "S-01G00000ABCDE";
    o.password = "pw-steam";
    REQUIRE(menu.Join(&o) == 1);
    REQUIRE(wait_for([&] { return status_of(menu).state == HOS_COOP_FAILED; }, 5000));
    CHECK(status_of(menu).problem == HOS_COOP_PROBLEM_STEAM);
    CHECK(std::string(status_of(menu).message).find("not a Squadala co-op game") != std::string::npos);
    CHECK_FALSE(game.target().has_value());
    menu.Leave();
}

TEST_CASE("host menu: a Steam friend's line reads back as its code, protocol, kind, room and Steam name") {
    CoopSteamLink::FriendGame g;
    REQUIRE(CoopSteamLink::ParseFriendLine("FRIEND S-01G00000ABCDE 27 f - Saria of the Woods", g));
    CHECK(g.code == "S-01G00000ABCDE");
    CHECK(g.protocol == 27);
    CHECK(g.name == "Saria of the Woods");
    CHECK(g.kind == 'f');
    CHECK(g.room.empty());
    // design-lobby-sections-0144: a public game's room
    REQUIRE(CoopSteamLink::ParseFriendLine("FRIEND S-01G00000ABCDE 27 p forest-4821 Saria of the Woods", g));
    CHECK(g.kind == 'p');
    CHECK(g.room == "forest-4821");
    CHECK(g.name == "Saria of the Woods");
    REQUIRE(CoopSteamLink::ParseFriendLine("FRIEND S-01G00000ABCDE 27 o - Ruto", g));
    CHECK(g.kind == 'o');
    CHECK(g.room.empty());
    CHECK(g.name == "Ruto");
    REQUIRE(CoopSteamLink::ParseFriendLine("FRIEND S-01G00000ABCDE 27 f - Mido", g));
    CHECK(g.kind == 'f');
    CHECK(g.name == "Mido");
    CHECK_FALSE(CoopSteamLink::ParseFriendLine("FRIEND S-01G00000ABCDE 27 Saria of the Woods", g));   // (no kind)
    CHECK_FALSE(CoopSteamLink::ParseFriendLine("FRIEND S-01G00000ABCDE 27 x - Saria", g));
    CHECK_FALSE(CoopSteamLink::ParseFriendLine("FRIEND S-01G00000ABCDE 27 f -", g));                   // (no name)
    CHECK_FALSE(CoopSteamLink::ParseFriendLine("FRIEND notacode 27 f - Saria", g));
    CHECK_FALSE(CoopSteamLink::ParseFriendLine("FRIEND S-01G00000ABCDE x f - Saria", g));
    CHECK_FALSE(CoopSteamLink::ParseFriendLine("FRIENDS 2", g));
    CHECK_FALSE(CoopSteamLink::ParseFriendLine("FRIEND S-01G00000ABCDE 27", g));
    // (a long Steam name is cut at 64 bytes on a whole UTF-8 letter: 63 letters, then a 2-byte one, are 63 bytes)
    REQUIRE(CoopSteamLink::ParseFriendLine("FRIEND S-01G00000ABCDE 27 f - " + std::string(63, 'a') + "\xC3\xA9zz", g));
    CHECK(g.name == std::string(63, 'a'));
}

TEST_CASE("host menu: Steam friends: the link runs only while the list is looked at, and lists what it says") {
    EnetLife enet;   // (the fake's socket outlives the list's own ENet start)
    FakeSteamLink fake;
    fake.answer_friends = {"FRIEND S-01G00000ABCDE 27 f - Saria", "FRIEND S-01G00000ABCDF 26 p forest Mido", "PING host 5"};
    CoopSteamLink::FriendsList list(fake.add({}).steam_spawn);
    CHECK(list.Now().games.empty());
    list.Look("squadala-steam-link", true);
    REQUIRE(wait_for([&] { return list.Now().heard; }, 5000));
    const auto now = list.Now();
    REQUIRE(now.games.size() == 2);
    CHECK(now.games[0].name == "Saria");
    CHECK(now.games[1].protocol == 26);
    CHECK(now.games[1].kind == 'p');
    CHECK(now.games[1].room == "forest");
    CHECK(now.state.empty());
    list.AskNow();
    REQUIRE(wait_for([&] { return fake.friends_asked.load() >= 2; }, 5000));
    list.Look("squadala-steam-link", false);   // (the page left: QUIT)
    REQUIRE(wait_for([&] { return !fake.line("QUIT").empty(); }, 5000));
}

TEST_CASE("host menu: Steam friends: Steam not running says why, and an empty list says so") {
    EnetLife enet;
    {
        FakeSteamLink fake;
        CoopSteamLink::FriendsList list(fake.add({}).steam_spawn);
        list.Look("squadala-steam-link", true);
        REQUIRE(wait_for([&] { return list.Now().heard; }, 5000));
        CHECK(list.Now().state == "No Steam friend hosts a co-op game now");
        CHECK(fake.friends_asked.load() >= 2);   // (the first empty answer asked once more before it is said)
        list.Look("", false);
    }
    CoopSteamLink::FriendsList none([](const std::vector<std::string>&, std::string& why) {
        why = "the Steam link program did not start";
        return false;
    });
    none.Look("squadala-steam-link", true);
    REQUIRE(wait_for([&] { return none.Now().state.rfind("Steam: ", 0) == 0; }, 5000));
    CHECK(none.Now().games.empty());
}

TEST_CASE("host menu: Steam friends: a link that ended is started again only by Refresh or reopening, never per frame") {
    EnetLife enet;
    std::atomic<int> spawns{0};
    CoopSteamLink::FriendsList list([&](const std::vector<std::string>&, std::string& why) {
        ++spawns;
        why = "Steam is not running";
        return false;
    });
    list.Look("squadala-steam-link", true);
    REQUIRE(wait_for([&] { return list.Now().state == "Steam: Steam is not running"; }, 5000));
    for (int frame = 0; frame < 30; ++frame) {   // (the module looks every frame while the list shows)
        list.Look("squadala-steam-link", true);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    CHECK(spawns.load() == 1);
    CHECK(list.Now().state == "Steam: Steam is not running");   // (the why stays, no "Asking Steam..." flicker)
    list.AskNow();   // (Refresh)
    list.Look("squadala-steam-link", true);
    REQUIRE(wait_for([&] { return spawns.load() == 2; }, 5000));
    REQUIRE(wait_for([&] { list.Look("squadala-steam-link", true); return list.Now().state.rfind("Steam: ", 0) == 0; }, 5000));
    list.Look("squadala-steam-link", false);   // (the page left, then opened again)
    // (looked at every frame, as the module does: the old link may still be ending at the first look)
    REQUIRE(wait_for([&] { list.Look("squadala-steam-link", true); return spawns.load() == 3; }, 5000));
}

// The why is shown a moment before the link's thread is done. A Refresh or a reopening in that moment was lost: the
// thread's end then said "failed", and no look started the link again.
TEST_CASE("host menu: Steam friends: Refresh and reopening while a failed link is still ending are kept") {
    EnetLife enet;
    std::atomic<int> spawns{0}, may_end{0};
    std::atomic<bool> hold{false};
    // The link's thread destroys its copy of the spawn after it has shown the why, before it ends: held there.
    struct HoldsTheEnd {
        std::atomic<int>*spawns, *may_end;
        std::atomic<bool>* hold;
        ~HoldsTheEnd() {
            if (!hold->exchange(false)) return;
            while (may_end->load() < spawns->load()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    };
    {
        CoopSteamLink::FriendsList list(
            [&, end = HoldsTheEnd{&spawns, &may_end, &hold}](const std::vector<std::string>&, std::string& why) {
                ++spawns;
                hold = true;
                why = "Steam is not running";
                return false;
            });
        const auto look = [&] { list.Look("squadala-steam-link", true); };
        const auto failed = [&] { return list.Now().state == "Steam: Steam is not running"; };
        look();
        REQUIRE(wait_for(failed, 5000));
        list.AskNow();   // (Refresh, the link still ending)
        look();
        may_end = 1;
        CHECK(wait_for([&] { look(); return spawns.load() == 2; }, 5000));
        REQUIRE(wait_for(failed, 5000));
        list.Look("squadala-steam-link", false);   // (left and opened again, the link still ending)
        look();
        may_end = 2;
        CHECK(wait_for([&] { look(); return spawns.load() == 3; }, 5000));
        may_end = 1000;
        REQUIRE(wait_for(failed, 5000));
        for (int frame = 0; frame < 30; ++frame) {   // (nothing asked since: not started again)
            look();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        CHECK(spawns.load() == 3);
    }
}

// Steam ways (design-direct-connection-0144 phase 1): the helper beside a join that is not a Steam code join.
namespace {
struct WayProbe {
    std::mutex mutex;
    std::vector<std::uint64_t> here;
    std::vector<std::pair<std::uint16_t, std::uint16_t>> ways;
    std::optional<std::uint64_t> news;
    std::vector<std::string> logs;
    std::vector<std::uint16_t> links;
    CoopSteamLink::WayHooks hooks() {
        CoopSteamLink::WayHooks h;
        h.here = [this](std::uint64_t m) { std::lock_guard l(mutex); here.push_back(m); };
        h.host = [this] { std::lock_guard l(mutex); return std::exchange(news, std::nullopt); };
        h.way = [this](std::uint16_t g, std::uint16_t k) { std::lock_guard l(mutex); ways.emplace_back(g, k); };
        h.log = [this](const std::string& s) { std::lock_guard l(mutex); logs.push_back(s); };
        h.link = [this](std::uint16_t p) { std::lock_guard l(mutex); links.push_back(p); };
        return h;
    }
    template <class F> auto with(F f) { std::lock_guard l(mutex); return f(); }
};
}  // namespace

TEST_CASE("host menu: Steam ways: the helper says ME, dials only the host the server names, hands the client its ports") {
    EnetLife enet;
    FakeSteamLink fake;
    WayProbe probe;
    const CoopHostMenu::Hooks h = fake.add({});
    CoopSteamLink::Way way("squadala-steam-link", coop::protocol::kProtocolVersion, probe.hooks(), h.steam_spawn);
    way.Start();
    REQUIRE(wait_for([&] { return probe.with([&] { return !probe.here.empty(); }); }, 5000));
    CHECK(probe.with([&] { return probe.here[0]; }) == 200);
    CHECK(fake.line("MEET ") == "MEET " + std::to_string(coop::protocol::kProtocolVersion));
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    CHECK(fake.line("DIAL ").empty());   // (no STEAM_PATH yet: nobody to dial)
    probe.with([&] { probe.news = 100; return 0; });
    REQUIRE(wait_for([&] { return probe.with([&] { return !probe.ways.empty(); }); }, 5000));
    CHECK(fake.line("DIAL ") == "DIAL 100");
    CHECK(probe.with([&] { return probe.ways[0]; }) == std::pair<std::uint16_t, std::uint16_t>{27998, 27997});
    way.Stop();
    CHECK(wait_for([&] { return !fake.line("QUIT").empty(); }, 3000));
    for (const std::string& line : probe.logs) {
        CAPTURE(line);
        CHECK(line.find("200") == std::string::npos);   // (no Steam id in the log)
        CHECK(line.rfind("coop: net: Steam way: ", 0) == 0);
    }
}

// fix-steam-host-no-steam-0151: one rule for every game (official, hosted with or without a Steam host, private): the Way
// asks its helper for the guest link port (LINK) right after ME, so the game says STEAM_HERE only where a guest link can
// come up; a host's member (STEAM_PATH) is dialled on top. That way's end closes the helper's link port too (link.cpp
// way_lost), so the Way asks LINK again and hands the client the new port.
TEST_CASE("host menu: Steam ways: the Way asks LINK after ME in every game, DIALs only a named host, asks LINK again when that way ends") {
    EnetLife enet;
    for (const bool host_steam : {false, true}) {
        CAPTURE(host_steam);
        FakeSteamLink fake;
        WayProbe probe;
        const CoopHostMenu::Hooks h = fake.add({});
        CoopSteamLink::Way way("squadala-steam-link", coop::protocol::kProtocolVersion, probe.hooks(), h.steam_spawn);
        way.Start();
        REQUIRE(wait_for([&] { return probe.with([&] { return !probe.links.empty(); }); }, 5000));
        CHECK(probe.with([&] { return probe.here.size(); }) == 1u);
        CHECK(fake.line("LINK") == "LINK");
        CHECK(probe.with([&] { return probe.links[0]; }) == 27996);
        CHECK(fake.line("DIAL ").empty());   // (no STEAM_PATH: nobody to dial, guest links alone)
        CHECK(probe.with([&] { return probe.ways.empty(); }));
        if (host_steam) {   // (the server's STEAM_PATH names the host's member: dialled on top of the link port)
            probe.with([&] { probe.news = 100; return 0; });
            REQUIRE(wait_for([&] { return probe.with([&] { return !probe.ways.empty(); }); }, 5000));
            CHECK(fake.line("DIAL ") == "DIAL 100");
            fake.tell("NO WAY the host left");   // (the host way ends: the helper's link port is opened again)
            REQUIRE(wait_for([&] { return probe.with([&] { return probe.links.size() == 2; }); }, 5000));
            CHECK(fake.count("LINK") == 2u);
            CHECK(probe.with([&] { return probe.ways.back(); }) == std::pair<std::uint16_t, std::uint16_t>{0, 0});
            CHECK(probe.with([&] { return probe.links[1]; }) == 27996);
        }
        const std::size_t before = probe.with([&] { return probe.links.size(); });
        fake.tell("BYE");   // (the helper ends: Steam closed)
        REQUIRE(wait_for([&] { return probe.with([&] { return probe.links.size() == before + 1; }); }, 5000));
        CHECK(probe.with([&] { return probe.links.back(); }) == 0);
        CHECK(probe.with([&] { return probe.here.back(); }) == 0);
        way.Stop();
        for (const std::string& line : probe.logs) {
            CAPTURE(line);
            CHECK(line.find("200") == std::string::npos);
            CHECK(line.find("27996") == std::string::npos);
        }
    }
}

TEST_CASE("host menu: Steam ways: every game (public ones too) once Use Steam is yes, never at the start toward this PC's own server") {
    using CoopSteamLink::Choice;
    using CoopSteamLink::ChoiceOf;
    using CoopSteamLink::SteamOn;
    using CoopSteamLink::WayForGame;
    using CoopSteamLink::WayForStart;
    // steam-opt-in-0151 (owner 12-20): no answer yet counts as no; only a yes starts anything of Steam.
    CHECK(ChoiceOf(nullptr) == Choice::kUnasked);   // (no line: not asked)
    CHECK(ChoiceOf("") == Choice::kUnasked);
    CHECK(ChoiceOf("on") == Choice::kYes);
    CHECK(ChoiceOf("1") == Choice::kYes);
    CHECK(WayForGame(Choice::kYes));
    CHECK_FALSE(WayForGame(Choice::kUnasked));
    CHECK_FALSE(WayForGame(Choice::kNo));
    for (const char* off : {"off", "OFF", "0", "no", "False"}) {
        CAPTURE(off);
        CHECK(ChoiceOf(off) == Choice::kNo);
        CHECK_FALSE(SteamOn(off));
    }
    for (const Choice no : {Choice::kUnasked, Choice::kNo}) {
        CHECK_FALSE(WayForStart("relay.example.net", false, no));
        CHECK_FALSE(WayForStart("192.168.1.20", false, no));
        CHECK_FALSE(WayForStart("127.0.0.1", true, no));
    }
    // coop.ini's session at the game's start: a friend's address, a relay's (a public room's too), an invite code's
    // join helper on this PC
    CHECK(WayForStart("192.168.1.20", false, Choice::kYes));
    CHECK(WayForStart("relay.example.net", false, Choice::kYes));
    CHECK(WayForStart("127.0.0.1", true, Choice::kYes));
    CHECK_FALSE(WayForStart("127.0.0.1", false, Choice::kYes));   // (Host.bat's own server, player 1's local game)
    CHECK_FALSE(WayForStart("LocalHost", false, Choice::kYes));
    CHECK_FALSE(WayForStart("", false, Choice::kYes));            // (solo)
}

TEST_CASE("host menu: Use Steam: the answer gates the Steam link program, and the menu's answer counts at once") {
    using CoopSteamLink::Choice;
    // (whatever LICHII_COOP_STEAM was, the answer set last is the one in force; no answer: no program)
    CoopSteamLink::SetSteamChoice(Choice::kNo);
    CHECK(CoopSteamLink::SteamChoice() == Choice::kNo);
    CHECK_FALSE(CoopSteamLink::SteamAllowed());
    CHECK(CoopSteamLink::HelperFile().empty());
    CoopSteamLink::SetSteamChoice(Choice::kUnasked);
    CHECK_FALSE(CoopSteamLink::SteamAllowed());
    CHECK(CoopSteamLink::HelperFile().empty());
    CoopSteamLink::SetSteamChoice(Choice::kYes);
    CHECK(CoopSteamLink::SteamAllowed());
    CHECK(CoopSteamLink::HelperFile() == CoopSteamLink::HelperProgram());   // (yes: the program, when the kit has it)
    CoopSteamLink::SetSteamChoice(Choice::kUnasked);
}

TEST_CASE("host menu: Steam ways: Steam not running is one log line, and the client is never told anything") {
    EnetLife enet;
    FakeSteamLink fake;
    fake.answer_meet = "FAIL Steam did not start (is Steam running and signed in?)";
    WayProbe probe;
    const CoopHostMenu::Hooks h = fake.add({});
    CoopSteamLink::Way way("squadala-steam-link", coop::protocol::kProtocolVersion, probe.hooks(), h.steam_spawn);
    way.Start();
    REQUIRE(wait_for([&] { return probe.with([&] { return !probe.logs.empty(); }); }, 5000));
    way.Stop();
    CHECK(probe.logs == std::vector<std::string>{"coop: net: Steam way: off (Steam did not start (is Steam running and signed in?))"});
    CHECK(probe.here.empty());
    CHECK(probe.ways.empty());
}

// design-relay-lockout-shared-address-0145: the lockout's log line counts this game's own wrong asks in 10 minutes.
TEST_CASE("host menu: a relay lockout line counts this game's own wrong asks, the same one again once as different") {
    CoopHostMenu::RelayWrongAsks asks;
    CHECK(asks.LockoutLine(0) == "relay lockout: this game sent 0 wrong asks (0 different) in the last 10 minutes");
    // A typed code is asked as a code and as a room: 2 asks a Join; pressed 3 times.
    for (int i = 0; i < 3; ++i) asks.Add(1000 + static_cast<std::uint64_t>(i), "ABCDEFGH", "ABCD-EFGH");
    asks.Add(2000, "", "Forest-Gang");
    asks.Add(2001, "", "forest-gang");   // (a room in another case is the same room)
    CHECK(asks.LockoutLine(3000) == "relay lockout: this game sent 8 wrong asks (3 different) in the last 10 minutes");
    // Older than 10 minutes: no longer counted.
    CHECK(asks.LockoutLine(1002 + 10 * 60'000) ==
          "relay lockout: this game sent 2 wrong asks (1 different) in the last 10 minutes");
    CHECK(asks.LockoutLine(2001 + 10 * 60'000) == "relay lockout: this game sent 0 wrong asks (0 different) in the last 10 minutes");
}
