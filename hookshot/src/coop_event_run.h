// design-pause-run-v2 phase 1 (0.13.2): an event stops only its own cast. In a session with the host's "World runs in
// menus" in force (CoopPauseWorldMode::InForce), the game's non-member pause is not applied: when the event system asks
// to pause an actor that is not in the event, the module answers "not paused" and the actor keeps running. Everything
// else of the event (its members, the camera, the text, the hiding, the skip button) is the game's.
//
// The game's side (reports/pause-v2-p0.md, read from main build e0f3ccfaf50065ae):
// - f_800c6740 (actor, type) pauses one actor: sets bit (type + 10) of actor +0x30, queues it, calls its "on pause";
//   returns 0 when the bit is already held (nothing written). f_800c66a0 (actor, type) is its quick form (posts a
//   deferred request at +0x4ac, or falls into f_800c6740). Patch 0067 wraps both (wraps 43 / 44).
// - The event kind is type 0 (bit 10): the event manager's non-member walk f_80f66e20 calls 0x800c6740(actor, 0) at
//   0x80f67184 for every actor with no event in its event component; the event's own members' kind-0 pauses
//   (OneShotEventDeleteShowItem, ExecuteEventMemberCancelPauseOnEventMember's leave) are members' and pass.
// - The un-pause f_80412e10 (actor, mask) returns at once when the bit is clear: a refused actor's release is a no-op.
// - No kind-0 caller reads the result: "0, nothing written" is safe for every one of them.
//
// Pure parts (unit tested in tests/hookshot/event_run_test.cpp); the wrap body is coop_event_run_module.cpp.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <utility>

namespace CoopEventRun {

namespace addr {
inline constexpr std::uint64_t kPause = 0xa6740;       // main+: f_800c6740 (actor, type), patch 0067 wrap 43
inline constexpr std::uint64_t kPauseQuick = 0xa66a0;  // main+: f_800c66a0 (actor, type), patch 0067 wrap 44
// The member test f_80f66e20 itself makes (0x80f66fec-0x80f67010, 0x80f6714c-0x80f67320) and f_80ac80e0 too:
// components = [actor + 0x270]; event component = [components + 0x88]; its table = [event component + 0x18];
// a member when any of the table's four event slots (+0x10 / +0x48 / +0x80 / +0xb8) is set.
inline constexpr std::uint64_t kComponents = 0x270;
inline constexpr std::uint64_t kEventComponent = 0x88;
inline constexpr std::uint64_t kEventTable = 0x18;
inline constexpr std::uint64_t kEventSlots[4] = {0x10, 0x48, 0x80, 0xb8};
// main+: the return address of the hide-thoroughly pause (f_80badf90's bl 0x83ad17d0 at 0x80bae064; the thunk ends in
// `b 0x800c6740`, so the wrap's x30 is 0x80bae068). Kind 4 is refused ONLY from here: seven callers pass a kind read
// from data (0x80b29c7c, 0x82ebcae0, 0x81149838, 0x802e8a20, 0x82dda294, 0x83af3d80, the AI OneShotRequestPauseOwn
// 0x8293e9a8; reports/review-pause-run-v2-p2.md note 1) and are not proven never to pass 4.
inline constexpr std::uint64_t kHideThoroughlySite = 0x80bae068 - 0x80020000;  // 0xb8e068
// The actor's name: a char* at actor +0x260 (lichii/hook/coop_drops.cpp kActorName, coop_dbno_body.h kActorNameText).
inline constexpr std::uint64_t kActorNameText = 0x260;
}  // namespace addr

// The pause kinds (bit kind + 10 of actor +0x30). Refused (for non-members, in force): 0 the event's non-member walk
// (f_80f66e20 -> 0x800c6740(actor, 0) at 0x80f67184) and 4, phase 2, the hide-thoroughly list: f_80badf90 (an event
// begin callback registered by f_80eed560 at 0x80eed5c0) pauses kind 4 on its component's actor list (+0x100, count
// +0xf8) through 0x83ad17d0 -> b 0x800c6740 (0x80bae064) only when the event's setting is 3 (0x80badfcc), and reads no
// result (0x80bae068 reads [sp+0x10]); its end callback f_80bade20 (0x80eed5f8) un-pauses mask 1 << 4 through
// 0x83ad17f0 -> f_80412e10 (0x80badef4): a no-op on a refused actor (bit clear, reports/pause-v2-p0.md section 3).
// The others stay the game's: 1 the actor manager's, 2 (0x800b9230), 3, 5 (f_802c9ca0 / f_802d57c0).
inline constexpr std::uint32_t kEventKind = 0;
inline constexpr std::uint32_t kHideThoroughlyKind = 4;

// site = the caller's return address as main+ (x30 - main base).
constexpr bool RefusedKind(std::uint32_t kind, std::uint64_t site) {
    return kind == kEventKind || (kind == kHideThoroughlyKind && site == addr::kHideThoroughlySite);
}

// design-pause-run-v2 phase 2 (cutscenes): what each NonEventMemberPauseType (setting +0x48, read by the event start
// f_80bacd20 at 0x80bacfe8-0x80bad00c) asks the pause function for. The hiding (0x80bad6f8 / 0x80bad6ec, the event's
// actor interface at +0x218) is not a pause kind and is left to the game: a refused actor keeps running, unseen.
// AllPauseAndAllHide's file holds value 2 (AllPauseAndObstacleHide), so it is that row.
enum class Setting : std::uint32_t { none = 0, all_pause = 1, obstacle_hide = 2, all_hide_thoroughly = 3 };
struct SettingKinds {
    Setting setting;
    bool walk;            // event +0x3b8 bit 17: the non-member walk pauses kind 0
    bool thoroughly;      // event +0x3b8 0x100000: the components' lists pause kind 4
    bool hides;           // the game's hiding (kept)
};
inline constexpr SettingKinds kSettingKinds[] = {
    {Setting::none, false, false, false},                 // 479 rows: the game's own "world runs" events
    {Setting::all_pause, true, false, false},             // talk, signs, shops, Navi, item get (phase 1)
    {Setting::obstacle_hide, true, false, true},          // TimelineEvent family / AllHideEvent / ObstacleHide* (phase 2)
    {Setting::all_hide_thoroughly, true, true, true},     // Dm_Ending_0000, Dm_Kokiri_0090, Dm_SageRoom_0027 (phase 2)
};

enum class Answer : std::uint8_t { apply, refuse };

// The one decision, in the design's order: not in force -> the game's pause; a kind the event run does not refuse ->
// the game's; a scene load in progress or a kept event -> the game's; a member of the event -> the game's; else
// refused ("not paused").
constexpr Answer EventRunPlan(bool in_force, std::uint32_t kind, std::uint64_t site, bool actor_is_member,
                              bool load_in_progress, bool kept) {
    if (!in_force || !RefusedKind(kind, site) || load_in_progress || kept || actor_is_member) return Answer::apply;
    return Answer::refuse;
}

using ReadFn = std::function<bool(std::uint64_t, void*, std::size_t)>;

// Owner8 minimap (fix-owner8-minimap-3): the game's system actors (romfs Pack/Actor/*SystemActor: UISystemActor,
// GameSystemActor, EventSystemActor, SoundSystemActor, PouchSystemActor, ChallengeSystemActor, TerrainSystemActor,
// SupplyItemResetSystemActor, DevelopEventSystemActor) have no body in the world: their kind-0 pause is how the game's
// systems follow an event (the HUD's minimap waits at alpha 0 for the event's end and fades in at its un-pause:
// MapMenu_00's N_EventEndIn_00, anim EventEndIn, screen +0x348). A refused pause leaves the un-pause a no-op, so the
// minimap never faded in after a save's DefaultBootEvent (owner8 g1/g2: 10972 refusals, root N_MiniMap_00 alpha with
// parents 0 all session). They always keep the game's pause, as members do.
bool SystemActorName(std::string_view actor_name);
// The actor's name (addr::kActorNameText) into *name; false when it cannot be read.
bool ReadActorName(const ReadFn& read, std::uint64_t actor, std::string* name);
// test-owner-fix-revert-proof-0141: the wrap's (coop_event_run_module.cpp) owner8 minimap rule, moved here unchanged:
// the actor's name reads and is a system actor's (SystemActorName): it keeps the game's pause. `name` is set when read.
bool SystemActorAt(const ReadFn& read, std::uint64_t actor, std::string* name);

// Whether the actor is in an event (the game's own test, addr above). A read that fails = not known = a member (the
// game's pause applies: never refuse on a wrong read).
bool IsMember(const ReadFn& read, std::uint64_t actor);

// The kept-pause table (one source; reports/design-pause-run-v2-appendix.md A): the events whose world must stay
// stopped because a scene is being swapped or there is no session world (Game Over, Farore's Wind, the opening's load,
// the title, the credits). Matched EXACTLY on the event name of the request the game took (Hookshot's request wrap
// 3). An event that breaks un-paused in play gets one line there.
inline constexpr std::size_t kKeptCount = 24;
const std::array<std::string_view, kKeptCount>& KeptNames();
bool KeptName(std::string_view event_name);

// The kept latch (appendix B): a kept event keeps the game's pause for its own length: from its request being taken
// until it is no longer the taken one, i.e. another (not kept) request is taken, or the event it started has run
// (the game's event word seen on) and ended (the word off outside a scene load: the credits' and the title's own
// scene changes never end it). Fallback when no run is ever seen: the next scene load's end or kKeptNoRunMs, and
// the caller logs it once (FellBack). One caller (the module, under its lock); this is the pure rule.
inline constexpr std::uint64_t kKeptNoRunMs = 30000;
class KeptLatch {
public:
    void Request(std::string_view name, bool taken, std::uint64_t now_ms) {
        if (!taken) return;
        if (KeptName(name)) {
            on_ = true, since_ms_ = now_ms, run_seen_ = load_seen_ = fell_back_ = false;
            name_.assign(name);
        } else {
            on_ = false;  // (another request taken: the kept one is no longer the taken one)
        }
    }
    // Every frame / pause question: event_running = the game's event word (PlayerReading::event_running).
    bool Kept(bool event_running, bool load_in_progress, std::uint64_t now_ms) {
        if (!on_) return false;
        if (event_running) run_seen_ = true;
        if (load_in_progress) load_seen_ = true;
        if (run_seen_) {
            if (!event_running && !load_in_progress) on_ = false;
        } else if ((load_seen_ && !load_in_progress) || now_ms - since_ms_ >= kKeptNoRunMs) {
            on_ = false, fell_back_ = true;
        }
        return on_;
    }
    bool On() const { return on_; }
    // True once after a latch ended by the fallback (no run seen); its event's name for the log line.
    bool FellBack() { return std::exchange(fell_back_, false); }
    const std::string& Name() const { return name_; }

private:
    bool on_ = false;
    bool run_seen_ = false;
    bool load_seen_ = false;
    bool fell_back_ = false;
    std::uint64_t since_ms_ = 0;
    std::string name_;
};

// The module's side (coop_event_run_module.cpp; registered in coop_hookshot.cpp): Init with the HosCoopApi; the
// request wrap's taken requests (phase 1, the event's name); the pause wraps 43 / 44 (patch 0067, hos_coop_event_pause.h).
void Init(const void* api);
void NoteRequest(std::string_view event_name, bool taken);
void Frame();   // every frame, after CoopNativeUi::SetSceneLoading: samples the kept latch (its load-end fallback)
int Wrap(std::uint32_t id, int phase, std::uint64_t* x);

}  // namespace CoopEventRun
