// CoopHostMenu (hookshot/src/coop_host_menu.h): Host and Join from the game's
// menu, without the game. The menu's host thread runs the real server; the
// "game" is a real co-op client (coop::net::Client) the connect hook points
// at it, pumped by the test.

#include <doctest/doctest.h>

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
#include <string>
#include <thread>
#include <variant>
#include <vector>

#include <enet/enet.h>

#include "coop/net/client.hpp"
#include "coop/protocol/difficulty.hpp"
#include "coop/protocol/join_password.hpp"
#include "coop_host_menu.h"
#include "coop_off_frame.h"
#include "coop_title_menu.h"
#include "host_service.hpp"
#include "nat_codes.hpp"
#include "nat_net.hpp"
#include "relay.hpp"
#include "relay_link.hpp"
#include "stun.hpp"

namespace nat = coop::server::nat;
using CoopHostMenu::Target;

namespace {

struct EnetLife {
    EnetLife() { REQUIRE(enet_initialize() == 0); }
    ~EnetLife() { enet_deinitialize(); }
};

// Answers every STUN Binding request with the sender's own address.
struct FakeStun {
    ENetSocket socket = ENET_SOCKET_NULL;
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
            const nat::Addr who = nat::from_enet(from);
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
        h.stun_servers = std::vector<nat::Addr>{};  // no internet in tests
        return h;
    }
    std::optional<Target> target() {
        std::lock_guard lock(mutex);
        return asked;
    }
    // Starts the real client where the hook was pointed.
    void start_client() {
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

// Waits up to `ms` for `done`, pumping what the test owns.
bool wait_for(const std::function<bool()>& done, int ms, const std::function<void()>& pump = {}) {
    const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    while (std::chrono::steady_clock::now() < until) {
        if (pump) {
            pump();
        }
        if (done()) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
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

// A port nothing listens on now. The CI runners on one PC share the network, so a fixed port in a
// test clashes with the same test (or coop_test) on another runner.
std::uint16_t free_port() {
    EnetLife enet;
    const ENetSocket socket = enet_socket_create(ENET_SOCKET_TYPE_DATAGRAM);
    ENetAddress local = nat::to_enet(nat::Addr{0x7F000001u, 0});  // loopback only (bind_guard: no firewall prompt)
    REQUIRE(enet_socket_bind(socket, &local) == 0);
    ENetAddress got{};
    REQUIRE(enet_socket_get_address(socket, &got) == 0);
    enet_socket_destroy(socket);
    return got.port;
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
    CoopHostMenu::Menu menu(game.hooks());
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
  const auto t0 = std::chrono::steady_clock::now();
  for (int i = 0; i < 10; ++i) {
    CHECK_FALSE(CoopHostMenu::ProcessMemoryText().empty());
  }
  const auto ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
  CHECK(ms < 50.0);   // 10 reads; ~0.01 ms each here, a heap walk alone is more than 5 ms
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
    CoopHostMenu::Menu menu(std::move(h));
    HosCoopHostOptions o = host_options();
    REQUIRE(menu.HostStart(&o) == 1);
    REQUIRE(wait_for([&] { return status_of(menu).state == HOS_COOP_HOSTING && game.target().has_value(); }, 3000));

    using clock = std::chrono::steady_clock;
    const auto ms_since = [](clock::time_point t) {
        return std::chrono::duration_cast<std::chrono::milliseconds>(clock::now() - t).count();
    };
    const auto left = clock::now();
    menu.LeaveSoon();
    CHECK(ms_since(left) < 20);
    CHECK(status_of(menu).state == HOS_COOP_IDLE);

    const auto again = clock::now();
    REQUIRE(menu.HostStart(&o) == 1);  // the same port
    CHECK(ms_since(again) < 20);
    REQUIRE(wait_for([&] {
        std::lock_guard lock(game.mutex);
        return game.connects == 2;
    }, 3000));
    CHECK(ms_since(left) >= 150);                  // the old session served its goodbye first
    CHECK(disconnects_at_second_connect == 1);     // and its disconnect came before this connect, once
    REQUIRE(wait_for([&] { return status_of(menu).state == HOS_COOP_HOSTING; }, 3000));
    CHECK(status_of(menu).port == o.port);         // bound: the old server was closed first

    menu.LeaveSoon();
    menu.LeaveSoon();  // twice is fine
    menu.Leave();      // waits for the end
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
