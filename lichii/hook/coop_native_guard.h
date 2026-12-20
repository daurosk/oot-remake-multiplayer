// SPDX-License-Identifier: GPL-3.0-or-later
// Row 11 G1 (docs/native-player.md "Guard plan"): which component tables belong to another player's real Player
// (a remote native copy), so the game's contact and step-switch queries never take a copy for the player.
//
// One word per player 1-16 (hookshot/src/hos_coop_native_guard.h, HOS_COOP_NATIVE_GUARD_SLOTS): that player's copy's
// component table ([actor+0x270]), 0 = none. Written by the puppet director (Set while a remote copy is present,
// Clear when it is gone or plain) and by the native player's frame (Clear for every player without a live copy);
// read by Hookshot's patch 0053 guard on any game thread. A local co-op player's copy is never listed (it plays at
// this PC: its switches are real), nor our own Link's table.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace CoopNativeGuard {

inline constexpr std::size_t kSlots = 16;  // = HOS_COOP_NATIVE_GUARD_SLOTS

// Lists player `number`'s copy table. False (nothing listed, the slot cleared) for a number outside 1-16, a table
// of 0, or our own Link's table `local_table`. Any thread.
bool Set(std::uint8_t number, std::uint64_t table, std::uint64_t local_table);
// Player `number` has no listed copy (a seat number: no listed seat Link). Any thread.
void Clear(std::uint8_t number);
void ClearAll();
// Row 509 (patch 0078, hos_coop_seat_links.h): the local co-op seats' Links, players kSeatFirst.. (the Director's
// numbers for them, CoopLocalGame::LocalNumber(1..3)). A seat's Link is the game's own Player_<Age>: like a copy it
// writes the game's one PlayerStatus.CurrentPos each frame, which the game's boss-room check reads, so Hookshot's
// patch 0078 skips that write for a listed seat (copies it knows by their Coop... name and the list above). NOT a copy
// for everything else (its switches, prompts and events are real: it plays at this PC), so a seat is never in
// Words(), IsCopy or CopyOf. Clear(number) and the Director's gone/delete steps clear a seat as they clear a copy;
// ClearAll leaves the seats (local co-op runs with the native switch off too): ClearSeats when there is no game.
inline constexpr std::size_t kSeatSlots = 4;  // = HOS_COOP_SEAT_SLOTS
inline constexpr std::uint8_t kSeatFirst = static_cast<std::uint8_t>(kSlots + 1);
// Whether a Director number is a seat Link's (kSeatFirst .. kSeatFirst + kSeatSlots - 1).
inline constexpr bool IsSeatNumber(std::uint8_t number) {
    return number >= kSeatFirst && static_cast<std::size_t>(number - kSeatFirst) < kSeatSlots;
}
// Lists seat Link `number`'s table. False (nothing listed, the slot cleared) for a number outside the seats, a table
// of 0, or our own Link's table `local_table`. Any thread.
bool SetSeat(std::uint8_t number, std::uint64_t table, std::uint64_t local_table);
void ClearSeats();
// Whether `table` is a listed seat Link's (0 never is). Any thread.
bool IsSeat(std::uint64_t table);
// The kSeatSlots words for Hookshot (hos_coop_seat_links). Valid for the module's life.
const std::uint64_t* SeatWords();
// Word i (0-based) of Words() / SeatWords(), 0 past the end (a relaxed atomic load). Any thread.
std::uint64_t CopyTable(std::size_t i);
std::uint64_t SeatTable(std::size_t i);
// Whether `table` is a listed copy's (0 never is). Any thread.
bool IsCopy(std::uint64_t table);

// Row 521 seat case (design-fix-seat-area phase 1, patch-v4 0030, hos_coop_seat_bodies.h): the game's player-only areas
// (LocationArea, LocationArea_LonLonRanch, DungeonRoomArea, TemporarySaveArea, ForbidSetWarpPointArea) ask their AINB
// query QueryPhysicsIsAnyHitSensorCheckLayer (main+0x8307c0) "does ANY body on layer Player touch me"; a seat's Link is
// a real Player_<Age>, so a seat walking into Lon Lon Ranch moved the shared map name, banner, floor and saves. Patch
// 0030's site in that query skips a contact whose body is one of these words for those five areas only (exits, doors,
// camera/BGM areas still see every local Link). kSeatBodySlots words per seat (seat k-1 at (k-1) * kSeatBodySlots):
// the seat Link's rigid bodies, entities and sensors (the query's 0x830a70 gives any body and the layer compare does
// not tell the two lists apart: review-design-fix-seat-area note 1), 0 = none. Set each Director pass (a re-made Link
// has new bodies); cleared with the seat (Clear, ClearSeats, a SetSeat that lists nothing).
inline constexpr std::size_t kSeatBodySlots = 32;  // = HOS_COOP_SEAT_BODY_SLOTS
// A body list's sanity bound (as coop_form_anchor.h addr::kMaxBodyList) and the lowest real address.
inline constexpr std::int32_t kMaxBodyList = 64;
inline constexpr std::uint64_t kMinAddress = 0x100000;
// The physics lists: [[table + kTablePhysics] + kPhysicsBodies] = the lists (coop_form_anchor.h addr, as the game's
// OneshotChangeForceNoHitMode main+0x295f0d0 walks them): entities s32 n +0x18, list +0x20; sensors s32 n +0x38,
// list +0x40; each entry [+8] a group of s32 n +0x10, 0x18-byte items at +0x18, the body at item +8.
inline constexpr std::uint64_t kTablePhysics = 0x50;
inline constexpr std::uint64_t kPhysicsBodies = 0x20;
inline constexpr std::uint64_t kEntityCount = 0x18, kEntityList = 0x20;
inline constexpr std::uint64_t kSensorCount = 0x38, kSensorList = 0x40;
// Every rigid body (entities, then sensors) of the Player whose component table is `table`; empty on a failed read of
// the table's lists. A list or group with a count outside 1..kMaxBodyList, a null entry/group/body or one below
// kMinAddress is skipped. `read(address, out, size)` reads guest memory. Any thread.
template <typename Read>
std::vector<std::uint64_t> SeatBodies(const Read& read, std::uint64_t table) {
    std::vector<std::uint64_t> out;
    std::uint64_t physics = 0, lists = 0;
    if (table < kMinAddress || !read(table + kTablePhysics, &physics, sizeof physics) || physics < kMinAddress ||
        !read(physics + kPhysicsBodies, &lists, sizeof lists) || lists < kMinAddress) {
        return out;
    }
    for (const auto& [count_at, list_at] : {std::pair{kEntityCount, kEntityList}, std::pair{kSensorCount, kSensorList}}) {
        std::int32_t n = 0;
        std::uint64_t list = 0;
        if (!read(lists + count_at, &n, sizeof n) || n <= 0 || n > kMaxBodyList ||
            !read(lists + list_at, &list, sizeof list) || list < kMinAddress) {
            continue;
        }
        for (std::int32_t i = 0; i < n; ++i) {
            std::uint64_t entry = 0, group = 0, items = 0;
            std::int32_t m = 0;
            if (!read(list + 8 * static_cast<std::uint64_t>(i), &entry, sizeof entry) || entry < kMinAddress ||
                !read(entry + 8, &group, sizeof group) || group < kMinAddress ||
                !read(group + 0x10, &m, sizeof m) || m <= 0 || m > kMaxBodyList ||
                !read(group + 0x18, &items, sizeof items) || items < kMinAddress) {
                continue;
            }
            for (std::int32_t j = 0; j < m; ++j) {
                std::uint64_t body = 0;
                if (read(items + 0x18 * static_cast<std::uint64_t>(j) + 8, &body, sizeof body) &&
                    body >= kMinAddress) {
                    out.push_back(body);
                }
            }
        }
    }
    return out;
}
// Lists seat Link `number`'s bodies (the first kSeatBodySlots; the rest of its words 0). Nothing for a number outside
// the seats. Returns how many were listed. Any thread.
std::size_t SetSeatBodies(std::uint8_t number, const std::vector<std::uint64_t>& bodies);
// Whether `body` is a listed seat body (0 never is). Any thread.
bool IsSeatBody(std::uint64_t body);
// The kSeatSlots * kSeatBodySlots words for Hookshot (hos_coop_seat_bodies). Valid for the module's life.
const std::uint64_t* SeatBodyWords();
// The kSlots words for Hookshot (hos_coop_native_copies). Valid for the module's life.
const std::uint64_t* Words();

// Row 353 (rc8: both Links stuck in a wake pose, "event began" every ~4 s at Kakariko): a copy never STARTS a game
// event. The parked copy (500 m under its place, gravity 0) ran the Player's own fall-out code and asked for the
// game's void-out scene (DmF_SY_FallDown, its EventMember's request state 1 then 3) in the viewer's game; that scene
// holds the viewer's Link (the respawn's wake-up pose), the other game saw that player "in their cutscene", parked
// its copy of them, which asked for the same there: a loop. The same goes for every event a shown copy's own Player
// code would ask with its player's input (talk, signs, chests, doors, item gets).
// Every event request goes through the manager's request main+0xd7a820 (Hookshot wrap HOS_COOP_WRAP_EVENT_REQUEST,
// x1 the EventRequestArg). Each asker links its own actor as the starter with main+0x2bc440 (link, actor, flags) at
// arg + kArgStarter: the performer's request main+0x4aa890 (the Player's code calls it from 0x27dcb00-0x28140d0),
// the component asker main+0xfe40f0 (also at arg + kArgStarter2), the room graph's 0xbd1670, 0x280a01c, 0x27091b8.
// A link (read from main+0x2bc440) keeps the actor's unit [actor + kActorUnit] at +kLinkUnit and its u32 id
// [actor + kActorId] at +kLinkId (an empty link: id 0xffffffff).
inline constexpr std::uint64_t kActorId = 0x18;     // u32
inline constexpr std::uint64_t kActorUnit = 0x1b0;  // u64
inline constexpr std::uint64_t kArgStarter = 0x1950;
inline constexpr std::uint64_t kArgStarter2 = 0x1968;
inline constexpr std::uint64_t kLinkUnit = 0x8;
inline constexpr std::uint64_t kLinkId = 0x10;

// Player `number`'s listed copy's starter key (its unit and id, read by the Director with its table). Kept only
// while its table is listed; cleared with it (Clear, ClearAll, a Set that lists nothing). A unit of 0 lists nothing.
// Any thread.
// review-c123-29: a key equal to our Link's (local_unit, local_id) or to another listed copy's is never listed
// (the pair might not be unique per actor), so our own events are never refused.
enum class Starter { none, listed, ours, shared };
Starter SetStarter(std::uint8_t number, std::uint64_t unit, std::uint32_t id, std::uint64_t local_unit = 0,
                   std::uint32_t local_id = 0);
// The player (1-16) whose listed copy has this key, 0 when none. Any thread.
std::uint8_t CopyStarter(std::uint64_t unit, std::uint32_t id);

// The player whose copy starts the event request `arg` (either link), 0 when none or unreadable.
// `read(address, out, size)` reads guest memory (false when it cannot). Any thread, nothing allocated.
template <typename Read>
std::uint8_t RequestStarter(const Read& read, std::uint64_t arg) {
    if (arg == 0) return 0;
    for (const std::uint64_t link : {arg + kArgStarter, arg + kArgStarter2}) {
        std::uint64_t unit = 0;
        std::uint32_t id = 0;
        if (!read(link + kLinkUnit, &unit, sizeof unit) || !read(link + kLinkId, &id, sizeof id)) continue;
        if (const std::uint8_t n = CopyStarter(unit, id)) return n;
    }
    return 0;
}

// design-native-veto: the event manager's veto signal (main+0x4e947c0) asks every Player's slot main+0xe559b0
// "is this Player busy" before an NPC talk, sign or chest, and refuses the event if ANY answers true. A remote copy
// (parked 500 m up, or busy as its player is in THEIR game) answered "busy", so every such event in our game was
// refused (probe v6, lane 2). Hookshot wrap HOS_COOP_WRAP_EVENT_VETO (patch 0069) asks this at phase 0 with x0, the
// Player component that connected the slot: [comp + kCompActor] is its actor, [actor + kActorTable] its component
// table. The player (1-16) whose listed copy's Player this is, so its vote is dropped (answered "not busy"); 0 keeps
// the game's own answer: a failed read, a 0 table, a table nobody lists, and ALWAYS our own Link's table
// `local_table` (carry-design-a 12:13: even if listed by a reuse slip, our Link's vote is never silenced). A copy being
// deleted stays listed until the Director sees it gone (coop_puppet.cpp), so its lingering body's vote is dropped
// too. Any thread, nothing allocated.
inline constexpr std::uint64_t kCompActor = 0x18;
inline constexpr std::uint64_t kActorTable = 0x270;
// The listed slot (1-16) whose word is `table`, 0 when none (0 never is). Any thread.
std::uint8_t CopyOf(std::uint64_t table);
template <typename Read>
std::uint8_t DropVetoVote(const Read& read, std::uint64_t comp, std::uint64_t local_table) {
    if (comp == 0) return 0;
    std::uint64_t actor = 0;
    std::uint64_t table = 0;
    if (!read(comp + kCompActor, &actor, sizeof actor) || actor == 0) return 0;
    if (!read(actor + kActorTable, &table, sizeof table) || table == 0 || table == local_table) return 0;
    return CopyOf(table);
}
// Row 521 (design-fix-521 1d, map shake in dungeons): every real Player carries a room tracker (component
// VolumeStatsUser; Player_Base/_Child/_Adult's VolumeStatsUserParam has IsSetDungeonRoomID: true) that writes ITS
// actor's room into the game's ONE current dungeon room (system 31 +0x7e0, setter main+0x3281570) every frame. The
// HUD's minimap floor (main+0x583500) and every room query read that room, so another player's copy (or a local seat's
// Link) in another room dragged our floor, light and room actors to theirs. Only our Link may set it: the tracker's
// byte +0x22 (IsSetDungeonRoomID) is cleared on every other player's Player, each Director pass (a re-made copy or a
// component re-init has it back at 1). Addresses: build e0f3ccfa (main+).
inline constexpr std::uint64_t kTableRoomTracker = 0x440;  // [table + 0x440] = the tracker (main+0x2c1dd6c)
inline constexpr std::uint64_t kTrackerActor = 0x18;       // [tracker + 0x18] = its actor (main+0x2ec6190)
inline constexpr std::uint64_t kTrackerSetsRoom = 0x22;    // byte: 1 = writes the room (main+0x2ec60d0 cmp #1)
// Clears the room write of the Player whose component table is `table`. True only when the byte was 1 and 0 was
// written. Nothing is written (false) for a table of 0 or our own Link's `local_table`, a tracker of 0, a tracker whose
// actor's table is not `table` (not the layout read), a byte already 0 or any other value, or a failed read.
// `read(address, out, size)` / `write(address, in, size)` reach guest memory. Any thread, nothing allocated.
template <typename Read, typename Write>
bool ClearSetsRoom(const Read& read, const Write& write, std::uint64_t table, std::uint64_t local_table) {
    if (table == 0 || table == local_table) return false;
    std::uint64_t tracker = 0;
    if (!read(table + kTableRoomTracker, &tracker, sizeof tracker) || tracker == 0) return false;
    std::uint64_t actor = 0;
    std::uint64_t actor_table = 0;
    if (!read(tracker + kTrackerActor, &actor, sizeof actor) || actor == 0) return false;
    if (!read(actor + kActorTable, &actor_table, sizeof actor_table) || actor_table != table) return false;
    std::uint8_t sets = 0;
    if (!read(tracker + kTrackerSetsRoom, &sets, sizeof sets) || sets != 1) return false;
    const std::uint8_t zero = 0;
    return write(tracker + kTrackerSetsRoom, &zero, sizeof zero);
}

// One log line for a dropped vote: the first of each player's (since the last ClearAll), then every kRefusedEvery-th;
// taken with the refusals (TakeRefusedLines). Any thread (the same short lock).
void NoteVetoDropped(std::uint8_t number);

// The wrap's refusals, for the log (the native player's frame takes them): the first of each player's event name,
// then every kRefusedEvery-th. Any thread (a short lock of our own; nothing the game waits on).
inline constexpr std::uint64_t kRefusedEvery = 600;
void NoteRefused(std::uint8_t number, std::string_view event);
std::vector<std::string> TakeRefusedLines();
// design-fix-coop-sfx-dropout phase 1: the refusals NoteRefused counted since the last take (all players), with the
// event asked most in that window ("" none): the sound count line's A (coop_link_sound.h SoundCountDue). Any thread.
inline constexpr std::size_t kRefusedWindowNames = 64;  // distinct names kept per window (more are counted, unnamed)
std::pair<std::uint64_t, std::string> TakeRefusedWindow();

// Row 548 (fix-copy-falldown-loop-0141): a copy never judges its own fall. Its own Player code took a pit, water or a
// void plane under it for a void-out: the action PreAbyss (verb 156, coop_dbno_body.h:199), whose AI node
// ExecutePlayerReactionPreAbyss (update main+0x27fe410) asks DmF_SY_FallDown through its performer when its timer
// runs out and asks AGAIN every frame after the refusal above (design-fix-460-461 section 3), ~29,000 asks in one
// player's log. The copy's player's own game judges that fall; its void-out reaches the copy as a pose and a respawn.
// So a listed copy's PreAbyss ask is answered as taken on the action-verb wrap (hookshot HOS_COOP_WRAP_ACTION_VERB),
// as our held Link's is (CoopLiftPlayer::HeldSkipsVerb): the node never runs, nothing is asked.
// Row 828 (fix-copy-gameover-event-loop-0143): the same loop on a copy's death. A copy whose own life reached 0 here
// (its player down or dead: a hit, a freeze, a grab, a burn, drowning all end at life 0) takes the action PreDie
// (verb 141, coop_dbno_body.h:198, the game's InterruptDie), whose death reaction node asks Delayed_GameOver through
// its performer and asks AGAIN every frame after the refusal above (~44,000 asks in one player's log).
// THE RULE (one for the class): a copy never judges its own end. Every Player reaction that ends in a game judgment
// of the player's fate (a void-out: PreAbyss; a death / Game Over: PreDie) is answered as taken for a listed copy;
// its player's own game judges it (its fall, its down, its Game Over), which reaches the copy as poses and a respawn.
// Not in the rule: the other events a copy asks (talk, sign, chest, door, item get) come from its player's input, one
// ask per press, and stay refused by the event wrap; Fall / Land / Swim / WaterDive / PreEvent (the wait for an event
// that already runs) start no event and run as before.
inline constexpr std::int32_t kPreAbyssVerb = 156;
inline constexpr std::int32_t kPreDieVerb = 141;
inline constexpr std::array<std::int32_t, 2> kCopyJudgedVerbs{kPreAbyssVerb, kPreDieVerb};
constexpr bool CopySkipsVerb(std::int32_t main_verb) {
    for (const std::int32_t v : kCopyJudgedVerbs) {
        if (main_verb == v) return true;
    }
    return false;
}
// A copy's BSA (its action component): [table + kTableBsa] (coop_boss_native.h kComponentBsa).
inline constexpr std::uint64_t kTableBsa = 0x188;
// Lists player `number`'s copy's BSA, only while its table is listed. Nothing (the slot's BSA cleared) for a number
// outside 1-16, a BSA of 0 or equal to our Link's `local_bsa`, or no listed table. Cleared with the table (Clear,
// ClearAll, a Set that lists nothing). Any thread.
bool SetBsa(std::uint8_t number, std::uint64_t bsa, std::uint64_t local_bsa);
// The player (1-16) whose listed copy has this BSA, 0 when none (0 never is). Any thread, nothing allocated.
std::uint8_t CopyOfBsa(std::uint64_t bsa);
// One log line for a copy's judged verb (kCopyJudgedVerbs) answered as taken: the first of each player's and verb's
// (since the last ClearAll), then every kRefusedEvery-th; taken with the refusals (TakeRefusedLines). A verb outside
// kCopyJudgedVerbs or a number outside 1-16: nothing. Any thread (the same short lock).
void NoteCopyVerbSkipped(std::uint8_t number, std::int32_t main_verb);

// fix-parked-copy-preabyss-0144: player `number`'s copy's park and height as the Director last saw them (once a frame
// while its table is listed): `parked` = put out of sight above their place (Slot::native_parked), `y` its own height,
// `place_y` their sampled place's (a NaN: not read). The own-verb lines (NoteCopyVerbSkipped,
// NoteCopySeatedVerbSkipped) end with "parked yes|no, y <y> (their place y <place_y>)"; before any SetPlace, or after a
// Clear / ClearAll: "parked ?". A number outside 1-16: nothing. Any thread.
void SetPlace(std::uint8_t number, bool parked, float y, float place_y);
// The words the lines carry (tests): "parked no, y 152.09 (their place y 152.28)".
std::string PlaceWords(std::uint8_t number);

// fix-epona-seat-ride-command-0144 (sibling of row 461 HeldSkipsVerb and rows 548/828 CopySkipsVerb): a seated rider is
// not falling. A copy seated on its horse copy by the game's ride (gravity 0, no ground under it) whose own Player code
// took Fall never lands, and Fall's node plays 'Fall' over every riding command. While player `number`'s copy is
// seated (the Director sets the bit at its Mounted() edge, clears it at the unbind, the ride's give-up, the slot's
// reset; ClearAll clears all), its own Fall, SlippingDown and Slide asks are answered as taken. Off the horse the bit is
// clear and its own fall runs as before. Never set with LICHII_COOP_HORSE_SEAT off.
inline constexpr std::int32_t kFallVerb = 33;
inline constexpr std::int32_t kSlippingDownVerb = 34;
inline constexpr std::int32_t kSlideVerb = 35;
inline constexpr std::array<std::int32_t, 3> kSeatedFallVerbs{kFallVerb, kSlippingDownVerb, kSlideVerb};
// The bit of player `number` (1-16; others: nothing). Any thread.
void SetSeated(std::uint8_t number, bool seated);
bool Seated(std::uint8_t number);
// A seated copy's own fall ask (kSeatedFallVerbs) is answered as taken; nothing else, and nothing while not seated.
bool CopySeatedSkipsVerb(std::uint8_t number, std::int32_t main_verb);
// One log line for a seated copy's fall verb answered as taken: the first of each player's and verb's (since the last
// ClearAll), then every kRefusedEvery-th; taken with the refusals (TakeRefusedLines). A verb outside kSeatedFallVerbs
// or a number outside 1-16: nothing.
void NoteCopySeatedVerbSkipped(std::uint8_t number, std::int32_t main_verb);

}  // namespace CoopNativeGuard
