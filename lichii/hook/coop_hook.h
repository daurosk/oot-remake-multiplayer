// The co-op entry points the patched emulator calls. Built into the
// emulator's core library only when LICHII_COOP is on.
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "coop_chat.h"
#include "coop_settings.h"

namespace Core {
class System;
}

namespace CoopHook {

// Reads the settings (coop.ini in the config folder, then LICHII_COOP_*
// environment variables) and, when a server is set, starts the network
// thread. Safe to call more than once; OnFrame calls it too. Does nothing
// after Shutdown.
void Start();

// Runs once per emulated frame, after the guest's present, on the thread
// that handles the present.
void OnFrame(Core::System& system);

// Says goodbye to the server and joins the network thread. Call once, when
// the program closes (after emulation has stopped).
void Shutdown();

// This game's co-op release, as its HELLO names it (coop_release of its build id: "v0.12.0"); "" when it names none.
// Seed gate (docs/seed-gate.md): compared with the host's in a refusal's words.
std::string OwnRelease();

// Hookshot's menu (hookshot/src/coop_host_menu.h): starts co-op with these
// settings, not coop.ini's. False when co-op runs already, after Shutdown,
// for a code mod, or when the client could not start. Start() before it
// does not connect anywhere when coop.ini names no server.
bool Begin(Settings settings);
// Says goodbye and stops what Begin started; Begin may run again. The ended
// session is kept until Shutdown, so a frame or the overlay still holding
// it stays valid. For the title screen: puppets the game made stay.
void End();

// The player chose another colour while the game runs (hookshot/src/
// coop_look.h): the next frame sends it in PLAYER_EQUIP, so the others'
// puppet of this player changes; a session started later wears it too, not
// the settings' colour. Unset after a colour ("by player number"): the
// others get this player's slot colour. Any thread; works with co-op off.
void SetColor(std::optional<std::uint32_t> color);

// The hosting game changed its session's join password: its own client proves
// the new one when it reconnects to its server. Any thread; nothing with co-op
// off.
void SetJoinPassword(const std::string& password);

// Steam ways (design-direct-connection-0144): the running client's Steam member id (its helper's "ME"; 0: gone), the
// host's member of the newest STEAM_PATH (nullopt: none came since the last call; 0: withdrawn), and the guest
// helper's "OPEN" ports (0, 0: that way ended). Any thread; nothing (nullopt) with co-op off.
void SetSteamHere(std::uint64_t member);
std::optional<std::uint64_t> TakeSteamHost();
void SetSteamWay(std::uint16_t game_port, std::uint16_t link_port);
// Addendum 0151: the guest helper's "LINK" port (guest links, asked in every game; 0: gone). Any thread; nothing with
// co-op off.
void SetSteamLinkPort(std::uint16_t link_port);

// The player saved a new nickname: the running client tells the session (PLAYER_NAME) and joins with it from now
// on, however co-op was started. Any thread; nothing with co-op off (the next start reads coop.ini).
void SetName(const std::string& name);

// The game is held now (the play-test bridge's hold, hookshot/src/coop_playtest.h): no frame runs, so the network
// thread sends our last sample again each keep-alive time (coop::host::Session::set_held), and the others keep a
// still puppet of us instead of fading us out. Any thread, lock-free; nothing with co-op off.
void SetHeld(bool held);

// Row 341: our chat box is open with text in it (coop::protocol::status::typing): the others show a typing mark over
// us. Any thread, lock-free; nothing with co-op off.
void SetTyping(bool typing);
// design-form-buttons-0143 R6: SetTyping's last value (the box open WITH text; an open empty box is not typing): the
// forms button is not armed meanwhile. Any thread, lock-free.
bool Typing();

// What the co-op window shows: one line of text each. Empty when co-op is
// off. Any thread.
struct OverlayLine {
    std::string text;
    bool dim = false;  // a player that is not drawn (other scene, no position)
};
std::vector<OverlayLine> OverlayLines();

// A player drawn over the game, in the pixels of `Markers::width` x `height`
// (the game's scene target; the window scales it to the picture).
struct Marker {
    float x = 0.0f, y = 0.0f;  // centre, from the top left, y down
    float size = 0.0f;         // across
    float alpha = 1.0f;
    bool edge = false;         // just off screen: an arrow at the edge
    float arrow_angle = 0.0f;  // radians, 0 right, pi/2 down
    bool self = false;         // the local player (LICHII_COOP_DEBUG_CAMERA only)
    std::string tag;           // the name tag
    float tag_x = 0.0f, tag_y = 0.0f;  // bottom centre of the text, or top when below
    bool tag_below = false;
    bool tag_head = false;     // over the player's head: drawn as a name tag, no dot
};
struct Markers {
    float width = 0.0f, height = 0.0f;
    std::vector<Marker> items;  // draw in order: far to near
};
// The markers for the last frame, or nothing when the game's camera is not
// known (the panel is then all there is). Any thread.
std::optional<Markers> CurrentMarkers();
// tags-jitter-0121: CurrentMarkers placed again now, on the caller's thread, by the camera of the frame the game is
// building (CoopCamera::Now: the renderer's last finished frame moved onto the game's own view of this frame), for
// what is drawn into that frame (the name tags on the game's balloons, the overlay's tags and edge arrows). The last
// frame's markers as they are when the game gave no view. Any thread.
std::optional<Markers> MarkersNow();
// player-markers-toggle-0144 (Multiplayer > Settings > Map: "Name tags"; LICHII_COOP_NAME_TAGS=0 at start): off, the
// two above hand out no other player's marker (no tag over a head, no edge arrow or dot), on this screen only; the
// map's players are their own rows. Counts from the next frame. Any thread.
void SetNameTags(bool on);
bool NameTagsOn();
// The markers as the Name tags switch leaves them: on, as they are (whatever Heroes vs Villains hid already stays
// hidden); off, only our own debug marker (LICHII_COOP_DEBUG_CAMERA). It only ever takes markers away.
inline void KeepShownTags(Markers& markers, bool tags_on) {
    if (!tags_on) {
        std::erase_if(markers.items, [](const Marker& m) { return !m.self; });
    }
}
// (mod API v5: the mods' labels, hookshot coop_mod_labels.h) World points placed now by the camera of the frame the
// game builds (CoopCamera::Now), with MarkersNow's math (coop::overlay::place): each {x, y, depth} in the pixels of
// width x height (y down), or nothing when behind the camera or not finite. Nothing at all when there is no fresh
// camera (CoopCamera::Fresh with its own reader: a menu, a load). Needs no session. The game's calc thread.
struct PlacedPoints {
    float width = 0.0f, height = 0.0f;
    std::vector<std::optional<std::array<float, 3>>> points;
};
std::optional<PlacedPoints> PlaceNow(const std::vector<std::array<float, 3>>& points);

// The players on the game's maps (coop/overlay/map_icons.hpp, docs/overlay.md
// "Players on the map"): our Link and the others as the last frame had them.
// Nothing when the game is not running, our place is not known, or the frame
// is old. `event`: our own cutscene or talk runs (the game hides its HUD).
struct MapPlayer {
    std::uint8_t number = 0;
    std::string name;
    std::array<float, 3> position{};
    std::optional<std::array<float, 4>> rotation;  // x, y, z, w
    std::optional<std::string> scene;
    float fade = 1.0f;
};
struct MapView {
    std::string scene;
    std::array<float, 3> self{};
    bool adult = false;  // our Link's age (the Customize page's camera, coop_look_view.h)
    bool event = false;
    // rca-trial-start-warp-0144: our Link's actor exists (PlayerReading::link_actor). The place and scene come from the
    // GameUI copy, which outlives Link (issue #341): after a load they are read 80-100 frames before Link stands.
    bool link = false;
    bool solo = false;  // no session: our own Link as co-op idle reads it (what only a session may do asks this)
    std::vector<MapPlayer> others;
};
// Fills `out` (its vectors and strings keep their room: no allocation once
// it has held as many players); false and `out` untouched when nothing.
bool CurrentMapView(MapView& out);

// Chat and the player list, for the co-op window. Any thread.
//
// Sends `text` as chat. False when co-op is off, not connected, or the text
// is refused (empty, too long, control characters); then nothing is added.
// The server does not echo chat, so a sent line is added here as "you: ...".
bool SendChat(const std::string& text);
// A line the player typed (the chat box, the co-op window): SendChat, and when it is not sent a notice in the chat
// says why (CoopChat::NotSentLine: not connected, still joining, reconnecting, co-op off, the line refused) and the
// log names it. With no session the notice still shows (ChatLines). False when not sent.
bool SendTypedChat(const std::string& text);
// The module's own typed commands (coop_hookshot.cpp LocalCommands: /trial, /rogue pick, /rogue offer; each false without
// its dev switch), tried first by SendTypedChat, so the chat box and the test act 'chat' run one chain. nullptr: none.
void SetLocalCommands(bool (*commands)(const std::string& text));
// A notice line in this game's chat only (nothing sent): the session's chat, or with no session the solo lines the chat
// box shows (as SendTypedChat's "not sent" notice). Any thread.
void LocalNotice(std::string line);
// The same, for a line said as the session ends: it goes to the solo lines at once, as the session's chat goes with it.
void EndNotice(std::string line);
// A player's own problem report (design-ingame-bug-report-0153 phase 2A, REPORT_OFFER): SendReportOffer tells the others
// in the session that ours went to the team, by its random id only, so they can add theirs to it; false when nobody else
// is there, it is not sent, or `session` (SessionSerial when the player pressed Send) is not the one we are in now: the
// players of another game are not told. SessionSerial: this Host or Join's own number in this run, 0 for none.
// TakeReportOffers: the others' since the last call (kept at most 8, the newest). Any thread.
struct ReportOfferIn {
    std::uint8_t player = 0;
    std::string name{};   // as the chat names them
    std::array<std::uint8_t, 16> id{};
};
std::uint64_t SessionSerial();
bool SendReportOffer(const std::array<std::uint8_t, 16>& id, std::uint64_t session);
std::vector<ReportOfferIn> TakeReportOffers();
// A private line (WHISPER, protocol 26) to player `number`, typed by the player: shown here as "you -> Saria: ..."
// (CoopChat::Channel::whisper), and in that player's game only. Not sent: a notice says why, as SendTypedChat's
// (not connected, the rate, nobody with that number, ourselves or a seat of our own game). The chat line "/w <player>
// <text>" and "/r <text>" (reply to the last who wrote to us) come here through SendChat. False when not sent.
bool SendWhisper(std::uint8_t number, const std::string& text);
// Who may get a private line now, by number: every other player of the room but this game's seats. Any thread.
std::vector<std::uint8_t> WhisperTargets();
// fix-public-automod-0144: this game is in a public game (its join password is a public room's): the Lobby tab's
// "Vote to kick" row. Any thread.
bool InPublicGame();
// The last player whose private line reached us (/r), 0 when none this session.
std::uint8_t LastWhisperer();
// The last chat lines and room notices (coop_chat.h), oldest first; text and
// when it came.
struct ChatLine {
    std::string text;
    bool notice = false;  // "Saria joined", "connection lost", not chat
    std::uint64_t age_ms = 0;
    CoopChat::Channel channel = CoopChat::Channel::all;  // everyone, or a private line
    std::uint8_t sender = 0;  // who wrote it (colour by this number, not by the text); 0 for a notice
    std::uint8_t peer = 0;    // a private line: whom it is for (our number, a seat of ours, or whom we wrote to)
};
std::vector<ChatLine> ChatLines();
// The session's chat and notices so far (at most CoopChat::kHistory, oldest
// first; none when no session: a new session starts with none). Row 282: the
// - menu's Players view lists them.
std::vector<ChatLine> ChatHistory();
// Everyone in the room, this player first, then by number.
struct PlayerRow {
    std::uint8_t number = 0;
    std::string name;
    bool self = false;
    std::string state;                  // connected, reconnecting, quiet, ...
    std::optional<std::uint32_t> ms;    // self: round trip; others: sample delay
    std::optional<std::string> scene;
    std::optional<std::uint8_t> status;  // others: PLAYER_STATUS bits as last received (protocol::status)
};
std::vector<PlayerRow> PlayerList();

} // namespace CoopHook
