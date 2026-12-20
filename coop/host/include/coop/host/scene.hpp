// Scene rules for drawing other players: which ones share our scene, and
// what to do with their puppet or marker while a cutscene runs. Plan stage 1
// step 3, "Scenes"; see docs/scenes.md.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "coop/protocol/messages/player.hpp"
#include "coop/protocol/scene_place.hpp"

namespace coop::host {

// A view of an optional string (view_of) or of an optional thing's name (name_of), made IN PLACE: never as
// `x ? std::optional<std::string_view>(...) : std::nullopt`, and the functions below take it by const reference. A
// disengaged std::optional<std::string_view> holds uninitialized bytes; each conditional optional copied into a
// by-value parameter is one more copy of them, and once inlined, gcc 13 at -O2 (WSL Ubuntu 24.04's 13.3) loses the
// engaged flag and reads them as a maybe-uninitialized use (-Werror=maybe-uninitialized in coop_ride.cpp, local-ci-linux
// 42bfbfe0; GitHub's gcc passed).
inline std::optional<std::string_view> view_of(const std::optional<std::string>& s) {
  std::optional<std::string_view> v;
  if (s) v.emplace(*s);
  return v;
}
template <class T>
inline std::optional<std::string_view> name_of(const std::optional<T>& t) {
  std::optional<std::string_view> v;
  if (t) v.emplace(t->name);
  return v;
}

// True when both scenes are known and equal. An unknown scene (the reader
// refused it, or no sample has carried one yet) is never the same scene, so
// a player is hidden rather than drawn in the wrong place.
inline bool same_scene(const std::optional<std::string_view>& a,
                       const std::optional<std::string_view>& b) {
  return a && b && !a->empty() && *a == *b;
}

// The place a scene shows, without the era (coop/protocol/scene_place.hpp, shared with the server).
inline std::string_view place_of(std::string_view scene) { return protocol::place_of(scene); }

// True when both scenes are known and show the same place, in either era: a
// child and an adult player in the two Graveyards see each other's puppet.
// Shared objects and flags still need the same scene (same_scene).
inline bool same_place(const std::optional<std::string_view>& a,
                       const std::optional<std::string_view>& b) {
  return a && b && protocol::same_place(*a, *b);
}

// The "in cutscene" bit of a PLAYER_STATUS flags byte. The sender sets it
// from "event running" (event manager +0x68 not zero, sampler.cpp).
inline bool in_cutscene(std::uint8_t status_flags) {
  return (status_flags & protocol::status::in_cutscene) != 0;
}

// What a player is doing, as far as drawing their puppet goes, from the AS
// command in their main slot (PlayerSample field 7; docs/puppet.md, "Cases").
// The names are the commands in AS/Player_Child and Player_Adult (romfs,
// read 2026-11-09); that slot 0 plays them by these names is seen for
// "Wait", "Walk", "Run" and "EvtWait", not yet for these. The game that draws
// a puppet logs "coop: seen: p<n> activity <name>" once per name (coop_seen.h),
// and tools/seen_check.py lists the new names a player log proves.
enum class Activity : std::uint8_t {
  none,
  riding,   // on a horse: "HorseMove", "HorseRide", "Evt_Horse_Talk_N", ...
  ocarina,  // playing the Ocarina freely: "DemoOcarina" (seen: the probe, ocarina-b 2026-11-12),
            // "OcarinaReadyStart", "Ocarina_Adult_B_lp", ...
  crawling, // in the game's own crawl (issue 86): "Crouch" (Tunnel_Wait) and "CrouchLockOnMove" (Tunnel_St,
            // Tunnel_Move_F), the AS/Player_Child.root.asb commands that play the Tunnel_* clips
            // (lichii/hook/coop_dbno_body.cpp CrawlCommand). Not "CrouchLockOnMoveEnd": that is the get-up
            // (Tunnel_Ed) at the way out, shown.
};

inline Activity activity_of(const std::optional<std::string_view>& anim) {
  if (!anim) return Activity::none;
  const std::string_view a = *anim;
  // Getting off ends on the ground; walking up to the horse is on foot.
  if (a.find("Horse") != std::string_view::npos && a.substr(0, 7) != "Dismoun" &&
      a != "HorseAccess") {
    return Activity::riding;
  }
  if (a.substr(0, 7) == "Ocarina") return Activity::ocarina;
  if (a == "Crouch" || a == "CrouchLockOnMove") return Activity::crawling;
  // Played freely, the game's own command is "DemoOcarina" (slot 0, with DemoOcarinaFace and
  // DemoOcarinaFinger beside it; coop_ocarina_sound.h counts it the same way). Only a song being
  // taught, "DemoOcarinaMelodyGet...", is a cutscene.
  if (a.substr(0, 11) == "DemoOcarina" && a.find("MelodyGet") == std::string_view::npos) {
    return Activity::ocarina;
  }
  return Activity::none;
}

// Whether our own event hides the other players. Every event does, except
// the Ocarina played freely: the game runs it as an event (inferred), and
// nothing is staged there that a puppet could walk into.
inline bool local_event_hides(bool event_running, const std::optional<std::string_view>& own_anim) {
  return event_running && activity_of(own_anim) != Activity::ocarina;
}

enum class Visibility : std::uint8_t {
  hide,  // other scene, scene unknown, our cutscene, or in a crawlspace: no puppet (and no marker,
         // but for the crawl: coop_hook.cpp's marker call gives no animation, so their tag stays over it)
  ride,  // same place, on a horse: draw and move as usual, with a copy of
         // their horse under the puppet (issue 199; lichii/hook/coop_ride.h)
  hold,  // same place, but their cutscene runs: animation frozen at the last
         // frame, place followed (issue 194, docs/puppet.md)
  show,  // same place, nobody in a cutscene: draw and move as usual
};

// What to do with one remote player this frame.
// - Different or unknown place (same_place: either era counts): hide.
// - Our own cutscene running (`local_hides`, see local_event_hides): hide
//   every puppet, so none walks into the game's staged shot (puppets are not
//   actors the event knows about).
// - They ride a horse: ride. The puppet shows in its riding animation and a
//   copy of their horse is drawn under it (issue 199: parking it made a rider
//   vanish for the others). Also in a talk on horseback (their cutscene).
// - Their cutscene running: hold, since their animation is the event's, which
//   the puppet may not have; their place is still followed (issue 194). Not while they play the Ocarina: then
//   they stand and play, and show copies that.
// - Issue 86: they crawl through a crawlspace (Activity::crawling) and are not downed (`remote_downed`: their
//   DBNO state is not up): hide. Their real Player is given only their move stick and cannot crawl, and their
//   look donor (or a character's puppet, which takes no pose) stood up or lay in the tunnel's walls, poking out
//   of the hedge. Shown again at the way out (the get-up, CrouchLockOnMoveEnd, is shown). Checked before their
//   cutscene bit, so a crawl the sender's game runs as an event is not held frozen at the mouth either. A downed
//   player's crawl (the same commands, DBNO's lying pose and the game's crawl in the open) stays shown.
inline Visibility visibility(const std::optional<std::string_view>& local_scene,
                             bool local_hides,
                             const std::optional<std::string_view>& remote_scene,
                             std::uint8_t remote_status_flags,
                             const std::optional<std::string_view>& remote_anim = std::nullopt,
                             bool remote_downed = false) {
  if (!same_place(local_scene, remote_scene)) return Visibility::hide;
  if (local_hides) return Visibility::hide;
  const Activity theirs = activity_of(remote_anim);
  if (theirs == Activity::riding) return Visibility::ride;
  if (theirs == Activity::crawling && !remote_downed) return Visibility::hide;
  if (in_cutscene(remote_status_flags) && theirs != Activity::ocarina) return Visibility::hold;
  return Visibility::show;
}

// Whether a remote player's marker and name tag are drawn here (row 352). They stand for the player's copy: with
// `visibility` hide, none; and when this game makes copies (`copies_on`: the puppet pack is loaded), only while that
// player's copy is live (`copy_live`: CoopPuppet::LivePuppets, any kind: a puppet, a real Player or its donor). A copy
// still being made, refused, timed out or deleted shows no tag over nothing (rc8 tour: 'B' over the Kakariko gate for
// the 10 s a real Player's create took and then timed out). Without copies the marker is the only sign of a player and
// stays. Their Navi follows the same live bit (CoopFairy::Follower).
// Row 469: `no_copy` (CoopPuppet::NoCopyPuppets): their copy will not come here (refused kRefusedFast times in a row,
// or wanted and not live for 15 s: a randomizer hold, a pack row the game lacks, creates that time out). Then the tag,
// marker and Navi show at their network place, as with no copies, so a player is never invisible here; a short pending
// create still shows nothing (row 352).
inline bool marker_shown(Visibility v, bool copies_on, bool copy_live, bool no_copy = false) {
  return v != Visibility::hide && (!copies_on || copy_live || no_copy);
}

// Whether a remote player's voice is heard here (docs/voice.md, "Playback"; tracker row 155): only the place counts,
// as for the server's relay. No event hides a voice, unlike the puppet: our own (a talk, a sign, a shop, an item get,
// a cutscene: the puppet hides so it does not walk into the staged shot, but the player still stands there and talks),
// theirs, a menu, a horse or being downed. Another place, or one not known (a scene loading), is not heard.
inline bool voice_heard(const std::optional<std::string_view>& local_scene,
                        const std::optional<std::string_view>& remote_scene) {
  return same_place(local_scene, remote_scene);
}

}  // namespace coop::host
