// Co-op settings for the emulator: server address, port, player name, join
// password and colour.
// From coop.ini in the emulator's config folder, then environment variables,
// which win. Co-op stays off unless a server is set. No emulator code here.
#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "coop/protocol/os_random.hpp"

namespace CoopHook {

struct Settings {
    std::string server;            // IP or host name; empty means co-op off
    std::uint16_t port = 27510;    // protocol default
    std::string name = "Player";   // nickname, 1 to 16 characters
    std::string password;          // join password; empty: none
    // The player's colour, 0xRRGGBB (coop_colors.h); unset: the others give
    // this player its slot's colour.
    std::optional<std::uint32_t> color;
    // The player's own key (the Lobby, docs/protocol.md "Lobby"): from
    // player-key.txt beside coop.ini (LoadPlayerKey); sent sealed in JOIN_PROOF so the
    // host's mutes and bans follow this player, not the name.
    std::optional<std::array<std::uint8_t, 16>> player_key;
    // fix-weak-stored-keys-0144: the key in game-key.txt (the player key before it was made anew; LoadPlayerKey), if
    // any: the host's game ids and the old-key proof a host gets (PLAYER_ID) come from it. Never sent itself.
    std::optional<std::array<std::uint8_t, 16>> game_key;
    // design-perma-ban-0144: the player's own secret, from player-id.txt beside coop.ini (LoadPlayerSecret), read at
    // Host or Join only. Each host gets a player id made from it and that host's id (never this secret, never the same
    // id twice); a new host no longer gets the raw player key.
    std::optional<std::array<std::uint8_t, 32>> player_secret;
    // This game hosts (Hookshot's menu started our own server): the seed gate never checks its first player, so its
    // HELLO names the seeds known now and waits for no hash (docs/seed-gate.md). Not read from coop.ini.
    bool hosting = false;
    // Joined through the Steam link: its link port for Steam guest links (coop::net::ClientConfig::steam_link_port);
    // 0 none. Not read from coop.ini.
    std::uint16_t steam_link_port = 0;
    // Steam ways (design-direct-connection-0144): how the way this game joined by is called in the "ways" line
    // (coop::net::ClientConfig::first_way). Not read from coop.ini.
    std::string first_way = "server";
    // Started from the game's menu (CoopHook::Begin), not with the game's start: a refusal then names the menu's rows,
    // not Join.bat (coop::net::refuse_text). Not read from coop.ini.
    bool from_menu = false;
    bool enabled() const { return !server.empty(); }
};

// The key's text: 32 hex digits (any case, spaces and line ends around them
// skipped). Nothing for anything else.
std::optional<std::array<std::uint8_t, 16>> ParsePlayerKey(std::string_view text);
std::string PlayerKeyText(const std::array<std::uint8_t, 16>& key);
// The key in `file` (player-key.txt beside coop.ini). A missing or broken
// file gets a new random key written to it, once, so the kit keeps it; if
// that cannot be written the key holds for this run only (`note` says so).
// Not in coop.ini: the launcher writes that file anew from its template.
// fix-weak-stored-keys-0144: a kept key with a whole zero 32-bit word (coop::protocol::zero_draw: the old faulty source;
// renew_weak, Linux builds only) is made anew once; the old key moves to game-key.txt beside it first. `game_key`: the
// key in game-key.txt (nothing: none), which the host's game ids are made from instead of the player key.
std::array<std::uint8_t, 16> LoadPlayerKey(const std::filesystem::path& file, std::string& note,
                                           std::optional<std::array<std::uint8_t, 16>>* game_key = nullptr,
                                           bool renew_weak = coop::protocol::kOldDrawsMayBeWeak);
// The secret in `file` (player-id.txt beside coop.ini: 64 hex digits; # lines are comments), made there once when
// missing or broken, as LoadPlayerKey. Never logged.
std::array<std::uint8_t, 32> LoadPlayerSecret(const std::filesystem::path& file, std::string& note);

// Reads `key = value` lines. Blank lines, `#` or `;` comments and `[section]`
// headers are skipped. Keys: server (`host` or `host:port`), port, name, password,
// color (a colour name or #RRGGBB, CoopColors::Parse; "" for none). The keys
// the game's co-op module writes there itself (client_id, last_invite,
// last_host, look_*) are passed over without a word.
// Each problem is added to `errors` with its line number. A problem only
// drops its own line: an unknown key is ignored, a bad value leaves that
// setting as it was (a bad server: none, so co-op stays off).
void ApplyIni(std::string_view text, Settings& settings, std::vector<std::string>& errors);

// LICHII_COOP_SERVER, LICHII_COOP_PORT, LICHII_COOP_NAME, LICHII_COOP_PASSWORD,
// LICHII_COOP_COLOR, when set.
// `get` returns a variable's value, or nothing when it is not set.
void ApplyEnvironment(const std::function<std::optional<std::string>(const char*)>& get,
                      Settings& settings, std::vector<std::string>& errors);

// The ini at `ini` (a missing file is fine), then the process environment.
// `errors` are warnings: each drops only its own line (ApplyIni), never the
// rest of the settings, so a key a newer build wrote never turns co-op off.
Settings LoadSettings(const std::filesystem::path& ini, std::vector<std::string>& errors);

} // namespace CoopHook
