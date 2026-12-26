// SPDX-License-Identifier: GPL-3.0-or-later
// Full-body pose copy for puppets (docs/puppet.md, "Pose").
//
// Each game frame, on the game's calc thread (the puppet cave's SVC), the
// local Link's skeleton is read: every bone's local transform as the game's
// animation left it. The network thread sends the bones that move as
// PLAYER_POSE at most kSendHz times a second. A received pose is kept per
// player; each frame the newest two are blended and written onto that
// player's puppet skeleton.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <map>
#include <memory>
#include <atomic>
#include <vector>

#include "coop/protocol/messages/player.hpp"

namespace coop::net {
class Client;
struct Event;
}  // namespace coop::net

namespace CoopPuppet {
class Guest;
}

namespace CoopPose {

using Quat = std::array<float, 4>;  // x, y, z, w
using Vec3 = std::array<float, 3>;
using Rows = std::array<float, 9>;  // 3x3 rotation as the game stores it, rows

// Read from the running game with the emulator's debug server (2026-11-09,
// Kakariko, child): see docs/puppet.md, Pose.
namespace addr {
// Actor -> skeleton object: read a pointer at each offset in turn. The model
// object sits inline at +0x120 of the fourth, its skeleton pointer at +0x20.
inline constexpr std::array<std::uint64_t, 5> kSkeletonPath{0x270, 0x8, 0x18, 0x18, 0x140};
inline constexpr std::uint64_t kModelResource = 0x120;  // of the fourth: "FMDL"
inline constexpr std::uint64_t kModelName = 0x8;  // FMDL: pointer to u16 length + chars
inline constexpr std::uint64_t kBoneCount = 0x48;       // u16 in the skeleton object
inline constexpr std::uint64_t kLocalArray = 0x18;      // pointer to the local transforms
inline constexpr std::uint64_t kLocalStride = 0x60;
// One local transform: u32 flags (bits 23 to 30 change with the pose),
// scale (3 floats at +0x10), rotation (3 rows of 4 floats at +0x20, the 4th
// of each 0) and translation (3 floats at +0x50).
inline constexpr std::uint32_t kFlagShift = 23;
inline constexpr std::uint32_t kFlagMask = 0xffu << kFlagShift;
}  // namespace addr

inline constexpr std::size_t kMaxBones = 512;
// fix-playable-npc-carry-0152: the biggest skeleton read. A Character Select character's has up to 685 bones (98 of the
// mod's 232 models are over kMaxBones); of those only the bones under kMaxBones (the wire's kMaxPoseBones) go.
inline constexpr std::size_t kMaxSkeletonBones = 1024;
// The floor of Link's pose stream (the 16-player work): 15 times a second, at most
// kMaxSendBones bones. A smaller session sends more (PlanFor, puppet-smooth).
inline constexpr int kSendHz = 15;
// At most this many of Link's bones go in one pose (about 300 move). First up
// to kRefreshBones of those unsent for kBoneRefreshMs or longer, oldest first
// (a lost or thinned pose, a late joiner: every bone goes again within about
// kBoneRefreshMs + 300 / kRefreshBones sends, ~3 s), then the ones changed most
// since they were last sent. The receiver keeps the rest from its newest pose
// (Track::Fill).
// About 48 x 18 bytes x 15/s = 13 KB/s per player, where every moving bone at
// 30/s was about 160 KB/s.
inline constexpr std::size_t kMaxSendBones = 48;
inline constexpr std::uint64_t kBoneRefreshMs = 500;
// puppet-smooth (owner 2026-11-16: "Animations seem a bit jittery and choppy"). kSendHz and
// kMaxSendBones are the 16-player floor, and were sent to every session: in a 2-player game ~120
// of Link's bones move while he walks, so most of them went every 2nd to 8th pose and were held,
// then jumped (a stair-step at a few steps a second), and the fast limbs were 15 Hz straight
// lines. Now the stream is sized by how many players watch it (the other players whose poses
// reach us: the server sends poses both ways by the same interest). The host relays
// (watchers + 1) x watchers pose streams; kPoseRelayBytes is what they may take of its upload
// (~1.9 Mbit/s, the old 2-player stream). Each sender's share buys bones at 15 Hz first; a share
// big enough for kFullBodyBones at kFastHz goes 30 times a second. Never less than the floor.
// puppet-budget: the plan is a budget in wire BYTES per send, and everything one send carries
// counts in it: each message's header, the moving bones, the whole bones (StillPicker, issue 152)
// and the held pieces (issue 158). Before, the plan counted only the moving bones (at an
// estimated kBoneBytes each) and the whole bones and pieces went on top of it.
// A send goes every IntervalMs() (whole milliseconds: 33 at 30 Hz, 66 at 15 Hz, so 15.15 sends a
// second), and its bytes are sized by that interval, not by hz, so a second never holds more.
//   1 watcher: 30 Hz x 3960 B; 2: 15 Hz x 2640 B; 3: 15 Hz x 1320 B; 4+: 15 Hz x 864 B (the floor).
inline constexpr std::size_t kPoseRelayBytes = 240'000;  // bytes a second, all pose streams
inline constexpr std::size_t kBoneBytes = 14;            // a bone with rotation and translation (pose-rot32)
// pose-rot32: the plans keep the BYTES they were sized in when a bone was 18 B (rotation 4 x s16): the floor and the
// 30 Hz test below count bones at this old size, so the smaller bone buys more bones a send (floor 61 instead of 48),
// not a smaller stream, and no session changes its send rate.
inline constexpr std::size_t kPlanBoneBytes = 18;
inline constexpr int kFastHz = 30;
inline constexpr std::size_t kFullBodyBones = 160;       // ~120 move in a walk, and a margin
// One PLAYER_POSE on the wire (coop/protocol codec): u16 type + u16 length, then u8 player,
// u64 time, u32 sequence, u32 skeleton, u16 bone count; per bone u16 bone, u8 parts, u8 flags,
// then the rotation as one u32 (PackRot32), 3 x s16 translation, 3 x s16 scale as it has them.
inline constexpr std::size_t kPoseHeaderBytes = 4 + 1 + 8 + 4 + 4 + 2;
inline constexpr std::size_t kWholeBoneBytes = 4 + 4 + 6 + 6;
std::size_t WireBytes(const coop::protocol::PoseBone& bone);
std::size_t WireBytes(const coop::protocol::PlayerPose& pose);
// The 16-player floor in bytes (about 13 KB/s at kSendHz): kMaxSendBones x kPlanBoneBytes (864) a send,
// headers, whole bones and pieces included. A send never has less.
inline constexpr std::size_t kFloorSendBytes = kMaxSendBones * kPlanBoneBytes;
struct StreamPlan {
    int hz = kSendHz;
    std::size_t bytes = kFloorSendBytes;  // every pose of one send together
    std::uint64_t IntervalMs() const { return static_cast<std::uint64_t>(1000 / hz); }
};
// The relay share of one stream: kPoseRelayBytes / ((watchers + 1) x watchers), bytes a second.
std::size_t ShareFor(std::size_t watchers);
// What one stream may send a second: its share, or the floor (kFloorSendBytes every kSendHz
// interval, rounded up) where the share is smaller (4 or more watchers: the 16-player design).
std::size_t BudgetFor(std::size_t watchers);
// `watchers`: the other players our poses go to (0 is taken as 1).
// bytes x 1000 / IntervalMs() <= BudgetFor(watchers).
StreamPlan PlanFor(std::size_t watchers);
inline constexpr std::size_t kRefreshBones = 8;
// A bone is changed once a packed part moved more than this (in the packed
// units: 1/kPoseUnit of a translation or scale). A rotation is compared unpacked (BonePicker::Change)
// in 1/32767 of a quaternion part, as the old s16 packing; one step of its packing (kRot32Step)
// is ~45 of these, so any change of its packed value (one unit of the packing) makes it changed.
inline constexpr int kBoneStep = 8;
// A part counts as moving once it differs from the first read by more than this.
inline constexpr float kMoved = 1e-4f;

// Held pieces (issue 158). The pieces in a Link's hands have skeletons of
// their own that the game animates apart from Link's: the slingshot's band
// pulled back with a seed in it, then let go when it shoots; the bow's string.
// The puppet's copy of the piece is not animated by anyone, so it stayed
// pulled back after the shot. Each piece out in a hand slot below (the
// EquipmentUser's hand slots: 1 SubWeapon, 2 ThirdWeapon, 3 Bow, 5 Tool,
// 6 SubTool; not the sword or shield) is sent as a PLAYER_POSE of its own
// skeleton, every bone, and written onto the piece of that skeleton in the
// puppet's hands. No new message: the skeleton id tells the poses apart.
inline constexpr std::array<std::uint32_t, 5> kPieceSlots{1, 2, 3, 5, 6};
inline constexpr std::uint32_t kMaxPieceBones = 64;      // bigger: not sent
inline constexpr std::uint64_t kPieceRefreshMs = 250;    // an unchanged piece, again
inline constexpr std::uint64_t kTrackForgetMs = 5000;    // a skeleton not heard from
inline constexpr std::size_t kMaxTracks = 12;            // skeletons kept per player (anim-sync-all: + copies)

// anim-sync-all P1 (coord reports/design-anim-sync-all.md): every other body a player's game animates and the others
// draw as a copy (P1 our Epona; later our shots, our form) goes as a PLAYER_POSE of its own skeleton as well, every
// bone up to kMaxBones by its own picker (B1), and is written on that player's copy of the same skeleton id
// (WriteCopies), whose AS commands then stop (DrivesCopy). No new message: the id tells them apart; an older game
// keeps such a track <= kTrackForgetMs and writes it nowhere. LICHII_COOP_COPY_POSE=0: off (AS name+frame as before).
enum class SourceKind : std::uint8_t { horse = 0, shot = 1, form = 2 };
inline constexpr std::size_t kSourceKinds = 3;
// B3: a copy is driven by its track only once the track has every bone, or this long after its first pose (the
// refresh tier sends kRefreshBones a send: 158 bones in ~1.3 s at 15/s). Before that it keeps its AS (no mixed body).
inline constexpr std::uint64_t kCopyWholeMs = 2000;

// One bone of a pose: the parts that move.
struct BonePose {
    std::uint16_t bone = 0;
    std::uint8_t flags = 0;
    std::optional<Quat> rotation;
    std::optional<Vec3> translation;
    std::optional<Vec3> scale;
};

struct Pose {
    std::uint32_t skeleton = 0;
    std::vector<BonePose> bones;  // increasing bone order
};

Quat RowsToQuat(const Rows& m);  // normalised, w >= 0
Rows QuatToRows(const Quat& q);  // q normalised first; identity if it is 0
// design-pose-rot32: a rotation on the wire (PLAYER_POSE, protocol 26) is ONE u32, "smallest three". The unit quaternion is turned so its largest part is positive; bits 31-30 say which part that is (left out,
// rebuilt as sqrt(1 - the others squared)); the other three, in x y z w order without it, go as kRot32Bits bits each
// (bits 29-20, 19-10, 9-0), each over -kRot32Range .. +kRot32Range in kRot32Steps steps (0 exactly at the middle
// value; the top value 1023 is never made). UnpackRot32 gives the quaternion normalised with w >= 0, as RowsToQuat
// does on the sender. PackRot32 does not round each part on its own (the rebuilt part would carry the others' error,
// up to 0.27 degrees): it tries the 8 floor/ceil choices of the three parts, decodes each with UnpackRot32 and keeps
// the nearest to q (largest |dot|; ties: the lowest choice, so one q always packs the same). Worst 0.159 degrees a bone.
inline constexpr int kRot32Bits = 10;
inline constexpr std::uint32_t kRot32Steps = (1u << kRot32Bits) - 2;  // 1022: values 0..1022, 511 is 0
inline constexpr float kRot32Range = 0.70710678f;                   // 1 / sqrt 2: a smaller part never exceeds it
inline constexpr float kRot32Step = 2.0f * kRot32Range / static_cast<float>(kRot32Steps);  // one step of a part
std::uint32_t PackRot32(const Quat& q);
Quat UnpackRot32(std::uint32_t packed);
std::array<std::int16_t, 3> PackUnit(const Vec3& v);  // scaled by protocol::kPoseUnit
Vec3 UnpackUnit(const std::array<std::int16_t, 3>& v);
// Shortest-path normalised lerp from a to b; t in [0, 1].
Quat Nlerp(const Quat& a, const Quat& b, float t);

// A skeleton's id, sent with every pose: the bone count in the low 9 bits and
// a hash of the model's name ("Player_Child", "Player_Adult") above it, so a
// puppet applies only a pose of its own model.
std::uint32_t SkeletonId(std::uint32_t bone_count, std::string_view model_name);
// Over 511 bones the low bits are 511 and the count goes into the hash.
std::uint32_t BoneCountOf(std::uint32_t skeleton);
// fix-playable-npc-carry-0152: the id of a body that names its model as Link's ("Player_Child", "Player_Adult") and has
// not his bone count: a Character Select character. Every one of them has Link's model name, so two characters with
// one bone count had one id; `layout` (a hash of every bone's parent and rest place) tells them apart. 0: SkeletonId.
std::uint32_t LayoutSkeletonId(std::uint32_t bone_count, std::string_view model_name, std::uint32_t layout);
inline constexpr std::uint32_t kLinkChildBones = 309, kLinkAdultBones = 327;
// Row 316 (navi-316-gap): our own Navi (the actor Npc_Navi) goes as one more pose (after Link's body, in what it leaves), with the id
// NaviSkeletonId(her bone count), so each other game writes her pose on our fairy (WriteNavi): their copy of our
// Navi plays our Navi's own animation (wait, talk, attention, lock-on, worry, ocarina), not their own Navi's. The id
// hashes the actor name, not the model read: the fairy's model (Dm_Npc_Navi, a look copy) has another name and the
// same skeleton. A build without it never writes such a pose (no held piece has that id). LICHII_COOP_NAVI_POSE=0: off.
inline constexpr std::string_view kNaviActor = "Npc_Navi";
// navi-pose-budget: her pose goes in what Link's moving bones leave; when that left her out this long, one
// slot of at most 1 / kNaviSlotDiv of the send before his moving bones (well inside kFreshMs: her stream never
// stops while she is out; about 1/4 of one send in ~4 at kSendHz).
inline constexpr std::uint64_t kNaviMinGapMs = 250;
inline constexpr std::size_t kNaviSlotDiv = 4;
// fix-form-puppet-mirror-0144: our live form's body (SourceKind::form) picks first in each send, outside the held
// pieces' turn, in kFormBodyQuarters / 4 of what the whole bones leave. Link is hidden in a form (the other games park
// his copy and draw the form copy), so the pieces' half left the form's body capped (an Iron Knuckle, 237 bones, at
// ~1968 B of a 3960 B send with 1165 B unused; at 3 players every kind over ~90 bones) while bones nobody draws went
// every send: held, then jumping limbs. Link's moving bones keep the rest (a game that shows Link instead - no copy in
// its pack, an older game - and his track stays fresh for the swap back). Epona copies keep the pieces' half.
inline constexpr std::size_t kFormBodyQuarters = 3;
// fix-hookshot-chain-puppet-0144 (owner 12-14: "the others see only the hook tip, not the whole chain"): with no form,
// our newest live hookshot chain (SourceKind::shot, Item_Hookshot_Chain: 128 bones, all moving while it flies) picks
// first the same way, lean, in kShotBodyQuarters / 4. In the pieces' half, in turn with the hookshot's own body in the
// hand, it took ~1-2 s to come whole at 4+ watchers (864 B a send), and the copy waits for every bone (B3, kCopyWholeMs)
// while the tip is out 0.2-1.5 s: the others drew the tip with its AS only. Link stays drawn here (aiming, pulled
// along: few moving bones) on the quarter left, for the tip's short life.
inline constexpr std::size_t kShotBodyQuarters = 3;
// The form body's sender line and each copy's evenness line: at most one per this (per copy).
inline constexpr std::uint64_t kFormProofMs = 10000;
std::uint32_t NaviSkeletonId(std::uint32_t bone_count);
// Our own Navi (kNaviActor) while she is out, as OnCalcFrame last found her; 0 none (put away, no Link, a load).
// Any thread. Her ELink user's effects go to the others as LINK_EFFECT piece kLinkEffectNavi (coop_objects.cpp).
std::uint64_t OurNavi();
// The name of the actor's model ("Player_Child", "Player_Adult") when it has
// a skeleton and an FMDL model resource; nothing when not (yet).
std::optional<std::string> ModelNameOf(CoopPuppet::Guest& guest, std::uint64_t actor);
// An actor's skeleton as its model resource names it (FMDL +0x18 the FSKL: +0x10 its bones, 0x58 each, the name
// first, u16 parent at +0x22; u16 count at +0x38, tools/puppet_pack/bfres.py): its skeleton id (the poses'), each
// bone's name and parent (-1 none). nullopt when unreadable or the count is not the skeleton object's.
struct BoneTable {
    std::uint32_t skeleton = 0;
    std::vector<std::string> names;
    std::vector<int> parents;
};
std::optional<BoneTable> BoneTableOf(CoopPuppet::Guest& guest, std::uint64_t actor);
// design-boss-weak-points-0153 (reads only): where the bone `name` of `actor` is in the world now: the actor's place and
// turn, then each local transform from the root bone down to it. The way there is found once per skeleton object.
// nullopt: no such bone or not read.
class BoneFinder {
public:
    std::optional<Vec3> Place(CoopPuppet::Guest& guest, std::uint64_t actor, std::string_view name);

private:
    std::uint64_t object_ = 0;
    std::uint64_t resource_ = 0;
    std::string name_;
    std::vector<std::uint16_t> chain_;  // root first; empty: the skeleton has no such bone
};
// fix-ocarina-puppet-upside-down-0143 (reads only): bone `bone`'s local rotation in `actor`'s skeleton now, and the
// newest one heard of player `number`'s skeleton `skeleton` (Track::Fill's newest, unblended); nullopt not read.
std::optional<Quat> LocalRotation(CoopPuppet::Guest& guest, std::uint64_t actor, std::uint16_t bone);
std::optional<Quat> HeardRotation(std::uint8_t number, std::uint32_t skeleton, std::uint16_t bone);

// jitter-3: a pose with its sample time is shown at the place's own time:
// presence shows the place Settings::show_delay_us (100 ms) behind the server
// clock, and the pose was blended by its ARRIVAL, about one interval behind:
// the limbs ran ahead of the body's place and played unevenly with the
// network's jitter. Timed poses are kept (kKeepPoses) and the
// two around now - kShowDelayMs blended. fix-players-choppy-0144: 16 (about 1 s at 15 Hz) so the
// longest delay (ShowDelay::kMaxUs, 600 ms) still has a pose on both sides; 8 was 0.5 s.
inline constexpr std::uint64_t kShowDelayMs = 100;  // coop/presence Settings::show_delay_us
inline constexpr std::size_t kKeepPoses = 16;

// idle-twitch (owner: "other puppets still twitch a little while standing still"). About 300 of
// Link's bones move and a pose carries at most kMaxSendBones (48), so while he stands breathing
// (every bone a little, none much) each bone goes about every 300-500 ms, by age. The receiver
// held it between and blended its whole step over the one pose interval it came in (66 ms):
// every limb moved in small jerks a few times a second. Now a bone sent again after more than
// kRampAfterMs whose step is slow (under kRampRad / kRampUnit a second: idle breathing, not a
// real move) is eased to its new value over the time since it was last sent, from where it was
// shown (it reaches it that much later; a slow bone's lag is a fraction of a degree). A fast step
// (a real move: the bone is sent again at once, by its change) is shown as before.
inline constexpr std::uint64_t kRampAfterMs = 100;  // 1.5 pose intervals at kSendHz
inline constexpr std::uint64_t kRampMaxMs = 600;    // kBoneRefreshMs and a pose
inline constexpr float kRampRad = 0.35f;            // ~20 degrees a second
inline constexpr float kRampUnit = 0.2f;            // a translation or scale part, a second

// The newest poses of one remote player, and the blend shown now.
class Track {
public:
    // `made_ms`: when the sender's game made it, on our steady clock (the
    // sample time through the clock offset); 0: not known, shown by arrival.
    // `sent`: the bones the sender really sent in it (the rest Fill's copies); nullptr: every bone.
    void Push(Pose pose, std::uint64_t now_ms, std::uint64_t made_ms = 0,
              const std::vector<std::uint16_t>* sent = nullptr);
    // idle-twitch: a received pose (the bones sent) filled (Fill), its slow bones eased
    // (kRampAfterMs), and pushed. Returns how many bones are being eased.
    std::size_t Add(Pose sent, std::uint64_t now_ms, std::uint64_t made_ms);
    // The pose to show at now_ms. Timed: the one at now_ms - delay_ms (the
    // player's delay, coop_show_delay.h; report 37),
    // the two around it blended. Untimed: one interval behind, the last two
    // blended, so a 30 Hz stream plays smooth at 60 frames a second.
    std::optional<Pose> At(std::uint64_t now_ms, std::uint64_t delay_ms = kShowDelayMs) const;
    std::uint64_t last_ms() const { return newest_ms_; }
    bool Timed() const { return !timed_.empty(); }
    std::size_t Eased() const { return ramps_.size(); }  // idle-twitch: slow bones being eased
    std::size_t Bones() const { return newest_ ? newest_->bones.size() : 0; }  // anim-sync-all B3: bones known
    // `pose` (some bones of this track's skeleton: the sender sends only those
    // that changed most) with the bones it lacks taken from the newest pose.
    Pose Fill(Pose pose) const;

private:
    std::optional<Pose> older_;
    std::optional<Pose> newest_;
    std::uint64_t older_ms_ = 0;
    std::uint64_t newest_ms_ = 0;
    std::vector<std::pair<std::uint64_t, Pose>> timed_;  // by made time, oldest first
    // fix-players-choppy-0144: per timed pose, the bones its sender sent (sorted; nullopt: all). At 4+ watchers a
    // pose carries ~60 of Link's ~120 moving bones, so a fast bone goes every 2nd-4th pose and Fill holds it between:
    // drawn held, then jumped (the log's "limbs: ... jumps 17-220/s"). At() blends such a bone between the poses
    // around the shown time that carried it (SpanBones).
    std::vector<std::optional<std::vector<std::uint16_t>>> timed_sent_;
    bool SentIn(std::size_t i, std::uint16_t bone) const;
    void SpanBones(Pose& out, std::uint64_t show, std::uint64_t delay_ms, std::size_t i) const;
    // idle-twitch: when each bone was last sent (made time), and the slow ones being eased.
    struct Ramp {
        BonePose from;
        BonePose to;
        std::uint64_t start_ms = 0;
        std::uint64_t span_ms = 0;
    };
    std::map<std::uint16_t, std::uint64_t> sent_ms_;
    std::map<std::uint16_t, Ramp> ramps_;
};

// jitter-3's proof number: how even the shown pose's change is from frame to
// frame (the summed bone turn), as CoopFollow::Steps reads the place: the mean
// |1 - change / last change| over frames that both moved; 0 is even.
// puppet-smooth: the change is taken per second of frame time (an uneven frame rate is not the
// puppet's unevenness; `Raw` keeps the old per-frame number to compare with older logs), and
// `Jumps` counts a bone shown exactly the same (a held copy) for kJumpHeldFrames frames or more that
// then moves more than kJumpRad in one: the stair-step a bone left out of poses makes. Smooth
// playback has about none (a bone the sender skips at a turning point, unchanged, holds one interval).
// Only a bone that moved before its hold counts: a puppet coming into view is held on its first
// pose for kShowDelayMs (nothing earlier to blend from) and then starts, which is no stair-step.
struct EvenReport {
    float uneven = 0.0f;  // by frame time
    float raw = 0.0f;     // per frame, as before puppet-smooth
    int moving = 0;       // frames that moved, of both
    float jumps_per_s = 0.0f;
};
class Evenness {
public:
    // A report every kEvenReportMs, else nothing.
    std::optional<float> Step(const Pose& shown, std::uint64_t now_ms, int* frames = nullptr);
    // The whole report of the last Step that gave one.
    const EvenReport& Last() const { return report_; }

private:
    std::optional<Pose> last_;
    static constexpr int kNotMoved = 255;  // held_: not moved since the bone list (re)started
    std::vector<std::uint8_t> held_;  // per bone index: frames shown exactly the same, in a row
    std::uint64_t last_ms_ = 0;
    float last_change_ = 0.0f;
    float last_rate_ = 0.0f;
    float sum_ = 0.0f;
    float raw_sum_ = 0.0f;
    int moving_ = 0;
    int jumps_ = 0;
    std::uint64_t start_ms_ = 0;
    EvenReport report_;
};
inline constexpr float kJumpRad = 0.01f;   // ~0.6 degree in one frame after a held one
inline constexpr int kJumpHeldFrames = 3;  // ~50 ms: longer than one 30/s interval
inline constexpr float kHeldChord = 2e-6f;  // |a - b| of a held copy blended (float rounding)
inline constexpr std::uint64_t kEvenReportMs = 5000;
inline constexpr float kEvenMovingRad = 0.02f;  // summed over the bones
inline constexpr std::uint64_t kEvenGapMs = 250;  // carry-smooth-0121: a longer gap between Steps starts again

// Still bones (held-piece, issue 152). Only bones (and parts of bones) that
// moved since the first read go in the moving pose above; a bone our game
// holds still at a value of its own (Weapon_R, the right hand's bind bone,
// which the Ocarina, the shield in hand and the right-hand tools hang from)
// was never sent, so the puppet kept its own value for it, and what hangs
// from it showed turned (the upside-down Ocarina). So every bone also goes
// whole (rotation, translation and scale) now and then: up to kStillBones a
// pose, a bone never sent first, then the one unsent longest, each again
// after kStillRefreshMs. About 500 bones / (8 x 15 a second): every bone
// within ~4 s of joining, then every ~4-8 s.
inline constexpr std::size_t kStillBones = 8;
inline constexpr std::uint64_t kStillRefreshMs = 4000;

// The sender's side of kStillBones: which whole bones go in this pose.
class StillPicker {
public:
    // `all`: every bone of the skeleton, whole, increasing order. Returns at
    // most `budget` of them, increasing order, remembered as sent at now_ms.
    // puppet-budget: and at most `bytes` of them on the wire.
    std::vector<coop::protocol::PoseBone> Pick(std::uint32_t skeleton,
                                               const std::vector<coop::protocol::PoseBone>& all,
                                               std::uint64_t now_ms, std::size_t budget = kStillBones,
                                               std::size_t bytes = SIZE_MAX);

private:
    std::uint32_t skeleton_ = 0;
    std::map<std::uint16_t, std::uint64_t> sent_ms_;
};

// Two picks of one pose as one increasing list; a bone in both is `whole`'s.
std::vector<coop::protocol::PoseBone> MergeBones(const std::vector<coop::protocol::PoseBone>& moving,
                                                 const std::vector<coop::protocol::PoseBone>& whole);

// The sender's side of kMaxSendBones: which of a full pose's bones to send now.
class BonePicker {
public:
    // `refresh_ms`: a bone unsent this long goes in the refresh tier (kBoneRefreshMs for Link,
    // kPieceRefreshMs for a held piece).
    explicit BonePicker(std::uint64_t refresh_ms = kBoneRefreshMs) : refresh_ms_(refresh_ms) {}
    // `full`: every moving bone, increasing order. Returns as many of them as fit in `bytes` on
    // the wire (WireBytes; puppet-budget: was a bone count), increasing order, and remembers them
    // as sent at now_ms. `going`: bones (increasing) this pose already carries whole
    // (StillPicker): remembered as sent with `full`'s value, not picked again, cost nothing here.
    std::vector<coop::protocol::PoseBone> Pick(std::uint32_t skeleton,
                                               const std::vector<coop::protocol::PoseBone>& full,
                                               std::uint64_t now_ms,
                                               std::size_t bytes = kFloorSendBytes - kPoseHeaderBytes,
                                               const std::vector<std::uint16_t>& going = {});
    // How far `now` is from `then`, in packed units; a part come or gone is far.
    static int Change(const coop::protocol::PoseBone& then, const coop::protocol::PoseBone& now);
    // fix-form-puppet-mirror-0144 (proof line): of the last Pick, the bones that wanted to go for a change (moved past
    // kBoneStep, or never sent) and how many of those did not fit its bytes.
    std::size_t LastChanged() const { return last_changed_; }
    std::size_t LastLeftOut() const { return last_left_out_; }
    // fix-form-puppet-mirror-0144: lean picks (our form's body, read whole each frame by ReadPiece, 20 B a bone): a
    // picked bone leaves out its translation and scale when each equals the value last sent for it (the receiver's
    // Track::Fill keeps the last of each part), so the share carries the body's rotations (8 B a bone); a bone goes
    // whole again once its last whole send is refresh_ms old, kRefreshBones a pick, oldest first (a lost pose leaves
    // a part stale for about a body's bones / kRefreshBones sends at most).
    void SetLean(bool lean) { lean_ = lean; }

private:
    struct Sent {
        coop::protocol::PoseBone bone;
        std::uint64_t ms = 0;
        std::uint64_t whole_ms = 0;  // lean: its last send with every part
    };
    std::uint64_t refresh_ms_;
    bool lean_ = false;
    std::uint32_t skeleton_ = 0;
    std::map<std::uint16_t, Sent> sent_;
    std::size_t last_changed_ = 0, last_left_out_ = 0;
};

// The local player's actor, as coop::host::PlayerReader finds it; 0 none.
std::uint64_t FindPlayer(CoopPuppet::Guest& guest, std::uint64_t main_base);

// Calc thread: copy every bone's local transform of `from`'s skeleton onto
// `to`'s, when both skeletons are found and have the same bone count. For
// the fairies: the local Navi's wing beat onto each puppet's Navi, whose own
// actor plays no animation. `note` (may be null) gets both models and bone
// counts, or why nothing was copied.
bool CopySkeleton(CoopPuppet::Guest& guest, std::uint64_t from, std::uint64_t to,
                  std::string* note);

// Calc thread (the fairies' wing beat): write player `number`'s own Navi pose (row 316, kNaviActor) on `fairy`
// when a fresh one of her bone count has come (kFreshMs); false when none (an older build, no Navi out there,
// another bone count): the caller copies the local Navi's beat as before.
bool WriteNavi(CoopPuppet::Guest& guest, std::uint8_t number, std::uint64_t fairy, std::uint64_t now_ms);

// Calc thread, once a frame: read the local player's skeleton and write the
// shown pose onto each live puppet. puppets: (player number, actor); the
// debug puppet (number 0) copies the local player's own pose.
void OnCalcFrame(CoopPuppet::Guest& guest, std::uint64_t main_base,
                 const std::vector<std::pair<std::uint8_t, std::uint64_t>>& puppets,
                 std::uint64_t now_ms);
// Network thread: send the newest local pose when it is time.
void Send(coop::net::Client& client, std::uint64_t now_ms);
// What Send sends now: Link's pose, then each held piece that changed (or
// every kPieceRefreshMs while it holds still), then our Navi's pose in the bytes
// Link's moving bones left, or a small slot every kNaviMinGapMs (navi-pose-budget). Empty when it is not time.
std::vector<coop::protocol::PlayerPose> TakeOutgoing(std::uint64_t server_now_us,
                                                     std::uint64_t now_ms);
// Network thread: keep a received PLAYER_POSE.
void OnEvent(const coop::net::Event& event, std::uint64_t now_ms);
void Receive(const coop::protocol::PlayerPose& pose, std::uint64_t now_ms);
// design-ocarina-songs-heard phase 3 (the "ocarina look" line): the bones player `number`'s received poses of
// `skeleton` carried since `since_ms` (each once, in bone order).
std::vector<std::uint16_t> BonesHeard(std::uint8_t number, std::uint32_t skeleton, std::uint64_t since_ms);
// jitter-3: the client's server clock at our steady `now_ms` (Send sets it);
// received poses are then shown at their sample time (Track::Push made_ms).
void SetClock(std::uint64_t server_now_us, std::uint64_t now_ms);
// LICHII_COOP_DEBUG_POSE=1: a line a second with bone counts and rates.
// The pose copy wins over the AS commands: a puppet whose poses arrive plays
// no AS command of its own (see Drives). LICHII_COOP_POSE_AS=1 (as_too) plays
// them as well, as before the pose copy.
void SetLog(std::function<void(const std::string&)> log, bool debug, bool as_too = false);
// Calc thread: whether the pose copy drives this player's puppet now (poses
// arrived in the last kFreshMs), so the director plays no AS command on it.
bool Drives(std::uint8_t number, std::uint64_t now_ms);
// Row 431: whether player `number`'s body poses come now (one arrived in the last kFreshMs), whatever plays the AS
// commands and whoever is shown by them (Drives without those two): the planner's question, "is there a pose for a
// body that takes bones to show". Any thread.
bool Comes(std::uint8_t number, std::uint64_t now_ms);
inline constexpr std::uint64_t kFreshMs = 1000;
// fix-playable-npc-carry-0152: whether a Character Select character's body takes its player's poses: only at the world
// build (a first-SVC write left Sheik stiff, 2026-11-18). LICHII_COOP_CHARACTER_POSE=0: never, as before.
bool CharacterPoseOn();
// Calc thread, after OnCalcFrame: `bodies` (player, their character's look donor or puppet, drawn or parked): notes
// whether that player's fresh poses are of that body's skeleton. One log line each time the answer changes.
void NoteBodies(CoopPuppet::Guest& guest, const std::vector<std::pair<std::uint8_t, std::uint64_t>>& bodies,
                std::uint64_t now_ms);
// Any thread: NoteBodies' yes in the last kFreshMs. False for a character this game cannot make (another body stands
// in, whose skeleton is not theirs) and for a player whose poses stopped: their AS commands show them, as before.
bool Fits(std::uint8_t number, std::uint64_t now_ms);
// Calc thread, after OnCalcFrame: whether a body pose of this player was
// written on its puppet in the last kFreshMs (puppet-anim, issue #36/#41).
// Poses that arrive but are not written (another skeleton: age, model) or a
// stream that stopped leave the puppet to its AS commands, never frozen in
// the last pose written. The director goes by Drives && Writes.
bool Writes(std::uint8_t number, std::uint64_t now_ms);
// lift-anim-0131: players shown by their AS commands, never their bones (bit n: player n; CoopLiftPlayer::ShownOfLifts
// .carried, a carried player). Their puppets take no body pose (written or not) and Drives says no at once, so
// the director plays the carried pose their samples name the same frame. Any thread.
void SetAsShown(std::uint32_t players);
// carry-fable-5 (owner rc0130 0931c9bff: "Carry animation still sliding"): what OnCalcFrame did on ONE watched actor
// since the last call (a real Player that takes its player's poses while its Lifter holds, Director::PoseFrame):
// frames a body pose was written, frames none came (no fresh pose of its skeleton), frames refused, and whether the
// game kept the bone written the frame before or put its own over it. Calc thread. Another actor than the one
// watched: watched from now on, zeros returned.
struct ActorWrites {
    unsigned written = 0, none = 0, refused = 0, kept = 0, overwritten = 0;
};
ActorWrites TakeWritesOf(std::uint64_t actor);
// Tests only: every received track, our outbox, plan, log and SetAsShown back to a fresh start. The state is one
// per process, so without it a test's poses (their times, their players) leak into the next test.
void ResetForTests();
bool AsShown(std::uint8_t number);

// anim-sync-all P1. Present thread: the actors of one kind our game animates and the others draw as copies (empty:
// none now), read with Link's skeleton on the calc thread and sent after the held pieces in their half of a send.
void SetSources(SourceKind kind, std::vector<std::uint64_t> actors);
// A copy that shows player `number`'s body of some skeleton. Of two copies of one player and one skeleton id only the
// one with the highest `order` (the newest) is written (B2).
struct CopyTarget {
    std::uint8_t number = 0;
    std::uint64_t actor = 0;
    std::uint64_t order = 0;
};
// Calc thread, after OnCalcFrame: each target gets its player's fresh pose of its own skeleton id, once the track is
// whole (kCopyWholeMs). `targets`: every copy that may take a pose this frame (others are forgotten).
void WriteCopies(CoopPuppet::Guest& guest, const std::vector<CopyTarget>& targets, std::uint64_t now_ms);
// Whether player `number`'s track of `skeleton` drives its copy now (fresh in kFreshMs, whole): the copy then
// plays no AS command (the puppet's rule, Drives). By actor: the copy WriteCopies last chose (false for any other).
bool DrivesCopy(std::uint8_t number, std::uint32_t skeleton, std::uint64_t now_ms);
bool DrivesCopyActor(std::uint64_t actor, std::uint64_t now_ms);
bool CopyPoseOn();  // LICHII_COOP_COPY_POSE (default on)

// anim-sync P4 (design-anim-sync-p4-r3; Longshot's actors.md "Posing" found the same step): the write point. The calc
// thread's writes (OnCalcFrame's puppets, the holder real Player and held pieces, WriteCopies' copies) were made at the
// first SVC, before the actor's AS wrote its locals again and before the world matrices were built from them, so an
// AS-driven actor (a form copy, a real Player, a POSE_AS puppet) drew its own AS (probe-anim-p4: 'world follows ours
// 1/60'). With the world wrap (HOS_COOP_WRAP_POSE_WORLD: v3 patch 0082, v4 patches-v4 0033) those writes are only
// prepared: PublishPoses hands the frame's posed bones to the game threads as one immutable snapshot, and the wrap
// writes them into the skeleton's locals at the entry of its world build (ApplyAtWorldBuild), after its AS and before
// the matrices. Navi's pose (WriteNavi, row 316: proved at the first SVC) stays a direct write.
// Hookshot's world hello: whether this game has the wrap (false: the first-SVC writes as before, form copies none).
void SetWorldWrap(bool in);
bool AtWorldBuild();
// Calc thread, once a frame after the pose writes (Director::PoseFrame): the prepared writes published (none: empty).
void PublishPoses();
// Any game thread, the wrap's phase 0 (x0 = the skeleton object): the newest snapshot's bones for that skeleton written
// into its locals, only when its local array and bone count are still the ones the snapshot was prepared from (a
// skeleton address reused by another model gets nothing) and the snapshot is fresh (kSnapshotMaxMs). True: written.
bool ApplyAtWorldBuild(CoopPuppet::Guest& guest, std::uint64_t skeleton);
inline constexpr std::uint64_t kSnapshotMaxMs = 250;
// P4: another player's enemy form copy (SourceKind::form) takes their form's pose. LICHII_COOP_FORM_POSE=0 turns that
// part off (on by default; LICHII_COOP_COPY_POSE=0 turns every copy off).
bool FormPoseOn();
// design-boss-copies-0152 P5 (coop_boss_bones.h), calc thread. Any body's bones under kMaxBones, each whole (a move or
// size past the wire's range left out); nullopt: no skeleton.
std::optional<Pose> ReadBody(CoopPuppet::Guest& guest, std::uint64_t actor);
// `pose` prepared for `actor`'s next world builds (PublishPoses hands it over), mixed by `weight` (0 to 1) with what its
// own animation wrote there. False: another skeleton, none, or a game without the world build's wrap (a write at the
// first SVC would be drawn over).
bool StageBody(CoopPuppet::Guest& guest, std::uint64_t actor, const Pose& pose, std::uint8_t number, float weight);
// Tests only: snapshots retired and not yet freed (a reader was inside), and the published count.
std::size_t RetiredForTests();

// fix-v4-17-audit-risks (audit-v4-17-crash-risks finding 2): the snapshot hand-over of PublishPoses / ApplyAtWorldBuild.
// One shared reader count freed retired snapshots only at a publish that saw it at 0: with skeleton builds overlapping
// every publish it never did, and the retired list only grew. Here readers count themselves in one of two slots (the
// epoch's parity, re-checked after the count: a reader is counted in the slot of an epoch that was current after it
// counted itself and before it loaded the pointer). The publisher (one thread at a time: PublishPoses under the state's
// mutex) moves the snapshots replaced since the last flip into one batch, flips the epoch, and frees the batch once the
// old slot reads 0; new readers go to the other slot, so the old one only drains (a reader's few guest reads), and at
// most the batch being drained plus the snapshots replaced meanwhile are held. A second flip waits for the first
// batch: a reader that read an older epoch was counted before the previous flip, whose drain waited for it.
template <class T>
class SnapshotRcu {
public:
    struct Pin {
        const T* snap = nullptr;
        unsigned slot = 0;
    };
    // Any thread: the current snapshot, valid until Leave(pin).
    Pin Enter() {
        for (;;) {
            const std::uint32_t e = epoch_.load();
            readers_[e & 1u].fetch_add(1);
            if (epoch_.load() == e) return Pin{current_.load(), e & 1u};
            readers_[e & 1u].fetch_sub(1);
        }
    }
    void Leave(const Pin& pin) { readers_[pin.slot].fetch_sub(1); }
    // The fast path: nothing published (one relaxed load).
    bool Empty() const { return current_.load(std::memory_order_relaxed) == nullptr; }
    // Publisher only: 'next' (may be null) becomes current; on_old(const T&) runs on the replaced one (when there was
    // one) BEFORE it can be freed, and must not keep it: the Reclaim inside this call may free it at once (no reader
    // inside), else a later one does after the grace period. Nothing is returned, so no caller can hold a pointer
    // to a reclaimed snapshot (fix-v4-17-audit-risks round 2: PublishPoses tallied the returned old one after this
    // call had freed it, a use-after-free every frame while posing).
    template <class OnOld>
    void Publish(std::unique_ptr<const T> next, OnOld&& on_old) {
        const T* old = current_.exchange(next.release());
        if (old != nullptr) {
            waiting_.emplace_back(old);
            on_old(*old);
        }
        Reclaim();
    }
    void Publish(std::unique_ptr<const T> next) {
        Publish(std::move(next), [](const T&) {});
    }
    void Reclaim() {
        if (draining_ && readers_[drain_slot_].load() == 0) {
            batch_.clear();
            draining_ = false;
        }
        if (draining_ || waiting_.empty()) return;
        batch_ = std::move(waiting_);
        waiting_.clear();
        const std::uint32_t e = epoch_.load();
        drain_slot_ = e & 1u;
        epoch_.store(e + 1);
        draining_ = true;
        if (readers_[drain_slot_].load() == 0) {
            batch_.clear();
            draining_ = false;
        }
    }
    // Publisher only: replaced snapshots not freed yet.
    std::size_t Held() const { return waiting_.size() + batch_.size(); }
    // Tests / shutdown only (no reader inside): everything freed.
    void Reset() {
        delete current_.exchange(nullptr);
        waiting_.clear();
        batch_.clear();
        draining_ = false;
    }

private:
    std::atomic<const T*> current_{nullptr};
    std::atomic<std::uint32_t> epoch_{0};
    std::atomic<std::uint32_t> readers_[2] = {0, 0};
    std::vector<std::unique_ptr<const T>> waiting_, batch_;
    unsigned drain_slot_ = 0;
    bool draining_ = false;
};

}  // namespace CoopPose
