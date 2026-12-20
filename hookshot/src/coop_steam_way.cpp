#include "coop_steam_way.h"

#include <utility>
#include <vector>

#include "coop/protocol/join_password.hpp"

namespace CoopSteamLink {

namespace {
constexpr std::uint32_t kRoundMs = 100;

// "ME <member>" from the helper: the member, 0 for any other line.
std::uint64_t MeLine(const std::string& line) {
    if (line.rfind("ME ", 0) != 0 || line.size() > 3 + 20) return 0;
    std::uint64_t v = 0;
    for (std::size_t i = 3; i < line.size(); ++i) {
        const char c = line[i];
        if (c < '0' || c > '9') return 0;
        const std::uint64_t d = static_cast<std::uint64_t>(c - '0');
        if (v > (~std::uint64_t{0} - d) / 10) return 0;
        v = v * 10 + d;
    }
    return v;
}
}  // namespace

bool WayForGame(std::string_view password) { return !coop::protocol::is_public_join_password(password); }

bool WayForStart(std::string_view server, std::string_view password, bool join_helper) {
    if (server.empty() || !WayForGame(password)) return false;
    std::string host(server);
    for (char& c : host) c = c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
    const bool this_pc = host == "localhost" || host.rfind("127.", 0) == 0;
    return !this_pc || join_helper;
}

Way::Way(std::string program, int protocol, WayHooks hooks, Spawn spawn)
    : program_(std::move(program)), protocol_(protocol), hooks_(std::move(hooks)), spawn_(std::move(spawn)) {}

Way::~Way() { Stop(); }

void Way::Start() {
    if (thread_.joinable() || program_.empty()) return;
    stop_ = false;
    thread_ = std::thread([this] { Run(); });
}

void Way::Stop() {
    stop_ = true;
    if (thread_.joinable()) thread_.join();
}

void Way::Run() {
    const auto log = [this](const std::string& line) {
        if (hooks_.log) hooks_.log("coop: net: Steam way: " + line);
    };
    Helper helper(program_, spawn_);
    std::string why;
    if (!helper.Start(why)) {
        log("off (" + why + ")");
        return;
    }
    helper.Send("MEET " + std::to_string(protocol_));
    enum class State { kIdle, kDialing, kOpen } state = State::kIdle;
    bool met = false, redial = false;
    std::uint64_t host = 0;
    const auto dial = [&] {
        helper.Send("DIAL " + std::to_string(host));
        state = State::kDialing;
        redial = false;
        log("dialling the host over Steam");
    };
    while (!stop_) {
        for (const std::string& line : helper.Service(kRoundMs)) {
            std::uint16_t game_port = 0, link_port = 0;
            if (const std::uint64_t me = MeLine(line); me != 0) {
                met = true;
                if (hooks_.here) hooks_.here(me);
                log("Steam is open; the host's server is told (no address is shared)");
                if (host != 0 && state == State::kIdle) dial();
            } else if (ParseOpenLine(line, game_port, link_port)) {
                state = State::kOpen;
                if (hooks_.way) hooks_.way(game_port, link_port);
            } else if (line.rfind("NO WAY", 0) == 0) {
                if (state == State::kOpen && hooks_.way) hooks_.way(0, 0);
                state = State::kIdle;
                log(line.size() > 7 ? line.substr(7) : std::string("the way ended"));
                if (redial && host != 0) dial();
            } else if (line.rfind("FAIL", 0) == 0 || line == "BYE") {
                if (state == State::kOpen && hooks_.way) hooks_.way(0, 0);
                if (met && hooks_.here) hooks_.here(0);
                log("off (" + (line == "BYE" ? std::string("the Steam link ended") : line.substr(line.size() > 5 ? 5 : 4)) + ")");
                helper.Stop();
                return;
            } else if (line.rfind("PING host ", 0) == 0) {
                log("round trip to the host " + line.substr(10) + " ms");
            }
        }
        if (const auto news = hooks_.host ? hooks_.host() : std::nullopt) {
            host = *news;
            if (host == 0) {
                log("the host's Steam link is gone");
            } else if (met && state == State::kIdle) {
                dial();
            } else {
                redial = true;   // (after the old way's end: a rejoin's new path)
            }
        }
    }
    helper.Stop();
}

}  // namespace CoopSteamLink
