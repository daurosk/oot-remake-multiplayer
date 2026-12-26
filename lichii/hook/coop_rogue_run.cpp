// SPDX-License-Identifier: GPL-3.0-or-later
//
// Trial of Courage, the run (coop_rogue_run.h; design-rogue-core 4.1, P1a).
#include "coop_rogue_run.h"

#include <algorithm>
#include <atomic>

#include "coop_rogue_level.h"

namespace CoopRogue {
namespace {

template <typename T>
void Put(std::vector<std::uint8_t>& b, T v) {
    for (std::size_t i = 0; i < sizeof(T); ++i) b.push_back(static_cast<std::uint8_t>(static_cast<std::uint64_t>(v) >> (8 * i)));
}

template <typename T>
T Get(std::span<const std::uint8_t> b, std::size_t& at) {
    std::uint64_t v = 0;
    for (std::size_t i = 0; i < sizeof(T); ++i) v |= static_cast<std::uint64_t>(b[at + i]) << (8 * i);
    at += sizeof(T);
    return static_cast<T>(v);
}

std::uint16_t Ms16(std::uint32_t ms) { return static_cast<std::uint16_t>(std::min<std::uint32_t>(ms, 0xffff)); }

}  // namespace

const char* StateName(RunState s) {
    switch (s) {
    case RunState::idle: return "idle";
    case RunState::gather: return "gather";
    case RunState::countdown: return "countdown";
    case RunState::waves: return "waves";
    case RunState::over: return "over";
    case RunState::result: return "result";
    case RunState::leaving: return "leaving";
    }
    return "?";
}

std::optional<std::uint8_t> ArenaId(std::string_view scene) {
    for (std::size_t i = 0; i < kArenas.size(); ++i)
        if (kArenas[i] == scene) return static_cast<std::uint8_t>(i);
    return std::nullopt;
}

std::string_view ArenaName(std::uint8_t id) { return id < kArenas.size() ? kArenas[id] : kArenas[0]; }

std::vector<std::uint8_t> PackRun(const RunInfo& r) {
    std::vector<std::uint8_t> b;
    if (r.state == RunState::idle) return b;
    b.reserve(kRunWireSize);
    Put<std::uint8_t>(b, kWireVersion);
    Put<std::uint8_t>(b, static_cast<std::uint8_t>(r.state));
    Put(b, r.arena);
    Put(b, r.flags);
    Put(b, r.run_id);
    Put(b, r.seed);
    Put(b, r.wave);
    Put(b, r.party_level);
    Put(b, r.xp);
    Put(b, r.xp_need);
    Put(b, r.kills);
    Put(b, r.elapsed_ms);
    Put(b, r.state_left_ms);
    Put(b, r.party_size);
    return b;
}

std::optional<RunInfo> UnpackRun(std::span<const std::uint8_t> b) {
    if (b.empty()) return RunInfo{};
    if (b.size() < kRunWireSize || b[0] == 0 || (b[0] == kWireVersion && b.size() != kRunWireSize)) return std::nullopt;
    if (b[1] >= kRunStates || b[1] == static_cast<std::uint8_t>(RunState::idle)) return std::nullopt;
    std::size_t at = 1;
    RunInfo r;
    r.state = static_cast<RunState>(Get<std::uint8_t>(b, at));
    r.arena = Get<std::uint8_t>(b, at);
    r.flags = Get<std::uint8_t>(b, at);
    r.run_id = Get<std::uint32_t>(b, at);
    r.seed = Get<std::uint64_t>(b, at);
    r.wave = Get<std::uint16_t>(b, at);
    r.party_level = Get<std::uint16_t>(b, at);
    r.xp = Get<std::uint32_t>(b, at);
    r.xp_need = Get<std::uint32_t>(b, at);
    r.kills = Get<std::uint32_t>(b, at);
    r.elapsed_ms = Get<std::uint32_t>(b, at);
    r.state_left_ms = Get<std::uint16_t>(b, at);
    r.party_size = Get<std::uint8_t>(b, at);
    return r;
}

std::vector<std::uint8_t> PackMe(const MeInfo& m) {
    std::vector<std::uint8_t> b;
    b.reserve(kMeWireSize);
    Put<std::uint8_t>(b, kMeVersion);
    Put<std::uint8_t>(b, static_cast<std::uint8_t>(m.phase));
    Put(b, m.kills);
    Put(b, m.downs);
    Put(b, m.revives);
    Put(b, m.out_run);   // (the old spare: older games write 0 there)
    Put(b, m.kit);       // (version 2; an older game reads the first 8 bytes of any newer version)
    return b;
}

std::optional<MeInfo> UnpackMe(std::span<const std::uint8_t> b) {
    if (b.empty() || b[0] == 0) return std::nullopt;
    if (b[0] == 1 ? b.size() != kMeWireSizeV1 : b.size() < kMeWireSize) return std::nullopt;
    if (b[1] >= kPhases) return std::nullopt;
    std::size_t at = 1;
    MeInfo m;
    m.version = b[0];
    m.phase = static_cast<Phase>(Get<std::uint8_t>(b, at));
    m.kills = Get<std::uint16_t>(b, at);
    m.downs = Get<std::uint8_t>(b, at);
    m.revives = Get<std::uint8_t>(b, at);
    m.out_run = Get<std::uint16_t>(b, at);
    if (m.version >= 2) m.kit = Get<std::uint8_t>(b, at);
    return m;
}

std::vector<std::uint8_t> PackSeats(std::span<const std::uint8_t> numbers) {
    std::vector<std::uint8_t> b;
    const std::size_t n = std::min(numbers.size(), kMostTrialSeats);
    b.push_back(static_cast<std::uint8_t>(n));
    b.insert(b.end(), numbers.begin(), numbers.begin() + static_cast<std::ptrdiff_t>(n));
    return b;
}

std::optional<std::vector<std::uint8_t>> UnpackSeats(std::span<const std::uint8_t> b) {
    if (b.empty() || b[0] > kMostTrialSeats || b.size() != 1u + b[0]) return std::nullopt;
    std::vector<std::uint8_t> out(b.begin() + 1, b.end());
    if (std::find(out.begin(), out.end(), std::uint8_t{0}) != out.end()) return std::nullopt;
    return out;
}

Party PlayerShare(const MeInfo& m, std::size_t seats) {
    const int n = 1 + static_cast<int>(std::min(seats, kMostTrialSeats));
    return Party{n, m.phase == Phase::in_arena ? n : 0};
}

bool SeatInArena(std::uint8_t number, const MeInfo& parent, std::span<const std::uint8_t> seats) {
    return number != 0 && parent.phase == Phase::in_arena &&
           std::find(seats.begin(), seats.end(), number) != seats.end();
}

// ---- Run ----

std::uint32_t Run::InState(std::uint64_t now) const {
    return now > state_at_ ? static_cast<std::uint32_t>(std::min<std::uint64_t>(now - state_at_, 0xffffffffu)) : 0;
}

RunInfo Run::Now(std::uint64_t now) const {
    RunInfo r = info_;
    const std::uint32_t in = InState(now);
    r.state_left_ms = Ms16(in >= left_ms_ ? 0 : left_ms_ - in);
    if (info_.state == RunState::waves && now > clock_at_) {
        const std::uint64_t on = now - clock_at_;
        const std::uint64_t e = static_cast<std::uint64_t>(info_.elapsed_ms) +
                                (owner_ ? on : std::min<std::uint64_t>(on, kMirrorAheadMs));
        r.elapsed_ms = static_cast<std::uint32_t>(std::min<std::uint64_t>(e, 0xffffffffu));
    }
    return r;
}

void Run::Enter(RunState s, std::uint64_t now) {
    if (info_.state == RunState::waves) info_.elapsed_ms = Now(now).elapsed_ms;   // the clock stops at waves' end
    info_.state = s;
    state_at_ = now;
    clock_at_ = now;
    left_ms_ = s == RunState::gather      ? kGatherMaxMs
               : s == RunState::countdown ? kCountdownMs
               : s == RunState::over      ? kOverMs
                                          : 0;
    info_.state_left_ms = Ms16(left_ms_);
    dirty_ = true;
}

bool Run::Start(std::uint64_t now, std::uint32_t run_id, std::uint64_t seed, std::uint8_t arena, std::uint8_t flags) {
    if (info_.state != RunState::idle) return false;
    info_ = RunInfo{};
    owner_ = true;
    info_.arena = arena;
    info_.flags = flags;
    info_.run_id = run_id;
    info_.seed = seed;
    info_.party_level = 1;
    Enter(RunState::gather, now);
    return true;
}

bool Run::Tick(std::uint64_t now, const Party& party) {
    if (!owner_) return false;
    switch (info_.state) {
    case RunState::gather:
        if (party.in_arena >= 1 && (party.in_arena >= party.players || InState(now) >= kGatherMaxMs)) {
            info_.party_size = static_cast<std::uint8_t>(std::clamp(party.in_arena, 1, 255));
            info_.xp_need = CoopRogueLevel::NeedFor(1, info_.party_size);   // (level 1's need, design-rogue-levelup 4.0)
            level_party_ = info_.party_size;
            Enter(RunState::countdown, now);
            return true;
        }
        return false;
    case RunState::countdown:
        if (InState(now) < kCountdownMs) return false;
        info_.wave = 1;
        info_.elapsed_ms = 0;
        Enter(RunState::waves, now);
        return true;
    case RunState::over:
        if (InState(now) < kOverMs) return false;
        Enter(RunState::result, now);
        return true;
    default:
        return false;
    }
}

bool Run::AllDown(std::uint64_t now) {
    if (!owner_ || info_.state != RunState::waves) return false;
    Enter(RunState::over, now);
    return true;
}

bool Run::SetWave(std::uint16_t wave) {
    if (!owner_ || info_.state != RunState::waves || wave <= info_.wave) return false;
    info_.wave = wave;
    dirty_ = true;
    return true;
}

bool Run::AddKill(std::uint32_t xp) {
    if (!owner_ || info_.state != RunState::waves) return false;
    ++info_.kills;
    (void)xp;   // (the experience: design-rogue-levelup's pool, Run::AddXp, which the module calls with the same xp)
    return true;
}

bool Run::SetParty(int in_arena) {
    if (!owner_ || info_.state != RunState::waves) return false;
    const auto n = static_cast<std::uint8_t>(std::clamp(in_arena, 1, 255));
    if (n == info_.party_size) return false;
    info_.party_size = n;
    return true;
}

int Run::LevelParty() const {
    if (level_party_ > 0) return level_party_;
    // (a mirror taken over: the count whose need is the run's xp_need; none matches: the arena's count now)
    const int level = std::max<int>(info_.party_level, 1);
    for (int p = 1; p <= CoopRogueLevel::kMaxParty; ++p)
        if (CoopRogueLevel::NeedFor(level, p) == info_.xp_need) return p;
    return std::max<int>(info_.party_size, 1);
}

int Run::AddXp(std::uint32_t points) {
    if (!owner_ || info_.state != RunState::waves || points == 0) return 0;
    CoopRogueLevel::Progress p;
    p.level = std::max<int>(info_.party_level, 1);
    p.xp_into = info_.xp;
    p.party = LevelParty();
    const int gained = CoopRogueLevel::AddXp(p, points, std::max<int>(info_.party_size, 1));
    info_.party_level = static_cast<std::uint16_t>(std::min(p.level, 0xffff));
    info_.xp = p.xp_into;
    level_party_ = p.party;
    info_.xp_need = CoopRogueLevel::NeedFor(p.level, p.party);
    if (gained > 0) dirty_ = true;
    return gained;
}

bool Run::Again(std::uint64_t now, std::uint32_t run_id, std::uint64_t seed) {
    if (!owner_ || info_.state != RunState::result) return false;
    const RunInfo was = info_;
    info_ = RunInfo{};
    info_.arena = was.arena;
    info_.flags = was.flags;
    info_.run_id = run_id;
    info_.seed = seed;
    info_.party_level = 1;
    Enter(RunState::gather, now);
    return true;
}

bool Run::Back(std::uint64_t now) {
    if (!owner_ || info_.state != RunState::result) return false;
    Enter(RunState::leaving, now);
    return true;
}

bool Run::End(std::uint64_t now) {
    if (info_.state == RunState::idle || info_.state == RunState::leaving) return false;
    Enter(RunState::leaving, now);
    return true;
}

bool Run::Home() {
    if (info_.state != RunState::leaving) return false;
    Cancel();
    return true;
}

void Run::Cancel() {
    const bool was_on = info_.state != RunState::idle;
    info_ = RunInfo{};
    owner_ = true;
    left_ms_ = 0;
    level_party_ = 0;
    orphaned_ = false;
    dirty_ = dirty_ || was_on;   // (the cleared value goes out once)
}

void Run::Mirror(const RunInfo& in, std::uint64_t now, std::uint64_t wall) {
    orphaned_ = false;
    if (in.state == RunState::idle) {
        info_ = RunInfo{};
        owner_ = true;
        left_ms_ = 0;
        dirty_ = false;
        return;
    }
    // trial-hud-look: read every frame, but sent on a change only in a countdown (SendDue): the same value again is the
    // one heard before, and its time left goes on from then. Stamped anew each time, it stood still on a guest.
    const bool heard_before = !owner_ && in.run_id == info_.run_id && in.state == info_.state &&
                              in.state_left_ms == info_.state_left_ms;
    // The clock in waves the same way: a value read again runs on, one that only came late does not step it back.
    const bool same_waves = !owner_ && in.run_id == info_.run_id && in.state == info_.state && in.state == RunState::waves;
    const bool clock_heard = same_waves && in.elapsed_ms == heard_elapsed_;
    const std::uint32_t base = info_.elapsed_ms;
    const std::uint32_t ours = Now(now).elapsed_ms;
    const bool late = same_waves && !clock_heard && ours > in.elapsed_ms && ours - in.elapsed_ms <= kMirrorLateMs;
    info_ = in;
    heard_elapsed_ = in.elapsed_ms;
    owner_ = false;
    level_party_ = 0;   // (the owner's; LevelParty finds it again after a TakeOver)
    if (!heard_before) {
        left_ms_ = in.state_left_ms;
        state_at_ = now;
    }
    if (clock_heard) {
        info_.elapsed_ms = base;   // (counted from clock_at_, as before)
    } else {
        if (late) info_.elapsed_ms = ours;
        clock_at_ = now;
    }
    heard_at_ = wall;
    dirty_ = false;
}

bool Run::TakeOver(std::uint64_t now) {
    if (owner_ || orphaned_ || info_.state == RunState::idle) return false;
    const RunInfo at = Now(now);
    const std::uint32_t in = InState(now);
    const std::uint32_t left = in >= left_ms_ ? 0 : left_ms_ - in;   // (the state's time left, as run on)
    info_ = at;
    // The owner's Tick counts from the state's start: that start put back so the time left stays.
    const std::uint32_t full = info_.state == RunState::gather      ? kGatherMaxMs
                               : info_.state == RunState::countdown ? kCountdownMs
                               : info_.state == RunState::over      ? kOverMs
                                                                    : 0;
    const std::uint32_t gone = full > left ? full - left : 0;
    state_at_ = now >= gone ? now - gone : 0;
    left_ms_ = full;
    clock_at_ = now;   // (elapsed_ms holds the clock as run on to now)
    owner_ = true;
    dirty_ = true;
    ever_sent_ = true;
    sent_at_ = 0;
    return true;
}

bool Run::HostCancelled(bool cleared) const {
    return cleared && !owner_ && !orphaned_ && info_.state != RunState::idle && info_.state != RunState::leaving;
}

bool Run::HostLost(std::uint64_t wall) const {
    return !owner_ && !orphaned_ && info_.state != RunState::idle && info_.state != RunState::leaving &&
           wall >= heard_at_ && wall - heard_at_ >= kNoHostMs;
}

bool Run::Orphan(std::uint64_t now, std::uint64_t wall) {
    if (owner_ || orphaned_) return false;
    switch (info_.state) {
    case RunState::countdown:
    case RunState::waves:
    case RunState::over: Enter(RunState::result, now); break;
    case RunState::result: break;
    default: return false;
    }
    orphaned_ = true;
    orphan_at_ = wall;
    dirty_ = false;   // (ours alone: nothing on the wire)
    return true;
}

bool Run::OrphanDone(std::uint64_t wall) const {
    return orphaned_ && wall >= orphan_at_ && wall - orphan_at_ >= kOrphanResultMs;
}

UnderHost OwnerUnderHost(bool owner, RunState state, bool connected, std::uint8_t host, std::uint8_t self,
                         const std::optional<RunInfo>& in, std::uint32_t our_id, std::uint64_t since_ms) {
    if (!owner || state == RunState::idle || state == RunState::leaving) return UnderHost::none;
    if (!connected || host == 0 || host == self) return UnderHost::none;   // (reconnecting, no host known, or ours)
    if (in && in->state != RunState::idle) return in->run_id == our_id ? UnderHost::follow : UnderHost::end;
    return since_ms >= kOtherHostMs ? UnderHost::end : UnderHost::wait;
}

void Run::Drop(std::uint64_t now) {
    if (info_.state == RunState::idle) return;
    owner_ = true;
    orphaned_ = false;
    info_ = Now(now);
    if (info_.state != RunState::leaving) Enter(RunState::leaving, now);
    ever_sent_ = false;   // (a guest's own end: nothing to clear on the wire)
    dirty_ = false;
}

bool Run::SendDue(std::uint64_t now) const {
    if (!owner_) return false;
    const std::uint64_t since = ever_sent_ ? (now >= sent_at_ ? now - sent_at_ : 0) : ~std::uint64_t{0};
    if (since < kSendGapMs) return false;
    if (dirty_) return info_.state != RunState::idle || ever_sent_;
    return info_.state == RunState::waves && since >= kSendEveryMs;
}

void Run::Sent(std::uint64_t now) {
    ever_sent_ = info_.state != RunState::idle;   // (after the cleared value: nothing more until the next run)
    sent_at_ = now;
    dirty_ = false;
}

namespace {
std::atomic<std::uint8_t> g_run_on{0};   // bit0 a run is on, bit1 it is a session's
}  // namespace

void SetRunOn(bool on, bool session) {
    g_run_on.store(static_cast<std::uint8_t>((on ? 1 : 0) | (on && session ? 2 : 0)), std::memory_order_relaxed);
}
bool RunOn() { return (g_run_on.load(std::memory_order_relaxed) & 1) != 0; }
bool RunInSession() { return (g_run_on.load(std::memory_order_relaxed) & 2) != 0; }

namespace {
std::atomic<bool> g_wave_start{false};
std::atomic<bool> g_revive_all{false};
std::atomic<bool> g_all_down{false};
std::atomic<bool> g_trip_safe{false};
std::atomic<bool> g_party_held{false};
}  // namespace

bool TripSafe(RunState s, TripStep step) {
    if (s == RunState::idle) return false;
    return s == RunState::result || s == RunState::leaving || step != TripStep::none;
}
void SetTripSafe(bool on) { g_trip_safe.store(on, std::memory_order_relaxed); }
bool TripSafe() { return g_trip_safe.load(std::memory_order_relaxed); }

void SignalWaveStart() { g_wave_start.store(true, std::memory_order_relaxed); }
bool TakeWaveStart() { return g_wave_start.exchange(false, std::memory_order_relaxed); }
void SetReviveAll(bool on) { g_revive_all.store(on, std::memory_order_relaxed); }
bool ReviveAll() { return g_revive_all.load(std::memory_order_relaxed); }
void SetPartyHeld(bool on) { g_party_held.store(on, std::memory_order_relaxed); }
bool PartyHeld() { return g_party_held.load(std::memory_order_relaxed); }
void NoteAllDown() { g_all_down.store(true, std::memory_order_relaxed); }
bool TakeAllDown() { return g_all_down.exchange(false, std::memory_order_relaxed); }

namespace {
std::atomic<bool> g_flags_local{false};
}  // namespace
void SetFlagsLocal(bool on) { g_flags_local.store(on, std::memory_order_relaxed); }
bool FlagsLocal() { return g_flags_local.load(std::memory_order_relaxed); }

InRun Interplay(Mode m, bool run_on, bool session) {
    if (!run_on) return InRun::unchanged;
    switch (m) {
    case Mode::difficulty: return InRun::ignored;
    case Mode::pvp: return InRun::off;
    case Mode::hv: case Mode::race: case Mode::teleport: case Mode::resync: return InRun::refused;
    case Mode::pause_world: return session ? InRun::forced_on : InRun::unchanged;
    case Mode::party_wait: return InRun::off;
    }
    return InRun::unchanged;
}

std::string StartProblem(const StartAsk& a) {
    if (a.run != RunState::idle) return "A run is on already.";
    if (!a.folder_switch) return "Not on this version.";
    if (a.session && !a.host) return "The host starts the run.";
    if (a.race) return "Not with Race on: one game mode at a time.";
    if (a.hv) return "Not with Heroes vs Villains on: one game mode at a time.";
    if (a.rando) return "Not with a randomizer seed: its shuffled items would change the kit.";
    if (!a.needs_update.empty()) {
        std::string line;
        for (const auto& n : a.needs_update) line += (line.empty() ? "" : ", ") + n;
        return line + (a.needs_update.size() == 1 ? " needs" : " need") + " the update.";
    }
    if (!a.file) return "Load or save a story file first.";
    if (a.event_fight) return "Not during an event or a boss fight.";
    if (a.field_arena && !a.field_reached) return "Hyrule Field arena: this story file has not reached Hyrule Field yet.";
    return {};
}

LeaveAsk LeaveGate(bool owner, bool leave, RunState state, TripAt at) {
    // (review-0144-gf: the wait for our save can be left at any time: nothing is mounted or written by us yet)
    if (at == TripAt::saving) return LeaveAsk::cancel_save;
    if (state == RunState::idle) return LeaveAsk::no_run;
    if (owner == leave) return LeaveAsk::not_yours;
    if (state == RunState::leaving) return LeaveAsk::already;
    // (mid-trip only where the trip can be left: the title waiting for Continue, or nothing under way)
    if (at == TripAt::busy) return LeaveAsk::wait;
    return LeaveAsk::go;
}

bool LeftRun(bool said_left, const MeInfo& now, std::uint32_t run_id) { return !said_left && OutOf(now, run_id); }

bool BackInRun(bool said_left, const MeInfo& now) { return said_left && now.phase == Phase::in_arena; }

bool RejoinOpen(const std::optional<RunInfo>& host, std::uint32_t done_run_id) {
    return host && done_run_id != 0 && host->run_id == done_run_id &&
           (host->state == RunState::gather || host->state == RunState::countdown || host->state == RunState::waves);
}

bool LateJoin(bool was_idle, RunState state, bool asked) {
    return was_idle && !asked && (state == RunState::countdown || state == RunState::waves || state == RunState::over ||
                                  state == RunState::result);
}

bool ArriveAt(std::uint16_t arrived_wave, std::uint16_t wave, RunState state) {
    if (state == RunState::gather || state == RunState::countdown) return true;
    return state == RunState::waves && wave > arrived_wave;
}

bool JoinedRun(bool seen_in, const MeInfo& now) { return !seen_in && now.phase == Phase::in_arena; }

bool LateLineDue(int said, std::uint16_t said_wave, const RunInfo& host) {
    if (said >= kLateLines || (host.state != RunState::countdown && host.state != RunState::waves)) return false;
    return said == 0 || (host.state == RunState::waves && host.wave != said_wave);
}

RunNews NewsOf(PlayerSeen& p, const MeInfo& now, std::uint32_t run_id, RunState state, bool first) {
    const bool gathering = state == RunState::gather || state == RunState::countdown;
    if (state == RunState::gather) p.part = true;
    if (LeftRun(p.left, now, run_id)) {
        p.left = true;
        return p.part ? RunNews::left : RunNews::none;
    }
    if (now.phase != Phase::in_arena) return RunNews::none;
    // (back: only one whose leaving was said; a late joiner's "out" was never news, so he joins)
    const bool back = p.part && BackInRun(p.left, now);
    const bool joined = JoinedRun(p.in, now) && !gathering && !first;
    p = PlayerSeen{true, true, false};
    return back ? RunNews::back : joined ? RunNews::joined : RunNews::none;
}

}  // namespace CoopRogue
