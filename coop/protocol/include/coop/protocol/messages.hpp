#pragma once

// The messages of protocol version 0, stages 0 and 1 (docs/protocol.md).
// Plain structs only: no sockets, no ENet, no game. The codec in codec.hpp
// turns them into bytes and back.
// The structs live in the area headers under messages/ (bs-11 header diet); this file adds MessageType, the
// Message variant and the functions over it.

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "coop/protocol/messages/base.hpp"
#include "coop/protocol/messages/session.hpp"
#include "coop/protocol/messages/player.hpp"
#include "coop/protocol/messages/flags.hpp"
#include "coop/protocol/messages/objects.hpp"
#include "coop/protocol/messages/world.hpp"
#include "coop/protocol/messages/modes.hpp"

namespace coop::protocol {

// Message type numbers on the wire. Never renumber; add new ones at the end.
enum class MessageType : std::uint16_t {
  hello = 1,
  welcome = 2,
  refused = 3,
  player_joined = 4,
  player_left = 5,
  ping = 6,
  pong = 7,
  player_status = 8,
  chat = 9,
  player_sample = 10,
  test_payload = 11,
  join_partner = 12,
  flag_set = 13,
  flag_state = 14,
  flag_snapshot = 15,
  host = 16,
  player_equip = 17,
  object_present = 18,
  object_owner = 19,
  handover_ask = 20,
  handover_state = 21,
  object_spawn = 22,
  object_sample = 23,
  object_remove = 24,
  damage = 25,
  player_pose = 26,
  time_of_day = 27,
  grass_cut = 28,
  object_group = 29,
  object_pose = 30,  // protocol 32: a boss's bones (31: kept for enemy ownership)
  world_break = 32,
  world_move = 33,
  world_place = 34,
  world_hit = 35,
  drop_spawn = 36,
  drop_take = 37,
  drop_ask = 38,
  boss_room = 50,  // 50 to 54: boss rooms (docs/dungeons-boss.md)
  sign_cut = 80,   // 80 to 84: signs (docs/world.md, "Signs")
  flag_reset = 135,  // 135 to 139: the host's save load (docs/protocol.md, "Saves")
  flag_load = 136,
  flag_delta = 137,
  flag_delta_ack = 138,
  ocarina_note = 140,  // 140 to 144: the other players' Ocarina (docs/protocol.md, "Ocarina")
  ocarina_sound = 141,
  ocarina_bend = 142,
  flag_origin = 150,  // 150 to 154: who made a shared change (docs/protocol.md, "Who did it")
  join_challenge = 191,  // 191 to 195: the join password (docs/protocol.md, "Join password")
  join_proof = 192,
  save_ask = 206,   // 206 to 215: the host's save sent to guests (docs/protocol.md, "Save transfer")
  save_part = 207,
  save_offer = 208,         // (design-rehost-newer-save-0153: a guest's newer save, offered to the host)
  save_offer_answer = 209,
  pvp_mode = 241,  // 241 to 250: player against player (docs/protocol.md, "PvP")
  pvp_hit = 242,
  pvp_hurt = 243,
  player_life = 251,  // 251 to 255: the co-op HUD (docs/protocol.md, "Hearts")
  fish_lure = 320,  // 320 to 324: the fishing pond (docs/protocol.md, "Fishing")
  rejoin_token = 345,  // 345 to 349: rejoin after a crash or drop (docs/protocol.md, "Rejoin")
  rejoin_claim = 346,
  switch_state = 356,  // room-objects: a room switch's own state (docs/protocol.md, "Switch states")
  dungeon_event = 355,  // 355 to 359: a room gimmick's event started (docs/protocol.md, "Gimmick events")
  door_play = 590,  // 590 to 594: a door another player opens, seen moving (docs/protocol.md, "Doors seen opening")
  pickup_share = 595,  // 595 to 599: shared item pickups (docs/protocol.md, "Shared item pickups"; 596 to 599 kept)
  story_end = 365,  // 365 to 369: shared story cutscenes (docs/protocol.md, "Story cutscene end")
  story_runs = 366,  // (docs/protocol.md, "Story cutscene said again")
  player_ride = 385,  // 385 to 389: riding Epona (docs/protocol.md, "Riding")
  platform_clock = 400,  // 400 to 404: moving platforms' clocks (docs/protocol.md, "Moving platforms")
  platform_counter = 401,  // looping platforms' pause counters (docs/protocol.md, "Moving platforms")
  dbno_mode = 470,  // 470 to 479: down but not out (docs/protocol.md, "Down but not out")
  dbno_state = 471,
  dbno_revive = 472,
  dbno_threat = 473,
  difficulty = 480,  // 480 to 489: difficulty (docs/protocol.md, "Difficulty")
  boss_difficulty = 481,
  scene_enemies = 482,
  voice_frame = 420,  // 420 to 424: proximity voice chat (docs/protocol.md, "Voice")
  mod_list = 490,  // 490 to 499: mods (docs/protocol.md, "Mods")
  mod_settings = 491,
  mod_data = 492,  // protocol 18 (issue 250): the mods' own small values per player
  lobby_action = 510,  // 510 to 519: the Lobby's host moderation (docs/protocol.md, "Lobby")
  lobby_mutes = 511,
  lobby_result = 512,
  lobby_bans = 513,      // design-perma-ban-0144 Phase 3: the kept ban list as the Lobby tab's page shows it
  lobby_ban_edit = 514,  // ... and the host's (or an admin's) Unban / Let in anyway
  local_join = 460,  // 460 to 469: split screen's extra players (docs/protocol.md, "Local players")
  local_joined = 461,
  local_leave = 462,
  local_sample = 463,
  local_message = 464,
  player_look = 430,  // 430 to 434: a look of several parts (docs/protocol.md, "Looks")
  link_sound = 500,  // 500 to 509: the other Links' sounds (docs/protocol.md, "Link sounds")
  link_effect = 501,  // the other Links' effects (row 310; docs/protocol.md, "Link effects")
  enemy_sound = 502,  // build-sync-net-lanes-0144: a shared enemy's sound, by its owner (docs/protocol.md, "Enemy sounds")
  rogue_wave = 503,  // an element sword's wave (docs/protocol.md, "Sword waves"; 504 to 509 kept)
  boss_scene = 520,  // 520 to 524: boss intro and death cutscenes (docs/protocol.md, "Boss cutscenes")
  boss_heart = 521,
  boss_alive = 522,
  join_knock = 525,  // 525 to 529: the host lets joiners in (docs/protocol.md, "Host approval")
  join_allow = 526,
  host_id = 527,     // design-perma-ban-0144: the host's signed id, right before JOIN_CHALLENGE
  player_id = 528,   // design-perma-ban-0144: the game's sealed player id, right before JOIN_PROOF
  bomb_take = 530,  // 530 to 534: a bomb changes hands (docs/protocol.md, "Bomb hand-over")
  bomb_answer = 531,
  bomb_share = 532,
  lift_ask = 535,  // 535 to 539: one player lifts another (docs/protocol.md, "Player lift")
  lift_answer = 536,
  lift_place = 537,
  lift_share = 538,
  pvp_strike = 540,  // 540 to 544: PvP on real bodies (docs/protocol.md, "PvP on real bodies")
  pvp_result = 541,
  pvp_native = 542,
  navi_sample = 545,  // 545 to 549: the players' fairies (docs/protocol.md, "Navi")
  navi_state = 546,
  player_input = 550,  // 550 to 554: a real second Player's input (docs/protocol.md, "Native player input")
  party_wait_mode = 560,  // 560 to 564: wait for the party (docs/party-wait.md, protocol 19)
  player_form = 570,  // 570 to 574: enemy forms in co-op (docs/enemy-forms.md, row 342 P3)
  form_moves = 571,
  kill_credit = 572,
  grab_state = 573,  // design-form-grab phase 2
  kill_owed = 574,   // fix-kill-credit-sent-once-0153
  horse_hit = 575,  // 575 to 579: hits on another player's Epona (docs/protocol.md, "Horse hits")
  side_pick = 580,  // 580 to 589: Heroes vs Villains (docs/heroes-villains.md, protocol 24; 586, 587, 589 protocol 27)
  side_state = 581,
  possess_ask = 582,
  possess_state = 583,
  round_state = 584,
  side_set = 585,
  hv_ready = 586,  // 586, 587, 589: the setup page (design-hv-setup-menu-0144, protocol 27)
  hv_preflight = 587,
  hv_score = 588,
  hv_setup = 589,
  malice_state = 600,  // 600 to 604: Heroes vs Villains, the Malice raise (protocol 30; 602 to 604 kept)
  raise_ask = 601,
  emote = 615,  // 615 to 619: emotes and pings (docs/protocol.md, "Emotes")
  player_name = 630,  // 630 to 634: names (docs/protocol.md, "Changing the name")
  flag_digest = 640,  // 640 to 644: flag heal (docs/protocol.md, "Flag heal"; design-flag-heal-0142)
  flag_digest_ask = 641,
  whisper = 650,  // 650 to 654: private chat (docs/protocol.md, "Private chat", protocol 26; 651 to 654 kept)
  event_ring = 660,  // 660 to 664: lane rings (docs/protocol.md, "Lanes", protocol 27; 661 to 664 kept)
  peer_offer = 665,  // 665 to 669: Steam guest links and Steam ways (docs/protocol.md, "Steam guest links", "Steam ways", protocol 27)
  peer_link = 666,
  peer_end = 667,
  steam_here = 668,
  steam_path = 669,
  mirror_body = 670,  // 670 to 674: the other players' Dark Links (docs/protocol.md, "Mirror bodies"; 671 to 674 kept)
  report_offer = 675,  // 675 to 679: problem reports from the game (docs/protocol.md, "Problem reports together", protocol 31; 676 to 679 kept)
};

using Message = std::variant<Hello, Welcome, Refused, PlayerJoined, PlayerLeft,
                             Ping, Pong, PlayerStatus, Chat, PlayerSample,
                             TestPayload, JoinPartner, FlagSet, FlagState,
                             FlagSnapshot, Host, PlayerEquip, ObjectPresent,
                             ObjectOwner, HandoverAsk, HandoverState, ObjectSpawn,
                             ObjectSample, ObjectRemove, Damage, PlayerPose,
                             TimeOfDay, GrassCut, ObjectGroup, WorldBreak, WorldMove,
                             WorldPlace, WorldHit, DropSpawn, DropTake,
                             DropAsk, BossRoom, SignCut, FlagReset, FlagOrigin,
                             JoinChallenge, JoinProof, SaveAsk, SavePart, PlayerLife,
                             PvpMode, PvpHit, PvpHurt, FishLure, RejoinToken, RejoinClaim, DungeonEvent, DoorPlay, PlayerRide,
                             OcarinaNote, PlatformClock, PlatformCounter,
                             DbnoMode, DbnoStatus, DbnoRevive, DbnoThreat, Difficulty, BossDifficulty, SceneEnemies, VoiceFrame,
                             ModList, ModSettings, ModData, LobbyAction, LobbyMutes, LobbyResult,
                             LocalJoin, LocalJoined, LocalLeave, LocalSample, LocalMessage, LinkSound, LinkEffect,
                             BossScene, BossHeart, PlayerLook, SwitchState, JoinKnock, JoinAllow, HostId, PlayerId,
                             BombTake, BombAnswer, BombShare, LiftAsk, LiftAnswer, LiftPlace,
                             LiftShare, PvpStrike, PvpResult, PvpNative, BossAlive, Emote, PartyWaitMode, NaviSample, NaviState,
                             PlayerInput, PlayerForm, FormMoves, KillCredit, HorseHit, PlayerName,
                             OcarinaSound, SidePick, SideState, PossessAsk, PossessState, RoundState, SideSet, HvScore,
                             OcarinaBend, StoryEnd, StoryRuns, Whisper, FlagDigest, FlagDigestAsk, PickupShare, FlagLoad,
                             FlagDelta, FlagDeltaAck,
                             HvReady, HvPreflight, HvSetup, GrabState, EventRing, EnemySound,
                             PeerOffer, PeerLink, PeerEnd, SteamHere, SteamPath, MirrorBody,
                             LobbyBans, LobbyBanEdit, MaliceState, RaiseAsk, SaveOffer, SaveOfferAnswer, KillOwed,
                             ReportOffer, RogueWave, ObjectPose>;

MessageType type_of(const Message& message);
// A message type's name as docs/protocol.md writes it (PLAYER_POSE); "type N" for a number this build does not name.
// The one table of names: the game's 30 s net line (coop/net/traffic.hpp) and the server's rate-limit line use it.
std::string type_name(std::uint16_t type);

// The ring lanes (EVENT_RING): events every game in the sender's scene gets, so a gap is a loss. sounds: LINK_SOUND,
// LINK_EFFECT, EMOTE, ENEMY_SOUND; world: WORLD_BREAK, WORLD_PLACE, WORLD_HIT, SIGN_CUT, GRASS_CUT, DOOR_PLAY, DUNGEON_EVENT,
// SWITCH_STATE. Nothing else has a ring (a DAMAGE goes to one owner only; a stream's next sample replaces it).
enum class RingLane : std::uint8_t { sounds = 0, world = 1 };
inline constexpr std::size_t kRingLanes = 2;
std::optional<RingLane> ring_lane_of(MessageType type);

// What an envelope may carry (LOCAL_SAMPLE, LOCAL_MESSAGE).
bool local_sample_carries(MessageType type);
bool local_message_carries(MessageType type);
// An extra local player's message in its envelope (LOCAL_SAMPLE or
// LOCAL_MESSAGE by the inner type); nullopt when no envelope carries it.
std::optional<Message> local_envelope(std::uint8_t seat, const Message& inner);
// The message inside an envelope; nullopt when it is not a LOCAL_SAMPLE or
// LOCAL_MESSAGE, or what it holds does not decode.
std::optional<Message> local_inner(const Message& envelope);

// The channel a message is sent on. TEST_PAYLOAD may go on 0 or 3; this
// returns 3 and the test tool picks for itself.
std::uint8_t channel_of(const Message& message);
std::uint8_t channel_of(MessageType type);

// design-sync-smoothness-0152 P2: a type sent order-free (ENet unsequenced) on its unreliable channel. ENet's
// sequenced mode throws away a packet that arrives after a later-sent one on the same channel, and channel 3 carries
// every player's samples and poses, channel 4 every object's samples: one reorder cost some other stream its sample.
// True only for a type whose every receiver places a message by its own stamp or drops one older than the newest it
// took (late_stamp), so a late one is never taken as the newest: presence (server time + sequence), the object copies
// (epoch + time), the pose tracks (a player's and a boss's), the platform clocks (server time), voice (its jitter buffer by sequence), and the
// server's own state for PLAYER_SAMPLE and OBJECT_SAMPLE. NAVI_SAMPLE, LIFT_PLACE, PLAYER_INPUT, PLAYER_RIDE,
// MIRROR_BODY, FORM_MOVES, LOCAL_SAMPLE, WORLD_MOVE, PLATFORM_COUNTER stay sequenced (no such receiver check yet).
// Flip a type here and nowhere else; no protocol change (the flag is per packet, an older receiver takes it).
constexpr bool order_free(MessageType type) {
  switch (type) {
    case MessageType::player_sample:
    case MessageType::player_pose:
    case MessageType::object_sample:
    case MessageType::object_pose:
    case MessageType::platform_clock:
    case MessageType::voice_frame:
      return true;
    default:
      return false;
  }
}

// fix-late-stamp-title-0152: the stamp of a stream's message whose receivers tell a late one by the stamp alone (no
// sequence to say it was sent later: OBJECT_SAMPLE, PLATFORM_CLOCK, PLATFORM_COUNTER, a PLAYER_POSE that is not Link's
// body); nullopt for any other message, and for one with no stamp. A sender whose server time stepped back would have these dropped.
inline std::optional<std::uint64_t> stamp_only(const Message& message) {
  std::uint64_t stamp = 0;
  if (const auto* object = std::get_if<ObjectSample>(&message)) {
    stamp = object->state.time.server_time_us;
  } else if (const auto* bones = std::get_if<ObjectPose>(&message)) {
    stamp = bones->time.server_time_us;
  } else if (const auto* platform = std::get_if<PlatformClock>(&message)) {
    stamp = platform->server_time_us;
  } else if (const auto* counter = std::get_if<PlatformCounter>(&message)) {
    stamp = counter->server_time_us;
  } else if (const auto* pose = std::get_if<PlayerPose>(&message); pose != nullptr && pose->time.sequence == 0) {
    stamp = pose->time.server_time_us;
  }
  return stamp != 0 ? std::optional(stamp) : std::nullopt;
}

// Whether a message of this type may arrive on this channel. False for a type
// this build does not know.
bool allowed_on_channel(MessageType type, std::uint8_t channel);

// The two ends of a connection.
enum class Sender : std::uint8_t {
  client,
  server,
};

// Whether this side may send this message type. HELLO is client only;
// WELCOME, REFUSED, PLAYER_JOINED, PLAYER_LEFT and HOST are server only; the rest go
// both ways. False for a type this build does not know.
bool may_send(Sender from, MessageType type);

}  // namespace coop::protocol
