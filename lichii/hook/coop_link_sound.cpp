// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_link_sound.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <mutex>
#include <set>
#include <tuple>
#include <utility>

#include "coop/protocol/messages/player.hpp"
#include "coop_navi_state.h"  // fix-owner6-nayru: FindIndex, the xlink chain
#include "coop_ocarina_sound.h"  // design-ocarina-songs-heard: the songs' catch
#include "coop_puppet.h"
#include "coop_puppet_sound.h"  // fix-random-sfx-0144: the running list's walk (addr)
#include "coop_spawn.h"  // design-nayru-puppet: CastFieldStandIn (Din's Fire is never repeated nor carried)

namespace CoopLinkSound {

static_assert(kNameMax == coop::protocol::kMaxLinkSoundChars);
static_assert(CoopPuppetSound::block::kText + CoopPuppetSound::block::kTextCapacity == block::kHandle);
static_assert(kNameMax + 1 == CoopPuppetSound::block::kTextCapacity);
static_assert(block::kHandle + 8 * block::kHandleSlots <= CoopPuppet::block::kSize);
static_assert(block::kSoundAsset == CoopPuppetSound::block::kAsset);
static_assert(block::kSoundText == CoopPuppetSound::block::kText);
static_assert(block::kEffectAsset >= CoopPuppet::block::kDress + 0x100);  // after CoopCharColours::kCellBytes
static_assert(block::kEffectText == block::kEffectAsset + 8);
static_assert(block::kEffectText + kNameMax + 1 <= block::kEffectHandle);
static_assert(block::kEffectHandle + 8 * block::kHandleSlots == block::kEffectEnd);
static_assert(block::kPieceText == block::kPieceAsset + 8 && block::kPieceAsset == block::kEffectEnd);
static_assert(block::kPieceText + kNameMax + 1 <= block::kPieceHandle);
static_assert(block::kPieceHandle + 8 * block::kHandleSlots == block::kPieceEnd);
static_assert(block::kPieceEnd <= CoopPuppet::block::kSize);
static_assert(kPieces == coop::protocol::kLinkEffectPieces);
static_assert(kNaviPiece == coop::protocol::kLinkEffectNavi);
static_assert(block::kNaviAsset == CoopPuppet::block::kNativeLook + 0x10);  // CoopNativeLook::kCellBytes
static_assert(block::kNaviText == block::kNaviAsset + 8 && block::kNaviText + kNameMax + 1 <= block::kNaviHandle);
static_assert(block::kNaviHandle + 8 * block::kHandleSlots == block::kNaviEnd);
static_assert(block::kNaviEnd <= CoopPuppet::block::kSize);
static_assert(block::kEffectEnd <= CoopPuppet::block::kSize);
static_assert(block::kNaviRedText == block::kNaviEnd && block::kNaviRedRequest == block::kNaviRedText + 0x20);
static_assert(kNaviRedCommand.size() + 1 <= 0x20);
static_assert(block::kNaviRedEnd == block::kNaviRedRequest + 0x30 && block::kNaviRedEnd <= CoopPuppet::block::kSize);
static_assert(block::kNaviRedEnd <= CoopPuppet::block::kThirdLink);
static_assert(block::kNaviVoiceAsset == CoopPuppetSound::block::kLongEnd);  // build-sync-net-lanes-0144: after the long voices
static_assert(block::kNaviVoiceText == block::kNaviVoiceAsset + 8 && block::kNaviVoiceText + kNameMax + 1 <= block::kNaviVoiceHandle);
static_assert(block::kNaviVoiceHandle + 8 * block::kHandleSlots == block::kNaviVoiceEnd);
static_assert(block::kNaviVoiceEnd <= CoopPuppet::block::kSize);  // the third-game hold's cells (lift-model-b) follow her Navi's

namespace {

std::atomic<std::uint64_t> g_our_user{0};
std::atomic<std::uint64_t> g_our_effect_user{0};
std::atomic<std::uint64_t> g_our_effect_xlink{0};  // fix-puppet-link-effects-0144: its property names
std::array<std::atomic<std::uint64_t>, kPieces> g_our_piece_users{};
std::atomic<std::uint64_t> g_our_navi_user{0};
std::atomic<std::uint64_t> g_our_navi_sound_user{0};  // build-sync-net-lanes-0144 P3: her voice
std::atomic<bool> g_probe{false};

std::mutex& CaughtMutex() {
    static std::mutex m;
    return m;
}
std::vector<std::string>& Caught() {  // under CaughtMutex
    static std::vector<std::string> v;
    return v;
}
std::vector<std::string>& CaughtNavi() {  // under CaughtMutex: our Navi's voice names (build-sync-net-lanes-0144 P3)
    static std::vector<std::string> v;
    return v;
}
std::set<std::pair<std::uint64_t, std::string>>& ProbeSeen() {  // under CaughtMutex
    static std::set<std::pair<std::uint64_t, std::string>> s;
    return s;
}
std::vector<std::string>& ProbeLines() {  // under CaughtMutex
    static std::vector<std::string> v;
    return v;
}
// owner5b U5 (symptom 2, NOT proven: no log line said a Nayru's Love cast reached the sender): each effect key our
// Link's effects user (piece 0) or a held piece plays, named once, unsampled; and a held key's first repeat. The send
// lines are sampled (first 20, then every 200th), so a NayruLove start was never certain to show.
constexpr std::size_t kFirstSeenMax = 64;
std::set<std::pair<std::uint8_t, std::string>>& FirstSeen() {  // under CaughtMutex
    static std::set<std::pair<std::uint8_t, std::string>> seen;
    return seen;
}
std::set<std::string>& FirstRepeated() {  // under CaughtMutex
    static std::set<std::string> seen;
    return seen;
}
void NoteFirst(std::uint8_t piece, const std::string& name) {  // under CaughtMutex
    if (FirstSeen().size() >= kFirstSeenMax || !FirstSeen().emplace(piece, name).second) return;
    ProbeLines().push_back("coop: link effect: our Link's " +
                           (piece == 0 ? std::string("effects user")
                            : piece == kNaviPiece ? std::string("Navi")
                            : "held piece " + std::to_string(piece - 1)) +
                           " plays '" + name + "' (first time; owner5b U5)");
}

std::vector<EffectOut>& CaughtEffects() {  // under CaughtMutex
    static std::vector<EffectOut> v;
    return v;
}
EffectEnds& OurEnds(std::uint8_t piece = 0) {  // under CaughtMutex; piece 0 the Link's, slot + 1 a held piece's,
    static std::array<EffectEnds, kNaviPiece + 1> e;  // kNaviPiece our Navi's
    return e[piece <= kNaviPiece ? piece : 0];
}
inline constexpr std::size_t kProbePairsMax = 512;

std::uint64_t SteadyMs() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                          std::chrono::steady_clock::now().time_since_epoch())
                                          .count());
}

// The user's resource name ([[user + 0x58] + 0x10]: Player, Weapon_Sword_*, Item_*), for the probe; "" unknown.
std::string OwnerOf(std::uint64_t user, const Read& read) {
    std::uint64_t resource = 0;
    std::uint64_t text = 0;
    if (!read(user + addr::kUserResource, &resource, sizeof resource) || resource == 0 ||
        !read(resource + 0x10, &text, sizeof text) || text == 0) {
        return {};
    }
    std::string out;
    std::uint64_t at = text;
    while (out.size() < 48) {
        std::array<char, 8> step{};
        const std::size_t count = 8 - static_cast<std::size_t>(at % 8);  // never past a page end the text does not reach
        if (!read(at, step.data(), count)) {
            return out;
        }
        for (std::size_t i = 0; i < count; ++i) {
            if (step[i] == '\0') {
                return out;
            }
            out += (step[i] >= 0x20 && step[i] < 0x7f) ? step[i] : '?';
        }
        at += count;
    }
    return out;
}

std::uint64_t Pointer(CoopPuppet::Guest& guest, std::uint64_t address) {
    std::uint64_t v = 0;
    return address != 0 && guest.Read(address, &v, sizeof v) ? v : 0;
}

std::string Hex(std::uint64_t v) {
    static const char* digits = "0123456789abcdef";
    std::string out;
    do {
        out.insert(out.begin(), digits[v & 0xf]);
        v >>= 4;
    } while (v != 0);
    return "0x" + out;
}

void Drop(std::deque<std::uint64_t>& times, std::uint64_t now_ms) {
    while (!times.empty() && now_ms - times.front() >= 1000) {
        times.pop_front();
    }
}

// The emit call for player.name with its asset.
std::uint64_t HandleCell(const Player& player, std::uint64_t block, std::size_t slot) {
    return block + player.cells.handle + 8 * slot;
}

// The game's own handle kill on one started sound; its slot is free once it ran (Finish).
CoopPuppet::Call Kill(Player& player, std::uint64_t main_base, std::uint64_t block, std::size_t slot) {
    player.killing = slot;
    CoopPuppet::Call c;
    c.function = main_base + CoopPuppetSound::addr::kKill;
    c.x[0] = HandleCell(player, block, slot);
    player.pending = Player::Step::kill;
    return c;
}

// A started sound older than kLongestMs, if any.
std::optional<std::size_t> Expired(const Player& player, std::uint64_t now_ms) {
    for (std::size_t i = 0; i < player.started.size(); ++i) {
        const auto& s = player.started[i];
        if (!s.name.empty() && now_ms >= s.at_ms && now_ms - s.at_ms >= player.cells.longest_ms) {
            return i;
        }
    }
    return std::nullopt;
}

// Where `name` starts: the slot that still plays it (stopped first), else a free
// slot, else the oldest (stopped first). `kill` is set when the slot must be stopped.
std::size_t SlotFor(const Player& player, std::string_view name, bool& kill) {
    std::size_t free = player.started.size();
    std::size_t oldest = 0;
    for (std::size_t i = 0; i < player.started.size(); ++i) {
        const auto& s = player.started[i];
        if (s.name == name) {
            kill = true;
            return i;
        }
        if (s.name.empty()) {
            free = std::min(free, i);
        } else if (s.at_ms < player.started[oldest].at_ms || player.started[oldest].name.empty()) {
            oldest = i;
        }
    }
    kill = free == player.started.size();
    return kill ? oldest : free;
}

// owner5c U2 (symptom 1: Nayru's Love not on puppets): the Link effect Player's receiver outcomes, ungated, once per
// key and outcome on this Player (kReportedMax in all). Until now only "has no effect user" was said; a refused search
// or a start was said only with the debug switch, so a held key that never showed left no line at all.
// The key is the name and the whole outcome; only 'detail' (a value that differs each time, as the emit result) is
// left out of it (owner5c U2 review 1: each refusal reason is its own outcome).
void ReportEffect(Player& player, const std::string& who, const Say& say, std::string_view name,
                  std::string_view outcome, std::string_view detail = {}) {
    // fix-puppet-link-effects-0144: every effect Player (the Link's, held pieces', Navi's), not the sound one.
    if (std::string_view(player.cells.what) == "sound" || player.reported.size() >= kReportedMax) {
        return;
    }
    const std::string& label = player.who.empty() ? who : player.who;
    std::string key(name);
    key += '|';
    key += outcome;
    if (!player.reported.insert(std::move(key)).second) {
        return;
    }
    say("link " + std::string(player.cells.what) + ": '" + std::string(name) + "' of " + label + " " + std::string(outcome) + std::string(detail) +
        ", effect user " + Hex(player.user) + " '" + player.user_name + "' (owner5c U2; once per key)");
}
// Whether a name a search did not find on this user is looked for again now (kMissingRetryMs).
bool MissingDue(const Player& player, std::string_view name, std::uint64_t now_ms) {
    const auto it = player.missing_ms.find(name);
    // (a name marked missing with no time, as a test may, stays missing as before)
    return it != player.missing_ms.end() && (now_ms < it->second || now_ms - it->second >= kMissingRetryMs);
}

// design-fix-coop-sfx-dropout phase 1: the count line's counters (any thread: relaxed atomics) and the copy users.
namespace {
struct Counters {
    std::atomic<std::uint64_t> ours{0}, ours_steps{0}, copies{0}, copy_steps{0};
    std::atomic<std::uint64_t> relayed_started{0}, relayed_playing{0}, relayed_dropped{0};
    std::atomic<std::uint64_t> kept{0}, kept_sound{0};
};
Counters g_count;
// fix-puppet-link-effects-0144: the effect cells' counts (EffectCounts), any thread.
struct EffectCounters {
    std::atomic<std::uint64_t> started{0}, at_once{0}, never{0}, stale{0}, budget_waits{0};
    std::atomic<std::uint64_t> killed_by_end{0}, killed_age_sum{0}, killed_age_max{0}, killed_young{0};
};
EffectCounters g_effect;
std::optional<std::string> g_effect_line;  // the frame's thread only: the last window's line, not yet taken
std::mutex g_kept_event_mutex;  // tried only (the pause wrap never waits)
std::string g_kept_event;       // under g_kept_event_mutex
std::array<std::atomic<std::uint64_t>, kCopyUsersMax> g_copy_users{};
std::array<std::atomic<std::uint64_t>, kCopyUsersMax> g_copy_ms{};
std::atomic<bool> g_copy_any{false};   // some copy user listed now (the one read every emit makes)
std::atomic<bool> g_copy_seen{false};  // some copy user listed in this window
std::uint64_t g_window_ms = 0;         // the frame's thread only: the window's start, 0 none yet

bool CopyUser(std::uint64_t user) {
    for (const auto& u : g_copy_users) {
        if (u.load(std::memory_order_relaxed) == user) return true;
    }
    return false;
}

// Bodies here that play what another game relays: the sound cells only (not the effect / Navi / piece ones).
bool SoundCells(const Player& player) {
    return std::string_view(player.cells.what) == "sound";
}
}  // namespace

std::optional<CoopPuppet::Call> Emit(Player& player, CoopPuppet::Guest& guest, std::uint64_t main_base,
                                     std::uint64_t user, std::uint64_t block, std::uint64_t asset,
                                     std::size_t slot, std::uint64_t now_ms,
                                     const std::string& who, const Say& say, bool debug) {
    // The handle as the game's own node starts one: u8 0xff, u16 0xffff, u32 0.
    const std::array<std::uint8_t, 8> handle{0xff, 0, 0xff, 0xff, 0, 0, 0, 0};
    if (asset == 0 || !guest.Write(block + player.cells.asset, &asset, sizeof asset) ||
        !guest.Write(HandleCell(player, block, slot), handle.data(), handle.size())) {
        return std::nullopt;
    }
    player.started[slot] = {player.name, now_ms};
    if (SoundCells(player) && g_copy_any.load(std::memory_order_relaxed)) {
        g_count.relayed_started.fetch_add(1, std::memory_order_relaxed);  // design-fix-coop-sfx-dropout: R
    } else if (!SoundCells(player)) {
        g_effect.started.fetch_add(1, std::memory_order_relaxed);  // fix-puppet-link-effects-0144
    }
    CoopPuppet::Call c;
    c.function = main_base + addr::kEmit;
    c.x[0] = user;
    c.x[1] = block + player.cells.asset;
    c.x[2] = HandleCell(player, block, slot);
    c.x[3] = 0;
    player.pending = Player::Step::emit;
    if (debug) {
        say(who + " " + player.cells.what + " '" + player.name + "'");
    }
    return c;
}

std::atomic<bool> g_lens{false};   // our Lens of Truth (LensFromSound)

} // namespace

void SetOurUser(std::uint64_t user) {
    if (g_our_user.exchange(user, std::memory_order_relaxed) != user) {
        g_lens.store(false, std::memory_order_relaxed);
    }
}

std::optional<bool> LensFromSound(std::string_view name) {
    if (!name.starts_with("GlassTruth_")) return std::nullopt;
    if (name.find("_Off") != std::string_view::npos) return false;
    if (name.ends_with("_On")) return true;
    return std::nullopt;
}

bool LensOn() {
    return g_lens.load(std::memory_order_relaxed);
}

std::uint64_t OurUser() {
    return g_our_user.load(std::memory_order_relaxed);
}

void SetOurEffectUser(std::uint64_t user, std::uint64_t xlink) {
    g_our_effect_xlink.store(xlink, std::memory_order_relaxed);
    g_our_effect_user.store(user, std::memory_order_relaxed);
}

std::uint64_t OurEffectUser() {
    return g_our_effect_user.load(std::memory_order_relaxed);
}

void SetOurPieceEffectUsers(const std::array<std::uint64_t, kPieces>& users) {
    for (std::size_t s = 0; s < kPieces; ++s) {
        g_our_piece_users[s].store(users[s], std::memory_order_relaxed);
    }
}

namespace {
std::atomic<std::uint32_t> g_swings{0};
}  // namespace
std::uint32_t OurSwings() { return g_swings.load(std::memory_order_acquire); }

std::uint64_t OurPieceEffectUser(std::size_t slot) {
    return slot < kPieces ? g_our_piece_users[slot].load(std::memory_order_relaxed) : 0;
}

void SetOurNaviEffectUser(std::uint64_t user) {
    g_our_navi_user.store(user, std::memory_order_relaxed);
}

std::uint64_t OurNaviEffectUser() {
    return g_our_navi_user.load(std::memory_order_relaxed);
}

void SetOurNaviSoundUser(std::uint64_t user) {
    g_our_navi_sound_user.store(user, std::memory_order_relaxed);
}

std::uint64_t OurNaviSoundUser() {
    return g_our_navi_sound_user.load(std::memory_order_relaxed);
}

void EffectEnds::Started(std::string_view name, std::uint64_t now_ms) {
    if (const auto it = started_.find(name); it != started_.end()) {
        it->second = {now_ms, now_ms};  // started again (and sent): its end is counted from now
        return;
    }
    if (started_.size() >= kTrackedMax) {
        auto oldest = started_.begin();
        for (auto i = started_.begin(); i != started_.end(); ++i) {
            if (i->second.started_ms < oldest->second.started_ms) {
                oldest = i;
            }
        }
        started_.erase(oldest);  // its end is not sent: the receiver's kEffectLongestMs stops it
    }
    started_.emplace(std::string(name), Sent{now_ms, now_ms});
}

std::vector<std::string> EffectEnds::Check(std::string_view playing, std::uint64_t now_ms) {
    std::vector<std::string> out;
    for (auto i = started_.begin(); i != started_.end();) {
        if (now_ms >= i->second.started_ms && now_ms - i->second.started_ms >= kEndAfterMs &&
            !AlreadyPlaying(playing, i->first)) {
            out.push_back(i->first);
            i = started_.erase(i);
        } else {
            ++i;
        }
    }
    return out;
}

std::vector<std::string> EffectEnds::Refresh(std::string_view playing, std::uint64_t now_ms) {
    std::vector<std::string> out;
    for (auto& [name, sent] : started_) {
        if (now_ms >= sent.started_ms && now_ms - sent.started_ms >= kRefreshAfterMs && now_ms >= sent.sent_ms &&
            now_ms - sent.sent_ms >= kRefreshEveryMs && AlreadyPlaying(playing, name) &&
            CoopSpawn::CastFieldStandIn(name).empty()) {
            sent.sent_ms = now_ms;  // (started_ms kept: Check's end timing does not move)
            out.push_back(name);
        }
    }
    return out;
}

std::vector<EffectOut> TakeCaughtEffects() {
    std::lock_guard lock(CaughtMutex());
    return std::exchange(CaughtEffects(), {});
}

bool NoteOurCastField(std::string name, bool end) {
    if (!coop::protocol::valid_link_sound_name(name)) {
        return false;
    }
    std::lock_guard lock(CaughtMutex());
    if (CaughtEffects().size() >= kCaughtMax) {
        return false;
    }
    CaughtEffects().push_back(EffectOut{std::move(name), end, 0});
    return true;
}

void TrackOurEffects(std::string_view playing, std::uint64_t now_ms, std::uint8_t piece) {
    if (piece > kNaviPiece) {
        return;
    }
    std::lock_guard lock(CaughtMutex());
    for (auto& name : OurEnds(piece).Check(playing, now_ms)) {
        if (CaughtEffects().size() < kCaughtMax) {
            CaughtEffects().push_back(EffectOut{std::move(name), true, piece});
        }
    }
    if (piece != 0) {
        return;  // design-nayru-puppet: only our Link's own held keys (Nayru's Love, the spin charge) are repeated
    }
    for (auto& name : OurEnds(piece).Refresh(playing, now_ms)) {
        if (FirstRepeated().size() < kFirstSeenMax && FirstRepeated().insert(name).second) {
            ProbeLines().push_back("coop: link effect: held key '" + name +
                                   "' still played after 2 s: sent again every 2 s (design-nayru-puppet; first repeat)");
        }
        if (CaughtEffects().size() < kCaughtMax) {
            CaughtEffects().push_back(EffectOut{std::move(name), false, 0});  // the same start again (not Started)
        }
    }
}

namespace {
std::array<std::atomic<std::uint64_t>, kBodyUsersMax> g_body_users{};
std::array<std::atomic<std::uint64_t>, kBodyUsersMax> g_body_ms{};
// fix-puppet-voices-0152: 0: the body's own voice runs; else their voice is relayed and this is the block our starts on
// it use (1: no block yet, no cell is in it).
std::array<std::atomic<std::uint64_t>, kBodyUsersMax> g_body_voice{};
std::atomic<std::uint32_t> g_voice_relayed{0};  // bit n: player n's game sends their Link's sounds
std::atomic<std::uint64_t> g_voice_answered{0};
std::atomic<bool> g_body_any{false};  // some body user noted (the one read every emit makes)
std::atomic<std::uint64_t> g_boom_answered{0};
std::atomic<bool> g_boom_said{false};
std::array<std::atomic<std::uint64_t>, kBodyUsersMax> g_fall_users{};  // fix-boom-sound-again-0144: parked copies
std::array<std::atomic<std::uint64_t>, kBodyUsersMax> g_fall_ms{};     // ... and when each was last parked / put back
std::atomic<std::uint64_t> g_fall_answered{0};
std::atomic<bool> g_fall_said{false};
std::atomic<bool> g_carry_boom_said{false};
std::mutex g_body_mutex;  // NoteBodyUser's slot pick (the readers only load)
std::set<std::string, std::less<>>& BodyNamesSaid() {  // under CaughtMutex: the body emits' names said so far
    static std::set<std::string, std::less<>> said;
    return said;
}
std::set<std::string, std::less<>>& VoicesSaid() {  // under CaughtMutex: the answered voice keys said so far
    static std::set<std::string, std::less<>> said;
    return said;
}

// The body's cell, noted now. Under g_body_mutex.
std::size_t NoteBodyCell(std::uint64_t user, std::uint64_t now_ms) {
    std::size_t pick = kBodyUsersMax;
    std::uint64_t oldest = ~std::uint64_t{0};
    for (std::size_t i = 0; i < kBodyUsersMax; ++i) {
        const std::uint64_t u = g_body_users[i].load(std::memory_order_relaxed);
        const std::uint64_t at = g_body_ms[i].load(std::memory_order_relaxed);
        if (u == user) {
            pick = i;
            break;
        }
        const std::uint64_t age_at = u == 0 ? 0 : at;  // a free cell first, else the oldest
        if (age_at < oldest) {
            oldest = age_at;
            pick = i;
        }
    }
    if (g_body_users[pick].load(std::memory_order_relaxed) != user) {
        g_body_voice[pick].store(0, std::memory_order_relaxed);  // another body's cell: its own voice until noted
    }
    g_body_ms[pick].store(now_ms, std::memory_order_relaxed);
    g_body_users[pick].store(user, std::memory_order_relaxed);
    g_body_any.store(true, std::memory_order_release);
    return pick;
}
}  // namespace

void NoteBodyUser(std::uint64_t user, std::uint64_t now_ms) {
    if (user == 0) return;
    std::lock_guard lock(g_body_mutex);
    NoteBodyCell(user, now_ms);
}

bool VoiceKey(std::string_view name) {
    if (std::find(kVoiceNames.begin(), kVoiceNames.end(), name) != kVoiceNames.end()) return true;
    const auto digit = [](char c) { return c >= '0' && c <= '9'; };
    if (name.empty() || !digit(name.back())) return false;
    while (!name.empty() && digit(name.back())) {  // "Wait_31_00" -> "Wait"
        while (!name.empty() && digit(name.back())) name.remove_suffix(1);
        if (!name.empty() && name.back() == '_') name.remove_suffix(1);
    }
    return std::find(kVoiceStems.begin(), kVoiceStems.end(), name) != kVoiceStems.end();
}

void NoteVoiceRelayed(std::uint8_t player) {
    if (player == 0 || player >= 32) return;
    const std::uint32_t bit = std::uint32_t{1} << player;
    if ((g_voice_relayed.load(std::memory_order_relaxed) & bit) == 0) {
        g_voice_relayed.fetch_or(bit, std::memory_order_relaxed);
    }
}

bool VoiceRelayed(std::uint8_t player) {
    return player != 0 && player < 32 &&
           (g_voice_relayed.load(std::memory_order_relaxed) & (std::uint32_t{1} << player)) != 0;
}

void NoteBodyVoice(std::uint64_t user, bool relayed, std::uint64_t block, std::uint64_t now_ms) {
    if (user == 0) return;
    std::lock_guard lock(g_body_mutex);
    const std::size_t cell = NoteBodyCell(user, now_ms);
    g_body_voice[cell].store(!relayed ? 0 : block != 0 ? block : 1, std::memory_order_relaxed);
}

std::uint64_t VoiceEmitsAnswered() {
    return g_voice_answered.load(std::memory_order_relaxed);
}

void NoteParkFall(std::uint64_t user, std::uint64_t now_ms) {
    if (user == 0) return;
    NoteBodyUser(user, now_ms);
    std::lock_guard lock(g_body_mutex);
    std::size_t pick = kBodyUsersMax;
    std::uint64_t oldest = ~std::uint64_t{0};
    for (std::size_t i = 0; i < kBodyUsersMax; ++i) {
        const std::uint64_t u = g_fall_users[i].load(std::memory_order_relaxed);
        const std::uint64_t at = g_fall_ms[i].load(std::memory_order_relaxed);
        if (u == user) {
            pick = i;
            break;
        }
        const std::uint64_t age_at = u == 0 ? 0 : at;
        if (age_at < oldest) {
            oldest = age_at;
            pick = i;
        }
    }
    g_fall_ms[pick].store(now_ms, std::memory_order_relaxed);
    g_fall_users[pick].store(user, std::memory_order_relaxed);
}

namespace {
bool ParkFalling(std::uint64_t user, std::uint64_t now_ms) {
    for (std::size_t i = 0; i < kBodyUsersMax; ++i) {
        if (g_fall_users[i].load(std::memory_order_relaxed) != user) continue;
        const std::uint64_t at = g_fall_ms[i].load(std::memory_order_relaxed);
        return now_ms < at || now_ms - at <= kParkFallMs;
    }
    return false;
}
}  // namespace

std::uint64_t ParkFallsAnswered() {
    return g_fall_answered.load(std::memory_order_relaxed);
}

bool AnswerBoomEmit(std::uint64_t user, std::uint64_t asset_cell, const Read& read, std::uint64_t now_ms,
                    bool our_carry) {
    if (our_carry && user != 0 && user == OurUser()) {
        if (!BoomKey(NameAt(asset_cell, read))) return false;
        g_boom_answered.fetch_add(1, std::memory_order_relaxed);
        if (!g_carry_boom_said.exchange(true, std::memory_order_relaxed)) {
            std::lock_guard lock(CaughtMutex());
            ProbeLines().push_back("coop: link sound: the boom key on our Link in a co-op lift answered, not played "
                                   "(fix-boom-sound-again-0144; first time)");
        }
        return true;
    }
    if (user == 0 || !g_body_any.load(std::memory_order_acquire) || user == OurUser()) {
        return false;  // nearly every call (Solo and co-op idle: always): one load
    }
    bool body = false;
    std::uint64_t voice = 0;
    for (std::size_t i = 0; i < kBodyUsersMax && !body; ++i) {
        if (g_body_users[i].load(std::memory_order_relaxed) != user) continue;
        const std::uint64_t at = g_body_ms[i].load(std::memory_order_relaxed);
        body = now_ms < at || now_ms - at < kBodyUserStaleMs;
        voice = g_body_voice[i].load(std::memory_order_relaxed);
    }
    if (!body) {
        return false;
    }
    const std::string name = NameAt(asset_cell, read);
    // fix-puppet-voices-0152: a relayed start of ours (its asset cell is in the body's block) is not the body's own.
    const bool ours = voice > 1 && asset_cell >= voice && asset_cell - voice < CoopPuppet::block::kSize;
    if (!ours) {
        // review-0144-ku: each name another player's body emits on its own, said once (kBodyNamesSaidMax), so the
        // owner's log names every key a body still sounds by itself (the one list, kBoomKeys, to extend if needed).
        std::lock_guard lock(CaughtMutex());
        auto& said = BodyNamesSaid();
        if (!name.empty() && said.size() < kBodyNamesSaidMax && said.insert(name).second) {
            ProbeLines().push_back("coop: link sound: another player's body emitted '" + name +
                                   "' on its own (first time; " + std::to_string(said.size()) +
                                   " names so far; fix-throw-boom-sound-0144)");
        }
    }
    if (ParkFallKey(name) && ParkFalling(user, now_ms)) {
        // fix-boom-sound-again-0144: the landing of a copy just put back from its park, not their player's fall.
        g_fall_answered.fetch_add(1, std::memory_order_relaxed);
        if (!g_fall_said.exchange(true, std::memory_order_relaxed)) {
            std::lock_guard lock(CaughtMutex());
            ProbeLines().push_back("coop: link sound: '" + name + "' of a real Player copy put back from its park on " +
                                   "body user " + Hex(user) + " answered, not played (fix-boom-sound-again-0144; " +
                                   "first time)");
        }
        return true;
    }
    if (voice != 0 && !ours && VoiceKey(name)) {
        // Their own game sends their Link's voice: the relayed clip is the one heard.
        g_voice_answered.fetch_add(1, std::memory_order_relaxed);
        std::lock_guard lock(CaughtMutex());
        auto& said = VoicesSaid();
        if (said.size() < kBodyNamesSaidMax && said.insert(name).second) {
            ProbeLines().push_back("coop: link sound: another player's body's own voice '" + name +
                                   "' answered, not played: their game sends their voice (first time; " +
                                   std::to_string(said.size()) + " names so far; fix-puppet-voices-0152)");
        }
        return true;
    }
    if (!BoomKey(name)) {
        return false;
    }
    g_boom_answered.fetch_add(1, std::memory_order_relaxed);
    if (!g_boom_said.exchange(true, std::memory_order_relaxed)) {
        std::lock_guard lock(CaughtMutex());
        ProbeLines().push_back("coop: link sound: the boom key '" + name + "' on body user " + Hex(user) +
                               " answered, not played (fix-throw-boom-sound-0144; first time)");
    }
    return true;
}

std::uint64_t BoomEmitsAnswered() {
    return g_boom_answered.load(std::memory_order_relaxed);
}

void ResetBodyUsers() {
    std::lock_guard lock(g_body_mutex);
    for (std::size_t i = 0; i < kBodyUsersMax; ++i) {
        g_body_users[i].store(0, std::memory_order_relaxed);
        g_body_ms[i].store(0, std::memory_order_relaxed);
        g_body_voice[i].store(0, std::memory_order_relaxed);
    }
    g_voice_relayed.store(0, std::memory_order_relaxed);
    g_voice_answered.store(0, std::memory_order_relaxed);
    g_body_any.store(false, std::memory_order_relaxed);
    g_boom_answered.store(0, std::memory_order_relaxed);
    g_boom_said.store(false, std::memory_order_relaxed);
    for (std::size_t i = 0; i < kBodyUsersMax; ++i) {
        g_fall_users[i].store(0, std::memory_order_relaxed);
        g_fall_ms[i].store(0, std::memory_order_relaxed);
    }
    g_fall_answered.store(0, std::memory_order_relaxed);
    g_fall_said.store(false, std::memory_order_relaxed);
    g_carry_boom_said.store(false, std::memory_order_relaxed);
    std::lock_guard said_lock(CaughtMutex());
    BodyNamesSaid().clear();
    VoicesSaid().clear();
}

bool OwnOnly(std::string_view name) {
    static constexpr std::array<std::string_view, 9> kOwn{
        "HeartAlert",        "HeartRecover",     "HeartReduce",
        "GlassTruth_On",     "GlassTruth_Off",   "GlassTruth_MP_On",
        "GlassTruth_MP_Off", "GlassTruth_MP_Off_Equip", "GlassTruth_MP_Off_UnEquip"};
    return std::find(kOwn.begin(), kOwn.end(), name) != kOwn.end();
}

std::string NameAt(std::uint64_t asset_cell, const Read& read) {
    std::uint64_t asset = 0;
    std::uint64_t text = 0;
    if (asset_cell == 0 || !read(asset_cell, &asset, sizeof asset) || asset == 0 ||
        !read(asset, &text, sizeof text) || text == 0) {
        return {};
    }
    // Up to each 8-byte boundary at a time, so no read passes a page end the
    // name itself does not reach: a short name at the end of a mapped page is read.
    std::string name;
    std::uint64_t at = text;
    while (name.size() <= kNameMax) {
        std::array<char, 8> step{};
        const std::size_t count = 8 - static_cast<std::size_t>(at % 8);
        if (!read(at, step.data(), count)) {
            return {};
        }
        for (std::size_t i = 0; i < count; ++i) {
            if (step[i] == '\0') {
                return coop::protocol::valid_link_sound_name(name) ? name : std::string();
            }
            name += step[i];
        }
        at += count;
    }
    return {};  // longer than the protocol takes
}

namespace {
// fix-random-sfx-0144: phase 0 -> phase 1 of one emit on this thread (nested emits stack, matched by depth).
struct PendingEmit {
    int depth = 0;
    std::uint64_t user = 0;
    std::uint64_t asset = 0;
    std::string name;
    std::vector<std::uint64_t> before;  // the events of the asset our user ran before the game's emit
    bool navi = false;                  // our Navi's voice (CaughtNavi), not our Link's sound
};
thread_local std::vector<PendingEmit> t_pending;
thread_local int t_depth = 0;
std::atomic<bool> g_check_on{false};     // a phase 1 was seen: names wait for it
std::atomic<bool> g_check_aside{false};  // kEmitCheckProof checked, none made: every name goes as before
EmitCheck& CheckCounts() {  // under CaughtMutex
    static EmitCheck c;
    return c;
}
std::set<std::string>& UnheardSaid() {  // under CaughtMutex
    static std::set<std::string> s;
    return s;
}

// The events in user's running list (CoopPuppetSound::Events' walk, with a plain Read) whose asset is `asset`.
std::vector<std::uint64_t> EventsOf(std::uint64_t user, std::uint64_t asset, const Read& read) {
    namespace sa = CoopPuppetSound::addr;
    std::vector<std::uint64_t> out;
    std::int32_t offset = 0;
    std::uint64_t link = 0;
    if (user == 0 || asset == 0 || !read(user + sa::kUserLinkOffset, &offset, sizeof offset) ||
        !read(user + sa::kUserFirstLink, &link, sizeof link)) {
        return out;
    }
    const std::uint64_t head = user + sa::kUserEvents;
    for (int i = 0; link != 0 && link != head && i < kEmitCheckWalk; ++i) {
        const std::uint64_t event = link - static_cast<std::uint64_t>(static_cast<std::int64_t>(offset));
        std::uint64_t a = 0;
        if (read(event + sa::kEventAsset, &a, sizeof a) && a == asset) {
            out.push_back(event);
        }
        if (!read(link + sa::kLinkNext, &link, sizeof link)) {
            break;
        }
    }
    return out;
}
}  // namespace

// fix-puppet-link-effects-0144: our Link's property values (OnEmit) and the readers.
namespace {
std::mutex& OurPropsMutex() {
    static std::mutex m;
    return m;
}
std::map<std::string, PropSnapshot, std::less<>>& OurPropsMap() {  // under OurPropsMutex
    static std::map<std::string, PropSnapshot, std::less<>> m;
    return m;
}
struct NamesCache {  // under OurPropsMutex: our xlink's names, read once per xlink
    std::uint64_t xlink = 0;
    std::vector<std::string> names;
};
NamesCache& OurNames() {
    static NamesCache c;
    return c;
}
std::vector<std::string> PropNames(const std::function<bool(std::uint64_t, void*, std::size_t)>& read,
                                   std::uint64_t xlink) {
    namespace na = CoopNaviState::addr;
    std::vector<std::string> out;
    const auto scan = [&](std::uint64_t table, std::uint64_t count_at, std::uint64_t entries_at) {
        std::int32_t count = 0;
        std::uint64_t entries = 0;
        if (table == 0 || !read(table + count_at, &count, sizeof count) || count <= 0 ||
            !read(table + entries_at, &entries, sizeof entries) || entries == 0) {
            return;
        }
        for (std::int32_t i = 0; i < count && out.size() < kPropsMax; ++i) {
            std::uint64_t entry = 0, chars = 0;
            std::int32_t size = 0;
            std::array<char, 64> text{};
            if (read(entries + 8u * static_cast<std::uint64_t>(i), &entry, sizeof entry) && entry != 0 &&
                read(entry + na::kEntryName, &chars, sizeof chars) && chars != 0 &&
                read(entry + na::kEntrySize, &size, sizeof size) && size > 0) {
                read(chars, text.data(), std::min<std::size_t>(static_cast<std::size_t>(size), text.size() - 1));
            }
            out.emplace_back(text.data());  // (unreadable: "", so the indices stay the game's)
        }
    };
    std::uint64_t first = 0, second = 0;
    if (xlink == 0 || !read(xlink + na::kNames, &first, sizeof first)) return out;
    scan(first, na::kNamesCount, na::kNamesEntries);
    if (read(xlink + na::kNames2, &second, sizeof second)) scan(second, na::kNames2Count, na::kNames2Entries);
    return out;
}
std::vector<std::uint32_t> PropValues(const std::function<bool(std::uint64_t, void*, std::size_t)>& read,
                                      std::uint64_t user, std::size_t count) {
    std::uint64_t values = 0;
    std::vector<std::uint32_t> out(count, 0);
    if (count == 0 || user == 0 || !read(user + addr::kUserFloats, &values, sizeof values) || values == 0 ||
        !read(values, out.data(), 4 * count)) {
        return {};
    }
    return out;
}
}  // namespace

void EmitBegin() {
    ++t_depth;
}

void OnEmitDone(const Read& read) {
    const int depth = t_depth;
    if (t_depth > 0) {
        --t_depth;  // (the first call can be a phase 1 without its phase 0)
    }
    g_check_on.store(true, std::memory_order_relaxed);
    if (t_pending.empty() || t_pending.back().depth != depth) {
        return;  // nearly every call: not a sound of our Link's
    }
    PendingEmit p = std::move(t_pending.back());
    t_pending.pop_back();
    const std::vector<std::uint64_t> after = EventsOf(p.user, p.asset, read);
    const bool made = std::any_of(after.begin(), after.end(), [&p](std::uint64_t e) {
        return std::find(p.before.begin(), p.before.end(), e) == p.before.end();
    });
    std::lock_guard lock(CaughtMutex());
    auto& c = CheckCounts();
    ++c.checked;
    ++(made ? c.made : c.unmade);
    if (!made && c.made == 0 && c.checked >= kEmitCheckProof &&
        !g_check_aside.exchange(true, std::memory_order_relaxed)) {
        ProbeLines().push_back("coop: link sound: the emit check stepped aside (" + std::to_string(c.checked) +
                               " of our Link's sounds checked, none seen in its running list): every one is sent "
                               "as before (fix-random-sfx-0144)");
    }
    if (!made && !g_check_aside.load(std::memory_order_relaxed)) {
        if (UnheardSaid().size() < kUnheardSaidMax && UnheardSaid().insert(p.name).second) {
            ProbeLines().push_back("coop: link sound '" + p.name +
                                   "' not sent: the game's emit made no sound on our Link (first time; " +
                                   std::to_string(c.unmade) + " of " + std::to_string(c.checked) +
                                   " checked so far; fix-random-sfx-0144)");
        }
        return;
    }
    auto& list = p.navi ? CaughtNavi() : Caught();
    if (list.size() < kCaughtMax) {
        list.push_back(std::move(p.name));
    }
}

EmitCheck EmitCheckNow() {
    std::lock_guard lock(CaughtMutex());
    EmitCheck c = CheckCounts();
    c.on = g_check_on.load(std::memory_order_relaxed);
    c.aside = g_check_aside.load(std::memory_order_relaxed);
    return c;
}

void ResetEmitCheck() {
    std::lock_guard lock(CaughtMutex());
    CheckCounts() = {};
    UnheardSaid().clear();
    CaughtNavi().clear();
    g_check_on.store(false, std::memory_order_relaxed);
    g_check_aside.store(false, std::memory_order_relaxed);
    t_pending.clear();
    t_depth = 0;
}

bool OnEmit(std::uint64_t user, std::uint64_t asset_cell, const Read& read) {
    const std::uint64_t ours = OurUser();
    const std::uint64_t our_effects = OurEffectUser();
    const bool probe = g_probe.load(std::memory_order_relaxed);
    std::uint8_t piece = 0;  // slot + 1 when `user` is a held piece's ELink user
    if (user != 0 && user != ours && user != our_effects) {
        for (std::size_t s = 0; s < kPieces; ++s) {
            if (OurPieceEffectUser(s) == user) {
                piece = static_cast<std::uint8_t>(s + 1);
                break;
            }
        }
        if (piece == 0 && OurNaviEffectUser() == user) {
            piece = kNaviPiece;  // row 316: our own Navi's (her lock-on, talk)
        }
    }
    // design-ocarina-songs-heard: while our Link's Ocarina session is open (one atomic read when it is not), every
    // emit's name is looked at: a listed one on the game's own cell (not a puppet block's replay) goes out as
    // OCARINA_SOUND (CoopOcarinaSound::Caught). The game's Ocarina user is not our Link's, so before the return below.
    if (user != 0 && CoopOcarinaSound::SessionOpen()) {
        if (const std::string heard = NameAt(asset_cell, read); !heard.empty()) {
            CoopOcarinaSound::Caught(heard, user, CoopPuppetSound::InBlock(asset_cell), SteadyMs());
        }
    }
    const bool counting = g_copy_any.load(std::memory_order_relaxed);  // design-fix-coop-sfx-dropout: a copy listed
    if (counting && user != 0 && user != ours && CopyUser(user)) {
        g_count.copies.fetch_add(1, std::memory_order_relaxed);  // a copy's own emit (its own action made it)
        if (StepName(NameAt(asset_cell, read))) g_count.copy_steps.fetch_add(1, std::memory_order_relaxed);
    }
    // build-sync-net-lanes-0144 P3: our own Navi's sound user (her voice), not one of our Link's.
    const bool navi_sound = user != 0 && user != ours && user != our_effects && piece == 0 && OurNaviSoundUser() == user;
    if (user == 0 || (!probe && user != ours && user != our_effects && piece == 0 && !navi_sound)) {
        return false;  // nearly every call: not our Link
    }
    if (InSwapBlock(asset_cell)) {
        return false;  // design-form-swap-effect-0143: our own swap effect is never sent (each game plays its own)
    }
    std::string name = NameAt(asset_cell, read);
    if (counting && user == ours) {
        g_count.ours.fetch_add(1, std::memory_order_relaxed);
        if (StepName(name)) g_count.ours_steps.fetch_add(1, std::memory_order_relaxed);
    }
    std::lock_guard lock(CaughtMutex());
    if (probe) {
        auto& seen = ProbeSeen();
        if (seen.size() < kProbePairsMax && seen.emplace(user, name).second) {
            const std::string owner = OwnerOf(user, read);
            ProbeLines().push_back("coop: sound probe: user " + Hex(user) +
                                   (user == ours ? " (our Link)" : user == our_effects ? " (our Link's effects)"
                                    : piece == kNaviPiece ? std::string(" (our Navi)")
                                    : navi_sound ? std::string(" (our Navi's voice)")
                                    : piece != 0 ? " (our Link's held piece " + std::to_string(piece - 1) + ")" : "") +
                                   (owner.empty() ? std::string() : " of '" + owner + "'") + " emits '" +
                                   (name.empty() ? std::string("?") : name) + "'");
        }
    }
    if (navi_sound) {
        // build-sync-net-lanes-0144 P3: her voice only (NaviVoice); with the emit check on, sent once phase 1 saw
        // the sound made on her user, as our Link's are.
        if (!NaviVoice(name) || CaughtNavi().size() >= kCaughtMax) {
            return false;
        }
        if (g_check_on.load(std::memory_order_relaxed) && !g_check_aside.load(std::memory_order_relaxed) &&
            t_pending.size() < 8) {
            std::uint64_t asset = 0;
            read(asset_cell, &asset, sizeof asset);
            t_pending.push_back(PendingEmit{t_depth, user, asset, std::move(name), EventsOf(user, asset, read), true});
            return true;
        }
        CaughtNavi().push_back(std::move(name));
        return true;
    }
    if ((user == our_effects || piece != 0) && user != ours) {
        // Our Link's effect (row 310), or one of a piece it holds (the sword trail): sent as LINK_EFFECT, and
        // watched for its end on that user.
        if (piece != 0 && piece != kNaviPiece && name == kSwingTrail) g_swings.fetch_add(1, std::memory_order_acq_rel);
        if (name.empty() || CaughtEffects().size() >= kCaughtMax) {
            return false;
        }
        NoteFirst(piece, name);
        OurEnds(piece).Started(name, SteadyMs());
        if (piece == 0 && PropKey(name)) {  // fix-puppet-link-effects-0144: our values, for the receiver's props line
            const std::uint64_t xlink = g_our_effect_xlink.load(std::memory_order_relaxed);
            PropSnapshot snap;
            {
                std::lock_guard names_lock(OurPropsMutex());
                if (OurNames().xlink != xlink) OurNames() = NamesCache{xlink, PropNames(read, xlink)};
                snap.names = OurNames().names;
            }
            snap.values = PropValues(read, user, snap.names.size());
            if (!snap.values.empty()) NoteOurProps(name, std::move(snap));
        }
        CaughtEffects().push_back(EffectOut{std::move(name), false, piece});
        return true;
    }
    if (user == ours) {
        if (const auto lens = LensFromSound(name)) {
            g_lens.store(*lens, std::memory_order_relaxed);
        }
    }
    if (user != ours || name.empty() || OwnOnly(name) || BoomKey(name)) {
        return false;  // OwnOnly: only this player hears it (row 163); BoomKey: never sent (fix-throw-boom-sound-0144)
    }
    auto& caught = Caught();
    if (caught.size() >= kCaughtMax) {
        return false;
    }
    if (g_check_on.load(std::memory_order_relaxed) && !g_check_aside.load(std::memory_order_relaxed) &&
        t_pending.size() < 8) {
        // fix-random-sfx-0144: sent at phase 1 only if this emit made an event of the asset on our user.
        std::uint64_t asset = 0;
        read(asset_cell, &asset, sizeof asset);
        t_pending.push_back(PendingEmit{t_depth, user, asset, std::move(name), EventsOf(user, asset, read)});
        return true;
    }
    caught.push_back(std::move(name));
    return true;
}

std::vector<std::string> TakeCaught() {
    std::lock_guard lock(CaughtMutex());
    return std::exchange(Caught(), {});
}

std::vector<std::string> TakeCaughtNaviVoices() {
    std::lock_guard lock(CaughtMutex());
    return std::exchange(CaughtNavi(), {});
}

void SetProbe(bool on) {
    g_probe.store(on, std::memory_order_relaxed);
}

std::vector<std::string> TakeProbeLines() {
    std::lock_guard lock(CaughtMutex());
    return std::exchange(ProbeLines(), {});
}

// --- The sound count line (design-fix-coop-sfx-dropout phase 1) ---------------

bool StepName(std::string_view name) {
    return name.find("FootStep") != std::string_view::npos;
}

void NoteCopyUser(std::uint8_t number, std::uint64_t user, std::uint64_t now_ms) {
    if (number == 0 || number > kCopyUsersMax) return;
    g_copy_ms[number - 1].store(now_ms, std::memory_order_relaxed);  // (before the user: the stale test reads both)
    g_copy_users[number - 1].store(user, std::memory_order_relaxed);
    if (user != 0) {
        g_copy_any.store(true, std::memory_order_relaxed);
        g_copy_seen.store(true, std::memory_order_relaxed);
    }
}

bool CopyListed() {
    return g_copy_any.load(std::memory_order_relaxed);
}

void NoteSystemPauseKept(std::string_view actor, std::string_view event) {
    if (!g_copy_any.load(std::memory_order_relaxed)) return;
    g_count.kept.fetch_add(1, std::memory_order_relaxed);
    if (actor == "SoundSystemActor") g_count.kept_sound.fetch_add(1, std::memory_order_relaxed);
    if (event.empty()) return;
    if (std::unique_lock lock(g_kept_event_mutex, std::try_to_lock); lock.owns_lock()) g_kept_event.assign(event);
}

std::string SoundCountLine(const SoundCounts& c) {
    std::string line = "coop: sound count " + std::to_string(kSoundCountEveryMs / 1000) + " s: ours " +
                       std::to_string(c.ours) + " emits (steps " + std::to_string(c.ours_steps) + "), copies' own " +
                       std::to_string(c.copies) + " (steps " + std::to_string(c.copy_steps) + "), relayed started " +
                       std::to_string(c.relayed_started) + " / still playing " + std::to_string(c.relayed_playing) +
                       " / dropped " + std::to_string(c.relayed_dropped) + "; ";
    if (c.world_runs) {
        line += "system-actor pauses kept " + std::to_string(c.kept) + " (SoundSystemActor " +
                std::to_string(c.kept_sound) + ", last event '" + c.kept_event + "')";
    } else {
        line += "system-actor pauses: n/a (World runs off)";  // the event run's wrap returns before its branch
    }
    return line + "; copy event asks refused " + std::to_string(c.refused) + " ('" + c.refused_event + "')";
}

std::string EffectCountLine(const EffectCounts& c) {
    std::string line = "coop: link effect count " + std::to_string(kSoundCountEveryMs / 1000) + " s: started " +
                       std::to_string(c.started) + " (in its user's list at once " + std::to_string(c.at_once) +
                       " / never in it " + std::to_string(c.never) + "), dropped stale " + std::to_string(c.stale) +
                       " (older than " + std::to_string(kHeardStaleMs) + " ms), budget waits " +
                       std::to_string(c.budget_waits) + ", killed by the sender's end " +
                       std::to_string(c.killed_by_end);
    if (c.killed_by_end != 0) {
        line += " (age avg " + std::to_string(c.killed_age_sum / c.killed_by_end) + " ms, max " +
                std::to_string(c.killed_age_max) + " ms, under " + std::to_string(kEndAfterMs) + " ms " +
                std::to_string(c.killed_young) + ")";
    }
    return line + " (fix-puppet-link-effects-0144)";
}

std::optional<std::string> TakeEffectCountLine() {
    return std::exchange(g_effect_line, std::nullopt);
}


PropSnapshot ReadProps(const std::function<bool(std::uint64_t, void*, std::size_t)>& read, std::uint64_t xlink,
                       std::uint64_t user) {
    PropSnapshot s;
    s.names = PropNames(read, xlink);
    s.values = PropValues(read, user, s.names.size());
    if (s.values.empty()) s.names.clear();
    return s;
}

std::string PropText(std::uint32_t bits) {
    if (bits != 0 && bits < 0x10000) return std::to_string(bits);  // an integer (as a float it would be denormal)
    float f = 0.0f;
    std::memcpy(&f, &bits, sizeof f);
    char buf[32];
    std::snprintf(buf, sizeof buf, "%g", static_cast<double>(f));
    return buf;
}

std::string PropsLine(std::string_view name, std::string_view body, const PropSnapshot& theirs,
                      const std::optional<PropSnapshot>& ours, bool in_list) {
    std::string line = "link effect props: '" + std::string(name) + "' of " + std::string(body) +
                       (in_list ? " (in its list at once): " : " (never in its list): ");
    if (theirs.values.empty()) return line + "its user's properties not readable (fix-puppet-link-effects-0144)";
    std::size_t listed = 0, differ = 0;
    std::string items;
    const bool compare = ours && ours->names == theirs.names && ours->values.size() == theirs.values.size();
    for (std::size_t i = 0; i < theirs.values.size(); ++i) {
        if (compare && ours->values[i] == theirs.values[i]) continue;
        ++differ;
        if (listed >= kPropsListMax) continue;
        ++listed;
        items += (items.empty() ? "" : ", ") + (theirs.names[i].empty() ? "#" + std::to_string(i) : theirs.names[i]) +
                 "=" + PropText(theirs.values[i]) + (compare ? " (ours " + PropText(ours->values[i]) + ")" : "");
    }
    line += std::to_string(theirs.values.size()) + " properties; ";
    if (compare) {
        line += std::to_string(differ) + " differ from ours at our last emit of it" + (differ ? ": " + items : "");
    } else {
        line += std::string(ours ? "ours have other names" : "ours not known (we did not emit it yet)") +
                "; theirs: " + items;
    }
    if (differ > listed) line += ", ... (" + std::to_string(differ - listed) + " more)";
    return line + " (fix-puppet-link-effects-0144; once per key)";
}

void NoteOurProps(std::string_view name, PropSnapshot snap) {
    std::lock_guard lock(OurPropsMutex());
    auto& m = OurPropsMap();
    if (const auto it = m.find(name); it != m.end()) {
        it->second = std::move(snap);
    } else if (m.size() < kPropKeys.size()) {
        m.emplace(std::string(name), std::move(snap));
    }
}

std::optional<PropSnapshot> OurProps(std::string_view name) {
    std::lock_guard lock(OurPropsMutex());
    const auto it = OurPropsMap().find(name);
    if (it == OurPropsMap().end()) return std::nullopt;
    return it->second;
}

void ForgetOurProps() {
    std::lock_guard lock(OurPropsMutex());
    OurPropsMap().clear();
    OurNames() = NamesCache{};
}

std::optional<std::string> SoundCountDue(std::uint64_t now_ms, bool world_runs, const TakeRefused& take_refused) {
    bool any = false;
    for (std::size_t i = 0; i < kCopyUsersMax; ++i) {
        if (g_copy_users[i].load(std::memory_order_relaxed) == 0) continue;
        const std::uint64_t at = g_copy_ms[i].load(std::memory_order_relaxed);
        if (now_ms >= at && now_ms - at >= kCopyUserStaleMs) {
            g_copy_users[i].store(0, std::memory_order_relaxed);  // its copy gone (or no longer run by the game)
        } else {
            any = true;
        }
    }
    g_copy_any.store(any, std::memory_order_relaxed);
    if (g_window_ms == 0 || now_ms < g_window_ms) {
        g_window_ms = now_ms != 0 ? now_ms : 1;
        return std::nullopt;
    }
    if (now_ms - g_window_ms < kSoundCountEveryMs) return std::nullopt;
    g_window_ms = now_ms;
    SoundCounts c;
    c.ours = g_count.ours.exchange(0, std::memory_order_relaxed);
    c.ours_steps = g_count.ours_steps.exchange(0, std::memory_order_relaxed);
    c.copies = g_count.copies.exchange(0, std::memory_order_relaxed);
    c.copy_steps = g_count.copy_steps.exchange(0, std::memory_order_relaxed);
    c.relayed_started = g_count.relayed_started.exchange(0, std::memory_order_relaxed);
    c.relayed_playing = g_count.relayed_playing.exchange(0, std::memory_order_relaxed);
    c.relayed_dropped = g_count.relayed_dropped.exchange(0, std::memory_order_relaxed);
    c.kept = g_count.kept.exchange(0, std::memory_order_relaxed);
    c.kept_sound = g_count.kept_sound.exchange(0, std::memory_order_relaxed);
    c.world_runs = world_runs;
    {
        std::lock_guard lock(g_kept_event_mutex);
        c.kept_event = std::exchange(g_kept_event, {});
    }
    if (take_refused) std::tie(c.refused, c.refused_event) = take_refused();
    {  // fix-puppet-link-effects-0144: the effect cells' window (no copy needed: puppets and donors play them too)
        EffectCounts e;
        e.started = g_effect.started.exchange(0, std::memory_order_relaxed);
        e.at_once = g_effect.at_once.exchange(0, std::memory_order_relaxed);
        e.never = g_effect.never.exchange(0, std::memory_order_relaxed);
        e.stale = g_effect.stale.exchange(0, std::memory_order_relaxed);
        e.budget_waits = g_effect.budget_waits.exchange(0, std::memory_order_relaxed);
        e.killed_by_end = g_effect.killed_by_end.exchange(0, std::memory_order_relaxed);
        e.killed_age_sum = g_effect.killed_age_sum.exchange(0, std::memory_order_relaxed);
        e.killed_age_max = g_effect.killed_age_max.exchange(0, std::memory_order_relaxed);
        e.killed_young = g_effect.killed_young.exchange(0, std::memory_order_relaxed);
        g_effect_line = e.Any() ? std::optional<std::string>(EffectCountLine(e)) : std::nullopt;
    }
    if (!g_copy_seen.exchange(any, std::memory_order_relaxed)) return std::nullopt;  // no copy this window: no line
    return SoundCountLine(c);
}

void ResetSoundCounts() {
    for (std::size_t i = 0; i < kCopyUsersMax; ++i) {
        g_copy_users[i].store(0, std::memory_order_relaxed);
        g_copy_ms[i].store(0, std::memory_order_relaxed);
    }
    g_copy_any.store(false, std::memory_order_relaxed);
    g_copy_seen.store(false, std::memory_order_relaxed);
    g_window_ms = 0;
    g_effect_line.reset();
    for (auto* a : {&g_effect.started, &g_effect.at_once, &g_effect.never, &g_effect.stale, &g_effect.budget_waits,
                    &g_effect.killed_by_end, &g_effect.killed_age_sum, &g_effect.killed_age_max,
                    &g_effect.killed_young}) {
        a->store(0, std::memory_order_relaxed);
    }
    for (auto* a : {&g_count.ours, &g_count.ours_steps, &g_count.copies, &g_count.copy_steps, &g_count.relayed_started,
                    &g_count.relayed_playing, &g_count.relayed_dropped, &g_count.kept, &g_count.kept_sound}) {
        a->store(0, std::memory_order_relaxed);
    }
    std::lock_guard lock(g_kept_event_mutex);
    g_kept_event.clear();
}

// --- Form sounds (design-form-sound phase 1) ----------------------------------

namespace {

// The users are atomics (review-0140-d-2 B1): set on the calc thread, compared in the emit wrap on any game thread
// (the presentation thread). The labels and counts live under FormMutex, touched only when a form user emits.
std::atomic<std::uint64_t> g_form_body{0};
std::array<std::atomic<std::uint64_t>, kFormCopiesMax> g_form_copies{};
std::atomic<bool> g_form_any{false};
std::atomic<std::uint64_t> g_form_answered{0};

struct FormCount {
    std::string label;  // our body: its kind; a copy: "P<n>'s <kind>"
    bool ours = false;
    std::map<std::string, std::uint64_t, std::less<>> keys;
};
std::mutex& FormMutex() {
    static std::mutex m;
    return m;
}
std::map<std::uint64_t, FormCount>& FormCounts() {  // under FormMutex, by user
    static std::map<std::uint64_t, FormCount> m;
    return m;
}
std::vector<std::string>& FormLines() {  // under FormMutex
    static std::vector<std::string> v;
    return v;
}
std::uint64_t& FormBodySet() {  // under FormMutex: the body user SetFormBody last had
    static std::uint64_t u = 0;
    return u;
}

void FormAnyAgain() {  // under FormMutex
    bool any = g_form_body.load(std::memory_order_relaxed) != 0;
    for (const auto& c : g_form_copies) {
        any = any || c.load(std::memory_order_relaxed) != 0;
    }
    g_form_any.store(any, std::memory_order_release);
}

}  // namespace

bool OurLinkUser(std::uint64_t user) {
    if (user == 0) {
        return false;
    }
    if (user == OurUser() || user == OurEffectUser()) {
        return true;
    }
    for (std::size_t s = 0; s < kPieces; ++s) {
        if (OurPieceEffectUser(s) == user) {
            return true;
        }
    }
    return false;  // (our Navi's effect user is not one: review-0140-d-2 B2)
}

bool MuteOurLink(std::uint64_t user, std::string_view name) {
    if (!OurLinkUser(user)) {
        return false;
    }
    return !(user == OurUser() && OwnOnly(name));  // the low-health beep, hearts and Lens stay (row 163)
}

namespace {
// Our own blocks whose emits the wrap lets through (design-trial-upgrade-aura-0144: a small list, swap + aura).
struct OwnBlock {
    std::atomic<std::uint64_t> block{0};
    std::atomic<std::uint64_t> size{0};
    void Set(std::uint64_t b, std::uint64_t n) {
        size.store(0, std::memory_order_relaxed);
        block.store(b, std::memory_order_relaxed);
        size.store(b != 0 ? n : 0, std::memory_order_release);
    }
    bool Holds(std::uint64_t cell) const {
        const std::uint64_t n = size.load(std::memory_order_acquire);
        const std::uint64_t b = block.load(std::memory_order_relaxed);
        return n != 0 && cell >= b && cell - b < n;
    }
};
OwnBlock g_swap_block;
OwnBlock g_aura_block;
}  // namespace

void SetSwapBlock(std::uint64_t block, std::uint64_t size) {
    g_swap_block.Set(block, size);
}

void SetAuraBlock(std::uint64_t block, std::uint64_t size) {
    g_aura_block.Set(block, size);
}

bool InSwapBlock(std::uint64_t asset_cell) {
    return g_swap_block.Holds(asset_cell) || g_aura_block.Holds(asset_cell);
}

bool AnswerFormEmit(std::uint64_t user, std::uint64_t asset_cell, const Read& read) {
    if (!OurLinkUser(user)) {
        return false;  // nearly every call: one compare per user
    }
    if (InSwapBlock(asset_cell)) {
        return false;  // design-form-swap-effect-0143: our own swap swirl / sound plays
    }
    const std::string name = user == OurUser() ? NameAt(asset_cell, read) : std::string();
    if (!MuteOurLink(user, name)) {
        return false;
    }
    g_form_answered.fetch_add(1, std::memory_order_relaxed);
    return true;
}

std::uint64_t FormEmitsAnswered() {
    return g_form_answered.load(std::memory_order_relaxed);
}

std::uint64_t SoundUserOf(std::uint64_t actor, const Read& read) {
    namespace sa = CoopPuppetSound::addr;
    std::uint64_t parts = 0, xlink = 0, user = 0;
    if (actor == 0 || !read(actor + sa::kActorParts, &parts, sizeof parts) || parts == 0 ||
        !read(parts + sa::kPartsXLink, &xlink, sizeof xlink) || xlink == 0 ||
        !read(xlink + sa::kXLinkSoundUser, &user, sizeof user)) {
        return 0;
    }
    return user;
}

void SetFormBody(std::uint64_t user, std::string_view kind) {
    std::lock_guard lock(FormMutex());
    std::uint64_t& had = FormBodySet();
    if (user == had) {
        return;  // every frame of a form: nothing changes
    }
    if (had != 0) {
        FormLines().push_back("coop: form sound: our Link muted (" + std::to_string(FormEmitsAnswered()) +
                              " emits answered this form)");
        FormCounts().erase(had);
    }
    g_form_answered.store(0, std::memory_order_relaxed);
    if (user != 0) {
        FormCounts()[user] = FormCount{std::string(kind), true, {}};
    }
    had = user;
    g_form_body.store(user, std::memory_order_relaxed);
    FormAnyAgain();
}

void SetFormCopies(const std::vector<FormCopy>& copies) {
    std::lock_guard lock(FormMutex());
    auto& counts = FormCounts();
    std::array<std::uint64_t, kFormCopiesMax> users{};
    std::size_t n = 0;
    for (const FormCopy& c : copies) {
        if (c.user == 0 || n >= users.size() || c.user == FormBodySet()) {
            continue;
        }
        users[n++] = c.user;
        auto it = counts.find(c.user);
        if (it == counts.end() || it->second.ours || it->second.label != c.label) {
            counts[c.user] = FormCount{c.label, false, {}};  // a new copy (or a freed user made again): from 0
        }
    }
    for (auto it = counts.begin(); it != counts.end();) {
        const bool kept = it->second.ours || std::find(users.begin(), users.begin() + n, it->first) != users.begin() + n;
        it = kept ? std::next(it) : counts.erase(it);
    }
    for (std::size_t i = 0; i < g_form_copies.size(); ++i) {
        g_form_copies[i].store(users[i], std::memory_order_relaxed);
    }
    FormAnyAgain();
}

void OnFormEmit(std::uint64_t user, std::uint64_t asset_cell, const Read& read) {
    if (user == 0 || !g_form_any.load(std::memory_order_acquire)) {
        return;  // no form around: one load
    }
    bool ours = user == g_form_body.load(std::memory_order_relaxed);
    bool found = ours;
    for (std::size_t i = 0; !found && i < g_form_copies.size(); ++i) {
        found = g_form_copies[i].load(std::memory_order_relaxed) == user;
    }
    if (!found) {
        return;
    }
    std::string name = NameAt(asset_cell, read);
    if (name.empty()) {
        name = "?";
    }
    std::lock_guard lock(FormMutex());
    const auto it = FormCounts().find(user);
    if (it == FormCounts().end()) {
        return;  // set away since the compare
    }
    FormCount& fc = it->second;
    auto key = fc.keys.find(name);
    if (key == fc.keys.end()) {
        if (fc.keys.size() >= kFormKeysMax) {
            name = "(other)";
        }
        key = fc.keys.try_emplace(name, 0).first;
    }
    const std::uint64_t count = ++key->second;
    if (count == 1 || count % kFormLogEvery == 0) {
        FormLines().push_back("coop: form sound: " + (fc.ours ? "our " + fc.label + " body" : fc.label + " copy") +
                              " emitted '" + key->first + "' (" + std::to_string(count) + ")");
    }
}

std::vector<std::string> TakeFormLines() {
    std::lock_guard lock(FormMutex());
    return std::exchange(FormLines(), {});
}

bool Limiter::Allow(std::string_view name, std::uint64_t now_ms) {
    Drop(sent_ms_, now_ms);
    const auto last = last_ms_.find(name);
    if (last != last_ms_.end() && now_ms - last->second < kRepeatMs) {
        return false;
    }
    if (sent_ms_.size() >= kSendPerSecond + (VoiceKey(name) ? kSendVoicePerSecond : 0)) {
        return false;
    }
    if (last_ms_.size() > 256) {
        last_ms_.clear();  // a bound; a repeat after this is only sent once more
    }
    last_ms_[std::string(name)] = now_ms;
    sent_ms_.push_back(now_ms);
    return true;
}

bool InHearing(const std::optional<std::array<float, 3>>& at, const std::array<float, 3>& from) {
    if (!at) {
        return false;
    }
    float d2 = 0.0f;
    for (std::size_t i = 0; i < 3; ++i) {
        const float d = (*at)[i] - from[i];
        d2 += d * d;
    }
    return d2 <= kHearDistance * kHearDistance;
}

void Heard::Push(std::string name, std::uint64_t now_ms) {
    if (queue_.size() >= kHeardMax) {
        queue_.pop_front();
    }
    queue_.push_back(Sound{std::move(name), now_ms, false, false});
}

void Heard::PushFront(Sound sound) {
    if (queue_.size() >= kHeardMax) {
        queue_.pop_back();
    }
    queue_.push_front(std::move(sound));
}

void Heard::Remove(std::string_view name) {
    std::erase_if(queue_, [name](const Sound& s) { return s.name == name; });
}

std::optional<Sound> Heard::Pop(std::uint64_t now_ms) {
    while (!queue_.empty()) {
        Sound s = std::move(queue_.front());
        queue_.pop_front();
        if (now_ms < s.at_ms || now_ms - s.at_ms <= kHeardStaleMs) {
            return s;
        }
        ++dropped_;
    }
    return std::nullopt;
}

bool Budget::Take(std::uint64_t now_ms) {
    Drop(taken_ms_, now_ms);
    if (taken_ms_.size() >= kPlayPerSecond) {
        return false;
    }
    taken_ms_.push_back(now_ms);
    return true;
}

bool AlreadyPlaying(std::string_view playing, std::string_view name) {
    std::size_t start = 0;
    while (start <= playing.size()) {
        const std::size_t end = playing.find(", ", start);
        const std::string_view one =
            playing.substr(start, end == std::string_view::npos ? std::string_view::npos : end - start);
        if (one == name) {
            return true;
        }
        if (end == std::string_view::npos) {
            break;
        }
        start = end + 2;
    }
    return false;
}

void MadeAgain(Player& player) {
    player.actor = 0;  // Next: 'actor != player.actor' -> the assets, found and started are cleared
}

std::optional<CoopPuppet::Call> Next(Player& player, Budget& budget, CoopPuppet::Guest& guest,
                                     std::uint64_t main_base, std::uint64_t actor,
                                     std::uint64_t user, std::uint64_t block, std::uint64_t now_ms,
                                     const std::function<std::string()>& playing,
                                     const std::string& who, const Say& say, bool debug) {
    if (player.pending != Player::Step::none) {
        return std::nullopt;
    }
    // design-fix-coop-sfx-dropout: D, the relayed sounds Pop dropped as stale (kHeardStaleMs) in this call.
    struct DropCount {
        const Player& p;
        const std::uint64_t before;
        ~DropCount() {
            const std::uint64_t now = p.heard.Dropped();
            if (now > before && SoundCells(p) && g_copy_any.load(std::memory_order_relaxed)) {
                g_count.relayed_dropped.fetch_add(now - before, std::memory_order_relaxed);
            } else if (now > before && !SoundCells(p)) {
                g_effect.stale.fetch_add(now - before, std::memory_order_relaxed);  // fix-puppet-link-effects-0144
            }
        }
    } drop_count{player, player.heard.Dropped()};
    if (!SoundCells(player)) player.who = who;
    if (actor != player.actor || user != player.user) {
        // Made again (or its user changed): the assets found belong to the old user.
        player.actor = actor;
        player.user = user;
        player.assets.clear();
        player.missing_said = false;
        player.found = false;
        player.started = {};  // the old puppet's sounds went with it
        player.carried.clear();
        player.missing_ms.clear();
        player.reported.clear();  // owner5c U2 review 2: a new body (a remake, a scene load) says its outcomes again
        player.verify_ms.clear();
        player.verify_held_ms.clear();
    }
    if (main_base == 0 || actor == 0 || block == 0) {
        return std::nullopt;
    }
    while (!player.ended.empty()) {
        const std::string name = std::move(player.ended.front());
        player.ended.pop_front();
        for (std::size_t i = 0; i < player.started.size(); ++i) {
            if (player.started[i].name == name) {
                if (debug) {
                    say(who + " " + player.cells.what + " '" + name + "' ended");
                }
                if (!SoundCells(player)) {  // fix-puppet-link-effects-0144: a start cut short by the sender's end?
                    const std::uint64_t age = now_ms >= player.started[i].at_ms ? now_ms - player.started[i].at_ms : 0;
                    g_effect.killed_by_end.fetch_add(1, std::memory_order_relaxed);
                    g_effect.killed_age_sum.fetch_add(age, std::memory_order_relaxed);
                    if (age < kEndAfterMs) g_effect.killed_young.fetch_add(1, std::memory_order_relaxed);
                    for (std::uint64_t m = g_effect.killed_age_max.load(std::memory_order_relaxed);
                         age > m && !g_effect.killed_age_max.compare_exchange_weak(m, age, std::memory_order_relaxed);) {
                    }
                    ReportEffect(player, who, say, name, "killed by the sender's end",
                                 " (" + std::to_string(age) + " ms after our emit)");
                }
                return Kill(player, main_base, block, i);  // the sender's game no longer plays it
            }
        }
    }
    if (const auto old = Expired(player, now_ms)) {
        ReportEffect(player, who, say, player.started[*old].name, "stopped (no new start for 30 s)");
        return Kill(player, main_base, block, *old);  // not counted in the budget: it starts nothing
    }
    // fix-puppet-link-effects-0144 (was owner5c U2 review 3's one read kRefreshEveryMs after the start, by which every
    // one-shot has ended on any body): each start is read on the first pass kTrackEveryMs after it. Listed then: the
    // emit made its event; never listed: it made none. Only a held key (Casting) listed then is read again at 2 s.
    const auto due = [now_ms](const auto& v, std::uint64_t after) {
        return now_ms < v.second || now_ms - v.second >= after;
    };
    if (std::any_of(player.verify_ms.begin(), player.verify_ms.end(),
                    [&due](const auto& v) { return due(v, kTrackEveryMs); }) ||
        std::any_of(player.verify_held_ms.begin(), player.verify_held_ms.end(),
                    [&due](const auto& v) { return due(v, kRefreshEveryMs); })) {
        const std::string list = playing();
        std::vector<Cast> held;
        if (player.cast_of != 0) held = Casting(player.cast_of, now_ms);
        for (auto it = player.verify_ms.begin(); it != player.verify_ms.end();) {
            if (!due(*it, kTrackEveryMs)) {
                ++it;
                continue;
            }
            const std::string name = it->first;
            const std::uint64_t at = it->second;
            it = player.verify_ms.erase(it);
            const bool in = AlreadyPlaying(list, name);
            (in ? g_effect.at_once : g_effect.never).fetch_add(1, std::memory_order_relaxed);
            ReportEffect(player, who, say, name,
                         in ? "in its user's list at once (the emit made its event)"
                            : "never in its user's list (the emit made no event)",
                         " (read " + std::to_string(now_ms >= at ? now_ms - at : 0) + " ms after the start)");
            // review-0144-t: the props line for either outcome (a property-chosen asset may make no event at all).
            if (PropKey(name) && player.reported.size() < kReportedMax &&
                player.reported.insert("props|" + name).second) {
                std::uint64_t holder = 0, xlink = 0;
                if (guest.Read(actor + CoopNaviState::addr::kActorXLinkRef, &holder, sizeof holder) && holder != 0 &&
                    guest.Read(holder + CoopNaviState::addr::kXLinkObject, &xlink, sizeof xlink) && xlink != 0) {
                    const auto snap = ReadProps(
                        [&guest](std::uint64_t a, void* out, std::size_t n) { return guest.Read(a, out, n); }, xlink,
                        user);
                    say(PropsLine(name, player.who.empty() ? who : player.who, snap, OurProps(name), in));
                }
            }
            if (!in) continue;
            if (std::any_of(held.begin(), held.end(), [&name](const Cast& c) { return c.name == name; }) &&
                player.verify_held_ms.size() < kReportedMax) {
                player.verify_held_ms[name] = at;
            }
        }
        for (auto it = player.verify_held_ms.begin(); it != player.verify_held_ms.end();) {
            if (!due(*it, kRefreshEveryMs)) {
                ++it;
                continue;
            }
            const std::string name = it->first;
            it = player.verify_held_ms.erase(it);
            ReportEffect(player, who, say, name,
                         AlreadyPlaying(list, name)
                             ? "held key still playing 2 s later (the effect runs: if unseen, it is not drawn on this body)"
                             : "held key not playing 2 s later (its user dropped it)");
        }
    }
    if (player.heard.Empty() && !player.found) {
        return std::nullopt;
    }
    if (user == 0) {
        if (const auto first = player.heard.Pop(now_ms)) {
            ReportEffect(player, who, say, first->name, "not started (no effect user on this body)");
        }
        player.heard.Clear();
        if (!player.missing_said) {
            player.missing_said = true;
            say(who + " has no " + player.cells.what + " user: the player's " + player.cells.what +
                "s are not played");
        }
        return std::nullopt;
    }
    if (player.found) {
        bool kill = false;
        const std::size_t slot = SlotFor(player, player.name, kill);
        if (kill) {
            return Kill(player, main_base, block, slot);  // found stays: it emits next
        }
        player.found = false;
        return Emit(player, guest, main_base, user, block, player.assets[player.name], slot, now_ms,
                    who, say, debug);
    }
    std::optional<Sound> sound;
    while ((sound = player.heard.Pop(now_ms))) {
        const auto known = player.assets.find(sound->name);
        if (known == player.assets.end() || known->second != 0) {
            break;  // not looked for yet, or found
        }
        if (MissingDue(player, sound->name, now_ms)) {
            player.assets.erase(known);  // owner5c U2: refused kMissingRetryMs ago: looked for again
            break;
        }
        // not in its user: dropped (said once when looked for)
    }
    if (!sound) {
        return std::nullopt;
    }
    const auto known = player.assets.find(sound->name);
    if (known != player.assets.end() && AlreadyPlaying(playing(), sound->name)) {
        ReportEffect(player, who, say, sound->name, "not started (this body already plays it)");
        if (SoundCells(player) && g_copy_any.load(std::memory_order_relaxed)) {
            g_count.relayed_playing.fetch_add(1, std::memory_order_relaxed);  // design-fix-coop-sfx-dropout: P
        }
        return std::nullopt;  // its own animation started it: not twice
    }
    if (!budget.Take(now_ms)) {
        if (!SoundCells(player) && !std::exchange(sound->waited, true)) {
            g_effect.budget_waits.fetch_add(1, std::memory_order_relaxed);  // fix-puppet-link-effects-0144
        }
        player.heard.PushFront(std::move(*sound));  // a later frame, its age kept
        return std::nullopt;
    }
    player.name = std::move(sound->name);
    CoopPuppet::Call c;
    if (known == player.assets.end()) {
        std::uint64_t accessor = 0;
        const std::uint64_t resource = Pointer(guest, user + addr::kUserResource);
        accessor = Pointer(guest, resource != 0 ? resource + addr::kResourceAccessor : 0);
        std::array<char, kNameMax + 1> text{};
        for (std::size_t i = 0; i < player.name.size() && i < kNameMax; ++i) {
            text[i] = player.name[i];
        }
        const std::uint64_t zero = 0;
        if (accessor == 0 || !guest.Write(block + player.cells.text, text.data(), text.size()) ||
            !guest.Write(block + player.cells.asset, &zero, sizeof zero)) {
            ReportEffect(player, who, say, player.name,
                         accessor == 0 ? "not started (its effect user has no asset accessor)"
                                       : "not started (the block could not be written)");
            return std::nullopt;
        }
        c.function = main_base + addr::kSearchAsset;
        c.x[0] = accessor;
        c.x[1] = block + player.cells.asset;
        c.x[2] = block + player.cells.text;
        player.pending = Player::Step::search;
        player.search_ms = now_ms;
        return c;
    }
    bool kill = false;
    const std::size_t slot = SlotFor(player, player.name, kill);
    if (kill) {
        player.found = true;  // the asset is known: it emits as the next call
        return Kill(player, main_base, block, slot);
    }
    return Emit(player, guest, main_base, user, block, known->second, slot, now_ms, who, say, debug);
}

namespace {
inline constexpr std::size_t kCastPlayers = 17;  // player numbers 1 to 16
std::mutex& CastMutex() {
    static std::mutex m;
    return m;
}
std::array<std::vector<Cast>, kCastPlayers>& Casts() {  // under CastMutex
    static std::array<std::vector<Cast>, kCastPlayers> a;
    return a;
}
void DropOldCasts(std::vector<Cast>& casts, std::uint64_t now_ms) {
    std::erase_if(casts, [now_ms](const Cast& c) { return now_ms >= c.at_ms && now_ms - c.at_ms >= kEffectLongestMs; });
}
}  // namespace

void NoteEffect(std::uint8_t player, std::string_view name, bool end, std::uint64_t now_ms) {
    if (player == 0 || player >= kCastPlayers) {
        return;
    }
    std::lock_guard lock(CastMutex());
    auto& casts = Casts()[player];
    DropOldCasts(casts, now_ms);
    const auto it = std::find_if(casts.begin(), casts.end(), [name](const Cast& c) { return c.name == name; });
    if (end) {
        if (it != casts.end()) {
            casts.erase(it);
        }
    } else if (it != casts.end()) {
        it->at_ms = now_ms;  // a repeat (design-nayru-puppet) or a new start: its first start (since_ms) is kept
    } else if (casts.size() < kTrackedMax) {
        casts.push_back(Cast{std::string(name), now_ms, now_ms});
    }
}

void ForgetPlayer(std::uint8_t player) {
    if (player < 32) g_voice_relayed.fetch_and(~(std::uint32_t{1} << player), std::memory_order_relaxed);
    if (player == 0 || player >= kCastPlayers) {
        return;
    }
    std::lock_guard lock(CastMutex());
    Casts()[player].clear();
}

std::vector<Cast> Casting(std::uint8_t player, std::uint64_t now_ms) {
    if (player == 0 || player >= kCastPlayers) {
        return {};
    }
    std::lock_guard lock(CastMutex());
    DropOldCasts(Casts()[player], now_ms);
    return Casts()[player];
}

float NayruTimeLeft(const std::vector<Cast>& held, std::uint64_t now_ms) {
    const auto it = std::find_if(held.begin(), held.end(), [](const Cast& c) { return c.name == kNayruKey; });
    if (it == held.end()) {
        return kNayruOff;
    }
    const float gone = now_ms > it->since_ms ? static_cast<float>(now_ms - it->since_ms) / 1000.0f : 0.0f;
    return std::max(kNayruLoveSeconds - gone, kNayruLeastLeft);
}

bool WriteUserFloat(CoopPuppet::Guest& guest, std::uint64_t user, std::int32_t index, float value) {
    std::uint64_t values = 0;
    if (user == 0 || index < 0 || !guest.Read(user + addr::kUserFloats, &values, sizeof values) || values == 0) {
        return false;
    }
    const std::uint64_t at = values + 4u * static_cast<std::uint64_t>(index);
    float now = 0.0f;
    if (!guest.Read(at, &now, sizeof now) || std::memcmp(&now, &value, sizeof now) == 0 ||
        !guest.Write(at, &value, sizeof value)) {
        return false;
    }
    // The game's inline setter: word ((index >> 6) & 1) |= 1 << (index & 63); here the 32-bit half holding the bit.
    const auto bit = static_cast<std::uint32_t>(index) & 63u;
    const std::uint64_t word = user + addr::kUserDirty + ((static_cast<std::uint32_t>(index) >> 6) & 1u) * 8u;
    std::uint32_t before = 0;
    guest.Fetch32(word + (bit >> 5) * 4u, 1u << (bit & 31u), 0, &before);
    return true;
}

void FeedNayru(NayruFeed& feed, CoopPuppet::Guest& guest, std::uint64_t actor, std::uint64_t user,
               const std::vector<Cast>& held, std::uint64_t now_ms, const std::string& body,
               const std::function<void(const std::string&)>& say) {
    std::uint64_t holder = 0, xlink = 0;
    if (actor == 0 || user == 0 || !guest.Read(actor + CoopNaviState::addr::kActorXLinkRef, &holder, sizeof holder) ||
        holder == 0 || !guest.Read(holder + CoopNaviState::addr::kXLinkObject, &xlink, sizeof xlink) || xlink == 0) {
        return;
    }
    const float value = NayruTimeLeft(held, now_ms);
    if (xlink != feed.xlink) {  // another body (or made again): look the property up there, nothing fed on it yet
        const bool was_fed = feed.fed;
        feed = NayruFeed{};
        feed.xlink = xlink;
        feed.index = CoopNaviState::FindIndex(
            [&guest](std::uint64_t a, void* out, std::size_t n) { return guest.Read(a, out, n); }, xlink,
            kNayruTimeProp);
        if (!feed.index && (value != kNayruOff || was_fed) && say) {
            say("coop: nayru: " + body + ": its xlink " + std::to_string(xlink) +
                " has no 'Nayru time left' property; the crystal cannot be fed there");
        }
    }
    if (!feed.index || (value == kNayruOff && !feed.fed)) {
        return;
    }
    // The read-back first, once per body: what stayed of the value we wrote last (the body's own Player code, on a
    // shown twin, writes kNayruOff every frame; which write the asset sees then depends on the order).
    if (feed.check_ms != 0 && now_ms >= feed.check_ms && feed.fed) {
        feed.check_ms = 0;
        feed.checked = true;
        std::uint64_t values = 0;
        float there = 0.0f;
        if (guest.Read(user + addr::kUserFloats, &values, sizeof values) && values != 0 &&
            guest.Read(values + 4u * static_cast<std::uint64_t>(*feed.index), &there, sizeof there) && say) {
            say("coop: nayru: " + body + ": read back " + std::to_string(there) + " (fed " +
                std::to_string(feed.value) + "): " +
                (std::fabs(there - feed.value) < 0.5f ? "kept" : "overwritten (by the body's own Player code?)"));
        }
    }
    if (WriteUserFloat(guest, user, *feed.index, value) && say && !feed.fed && value != kNayruOff) {
        say("coop: nayru: " + body + ": fed its 'Nayru time left' (index " + std::to_string(*feed.index) + ") " +
            std::to_string(value) + " s");
    }
    if (value != kNayruOff && !feed.fed && feed.check_ms == 0 && !feed.checked) {
        feed.check_ms = now_ms + kNayruCheckMs;
    }
    feed.fed = value != kNayruOff;
    feed.value = value;
}

std::uint64_t PlayerPart(CoopPuppet::Guest& guest, std::uint64_t actor) {
    std::uint64_t parts = 0, part = 0;
    if (actor == 0 || !guest.Read(actor + addr::kBodyParts, &parts, sizeof parts) || parts == 0 ||
        !guest.Read(parts + addr::kBodyPlayerPart, &part, sizeof part)) {
        return 0;
    }
    return part;
}

std::optional<CoopPuppet::Call> NayruTimerNext(NayruTimer& timer, CoopPuppet::Guest& guest, std::uint64_t main_base,
                                               std::uint64_t actor, const std::vector<Cast>& held,
                                               std::uint64_t now_ms, const std::string& body,
                                               const std::function<void(const std::string&)>& say) {
    const std::uint64_t part = PlayerPart(guest, actor);
    if (main_base == 0 || part == 0 || timer.asked != NayruTimer::Ask::none) {
        return std::nullopt;
    }
    if (part != timer.part) {  // another body (or made again): nothing of ours runs on it yet
        timer = NayruTimer{};
        timer.part = part;
    }
    float frames = 0.0f;
    if (!guest.Read(part + addr::kNayruTimer, &frames, sizeof frames) || !std::isfinite(frames)) {
        return std::nullopt;
    }
    const float left = NayruTimeLeft(held, now_ms);
    CoopPuppet::Call c;
    c.x[0] = part;
    if (left != kNayruOff) {
        if (!timer.on) {
            timer.asked = NayruTimer::Ask::start;
            c.function = main_base + addr::kNayruStart;
            if (say) {
                say("coop: nayru: " + body + ": the game's start on its Player (" + std::to_string(left) +
                    " s left)");
            }
            return c;
        }
        // The game's start set the whole NayruLoveTime; its own update counts it down from there. Only a timer far
        // from the time left (a joiner who heard the key late, a timer the game ended or never ticked) is set.
        const float want = left * kNayruFramesPerSecond;
        if (std::fabs(frames - want) > kNayruSlackFrames) {
            guest.Write(part + addr::kNayruTimer, &want, sizeof want);
        }
        return std::nullopt;
    }
    // Not held: the game's stop once after our start; also on a timer we did not start (a Player made while our own
    // spell ran starts from the PlayerStatus value: it would show our crystal on them), not more often than
    // kNayruStopRetryMs.
    if (timer.on || (frames > 0.0f && (timer.stop_ms == 0 || now_ms >= timer.stop_ms + kNayruStopRetryMs))) {
        timer.asked = NayruTimer::Ask::stop;
        timer.stop_ms = now_ms;
        c.function = main_base + addr::kNayruStop;
        if (say) {
            say("coop: nayru: " + body + ": the game's stop on its Player (" +
                (timer.on ? std::string("their spell ended") : "a timer they did not cast: " + std::to_string(frames) +
                                                                    " frames") +
                ")");
        }
        return c;
    }
    return std::nullopt;
}

void NayruTimerFinish(NayruTimer& timer) {
    if (timer.asked == NayruTimer::Ask::start) {
        timer.on = true;
    } else if (timer.asked == NayruTimer::Ask::stop) {
        timer.on = false;
    }
    timer.asked = NayruTimer::Ask::none;
}

void NayruTimerDropped(NayruTimer& timer) {
    timer.asked = NayruTimer::Ask::none;  // asked again next HeardCall
}

std::optional<CoopPuppet::Call> OurNayruNext(OurNayru& our, CoopPuppet::Guest& guest, std::uint64_t main_base,
                                             std::uint64_t link, bool remote_on,
                                             const std::function<void(const std::string&)>& say) {
    if (remote_on) {
        our.remote = true;
    }
    const std::uint64_t part = PlayerPart(guest, link);
    float frames = 0.0f;
    if (main_base == 0 || part == 0 || !guest.Read(part + addr::kNayruTimer, &frames, sizeof frames) ||
        !std::isfinite(frames)) {
        return std::nullopt;  // no Link now (a load): the old part's last timer is kept
    }
    CoopPuppet::Call c;
    c.function = main_base + addr::kNayruStop;
    c.x[0] = part;
    if (our.stop_part != 0) {
        if (our.stop_part == part && frames > 0.0f) {
            return c;  // the stop was not made: asked again
        }
        our.stop_part = 0;
    }
    if (part == our.part) {
        our.last = frames;
        return std::nullopt;
    }
    const bool seen_before = our.part != 0;
    const float old = our.last;
    const bool remote = our.remote;
    our.part = part;
    our.last = frames;
    our.remote = remote_on;
    if (!seen_before || old > 0.0f || frames <= 0.0f || !remote) {
        return std::nullopt;  // our own spell carried over (the game's restore), or nothing of theirs
    }
    our.stop_part = part;
    if (say) {
        say("coop: nayru: our Link made again with " + std::to_string(frames) +
            " frames of Nayru's Love we did not cast (another player's spell in PlayerStatus): the game's stop on it");
    }
    return c;
}

void OurNayruFinish(OurNayru& our) {
    our.stop_part = 0;
}

Player::Cells EffectCells() {
    Player::Cells c;
    c.asset = block::kEffectAsset;
    c.text = block::kEffectText;
    c.handle = block::kEffectHandle;
    c.longest_ms = kEffectLongestMs;
    c.what = "effect";
    return c;
}

Player EffectPlayer() {
    Player p;
    p.cells = EffectCells();
    return p;
}

std::optional<CoopPuppet::Call> Leave(Player& player, std::uint64_t main_base, std::uint64_t block) {
    if (player.want == player.piece || player.pending != Player::Step::none) {
        return std::nullopt;
    }
    if (main_base != 0 && block != 0) {
        for (std::size_t i = 0; i < player.started.size(); ++i) {
            if (!player.started[i].name.empty()) {
                return Kill(player, main_base, block, i);  // the old piece's key: stopped before the move
            }
        }
    }
    player.piece = player.want;  // Next then sees the new piece's actor and user
    return std::nullopt;
}

Player NaviEffectPlayer() {
    Player p;
    p.cells = EffectCells();
    p.cells.asset = block::kNaviAsset;
    p.cells.text = block::kNaviText;
    p.cells.handle = block::kNaviHandle;
    p.cells.what = "Navi effect";
    return p;
}

Player NaviVoicePlayer() {
    Player p;  // a sound Player (kLongestMs), on her fairy's sound user
    p.cells.asset = block::kNaviVoiceAsset;
    p.cells.text = block::kNaviVoiceText;
    p.cells.handle = block::kNaviVoiceHandle;
    p.cells.what = "Navi voice";
    return p;
}

Player PieceEffectPlayer() {
    Player p;
    p.cells = EffectCells();
    p.cells.asset = block::kPieceAsset;
    p.cells.text = block::kPieceText;
    p.cells.handle = block::kPieceHandle;
    p.cells.what = "piece effect";
    return p;
}

void End(Player& player, std::string name) {
    if (player.found && player.name == name) {
        player.found = false;  // found but not started yet: it is not started
    }
    player.heard.Remove(name);  // still waiting: it is not started
    if (std::find(player.ended.begin(), player.ended.end(), name) != player.ended.end()) {
        return;  // already waiting to end: once is enough
    }
    if (player.ended.size() >= kEndedMax) {
        // An end for a key not started stops nothing: it goes first; else the oldest.
        const auto useless = std::find_if(player.ended.begin(), player.ended.end(), [&player](const std::string& n) {
            return std::none_of(player.started.begin(), player.started.end(),
                                [&n](const auto& s) { return s.name == n; });
        });
        player.ended.erase(useless != player.ended.end() ? useless : player.ended.begin());
    }
    player.ended.push_back(std::move(name));
}

void HeardStart(Player& player, std::string name, std::uint64_t at_ms) {
    for (auto& st : player.started) {
        if (st.name == name) {
            st.at_ms = std::max(st.at_ms, at_ms);  // its life counts from this start (Expired)
        }
    }
    player.heard.Push(std::move(name), at_ms);
}

std::optional<CoopPuppet::Call> StopAll(Player& player, std::uint64_t main_base, std::uint64_t block) {
    if (player.pending != Player::Step::none) {
        return std::nullopt;
    }
    player.heard.Clear();
    player.found = false;
    player.carried.clear();  // shown again: carried at once
    if (main_base == 0 || block == 0 || player.actor == 0) {
        return std::nullopt;
    }
    for (std::size_t i = 0; i < player.started.size(); ++i) {
        if (!player.started[i].name.empty()) {
            return Kill(player, main_base, block, i);
        }
    }
    return std::nullopt;
}

namespace {
bool Carried(const Cast& c, std::uint64_t now_ms) {
    return now_ms >= c.since_ms && now_ms - c.since_ms >= kCarryAfterMs && CoopSpawn::CastFieldStandIn(c.name).empty();
}
}  // namespace

std::vector<std::string> CarryNames(const Player& player, const std::vector<Cast>& held, std::uint64_t now_ms) {
    std::vector<std::string> out;
    for (const auto& c : held) {
        if (!Carried(c, now_ms)) {
            continue;
        }
        const bool started = std::any_of(player.started.begin(), player.started.end(),
                                         [&c](const Player::Started& s) { return s.name == c.name; });
        const auto asset = player.assets.find(c.name);
        const bool missing = asset != player.assets.end() && asset->second == 0 &&  // not in this body's user ...
                             !MissingDue(player, c.name, now_ms);                    // ... (owner5c U2: until a retry)
        const bool busy = (player.found || player.pending != Player::Step::none) && player.name == c.name;
        const auto pushed = player.carried.find(c.name);
        const bool waiting = pushed != player.carried.end() && now_ms >= pushed->second &&
                             now_ms - pushed->second < kCarryAfterMs;
        if (!started && !missing && !busy && !waiting) {
            out.push_back(c.name);
        }
    }
    return out;
}

void Carry(Player& player, const std::vector<Cast>& held, std::uint64_t now_ms) {
    std::erase_if(player.carried, [&held](const auto& p) {
        return std::none_of(held.begin(), held.end(), [&p](const Cast& c) { return c.name == p.first; });
    });
    for (auto& name : CarryNames(player, held, now_ms)) {
        player.carried[name] = now_ms;
        player.heard.Remove(name);  // (once in the queue)
        player.heard.Push(std::move(name), now_ms);
    }
}

bool HeldCheckDue(const Player& player, std::uint64_t now_ms) {
    return now_ms < player.held_check_ms || now_ms - player.held_check_ms >= kHeldCheckMs;
}

void ForgetStopped(Player& player, const std::vector<Cast>& held, std::string_view playing, std::uint64_t now_ms) {
    player.held_check_ms = now_ms;
    for (auto& st : player.started) {
        if (st.name.empty() || AlreadyPlaying(playing, st.name)) {
            continue;
        }
        if (std::any_of(held.begin(), held.end(), [&st](const Cast& c) { return c.name == st.name; })) {
            st = {};  // its handle no longer plays: the next Carry starts it again
        }
    }
}

void MakeRoom(std::vector<Sound>& queue, std::size_t max) {
    while (!queue.empty() && queue.size() >= max) {
        const auto drop = std::find_if(queue.begin(), queue.end(), [](const Sound& s) { return !(s.effect && s.end); });
        queue.erase(drop != queue.end() ? drop : queue.begin());
    }
}

void Dropped(Player& player) {
    // A kill not made is asked again (its slot is still taken); a search or emit
    // not made loses that sound.
    if (std::exchange(player.pending, Player::Step::none) != Player::Step::kill) {
        player.found = false;
    }
}

void Finish(Player& player, std::uint64_t result, CoopPuppet::Guest& guest, std::uint64_t block,
            const std::string& who, const Say& say, bool debug) {
    const auto done = std::exchange(player.pending, Player::Step::none);
    if (done == Player::Step::kill && player.killing < player.started.size()) {
        player.started[player.killing] = {};
    }
    if (done == Player::Step::emit) {
        ReportEffect(player, who, say, player.name, "started", " (the game's emit returned " + Hex(result) + ")");
        if (!SoundCells(player) && player.verify_ms.size() < kReportedMax) {
            for (const auto& st : player.started) {
                if (st.name == player.name) player.verify_ms[player.name] = st.at_ms;  // (Emit set it)
            }
        }
    }
    if (done != Player::Step::search) {
        return;
    }
    std::uint64_t asset = 0;
    if ((result & 1) == 0 || !guest.Read(block + player.cells.asset, &asset, sizeof asset) ||
        asset == 0) {
        player.assets[player.name] = 0;
        player.missing_ms[player.name] = player.search_ms;  // owner5c U2: looked for again after kMissingRetryMs
        ReportEffect(player, who, say, player.name,
                     "not started (not in this body's effect user; looked for again in 5 s)");
        if (debug) {
            say(who + ": the " + std::string(player.cells.what) + " '" + player.name + "' is not in its " +
                player.cells.what + " user");
        }
        return;
    }
    player.assets[player.name] = asset;
    player.missing_ms.erase(player.name);
    player.found = true;  // it plays as the next call
}

// --- Row 316: her Navi's red ------------------------------------------------------------------------------------

bool IsNaviRed(std::string_view slot_command) {
    // The slot keeps the command's name; its clip's name is accepted too (which one the slot holds is not proven).
    return slot_command == kNaviRedCommand || slot_command == kNaviRedKey;
}

std::optional<EffectOut> NaviRedSender::Step(bool red, std::uint64_t now_ms) {
    if (red) {
        if (sent_ && now_ms >= sent_ms_ && now_ms - sent_ms_ < kNaviRedRepeatMs) {
            return std::nullopt;
        }
        sent_ = true;
        sent_ms_ = now_ms;
        return EffectOut{std::string(kNaviRedKey), false, kNaviPiece};
    }
    if (!sent_) {
        return std::nullopt;
    }
    sent_ = false;
    return EffectOut{std::string(kNaviRedKey), true, kNaviPiece};
}

void NoteOurNaviRed(bool red, std::uint64_t now_ms) {
    std::lock_guard lock(CaughtMutex());
    static NaviRedSender sender;  // under CaughtMutex
    if (auto out = sender.Step(red, now_ms)) {
        if (CaughtEffects().size() < kCaughtMax) {
            CaughtEffects().push_back(std::move(*out));
        } else if (!out->end) {
            sender = NaviRedSender{};  // not kept: the start goes again next time
        }
    }
}

void HeardNaviRed(NaviRed& red, bool end, std::uint64_t now_ms) {
    red.until_ms = end ? 0 : now_ms + kNaviRedHoldMs;
}

namespace {
template <typename T>
bool GuestValue(CoopPuppet::Guest& guest, std::uint64_t at, T& out) {
    return guest.Read(at, &out, sizeof out);
}
}  // namespace

std::uint64_t AsController(CoopPuppet::Guest& guest, std::uint64_t actor) {
    std::uint64_t at = actor;
    for (const std::uint64_t step : CoopPuppet::addr::kControllerPath) {
        std::uint64_t next = 0;
        if (at == 0 || !GuestValue(guest, at + step, next) || next == 0) {
            return 0;
        }
        at = next;
    }
    return at;
}

std::int32_t PartialSlot(CoopPuppet::Guest& guest, std::uint64_t controller, std::string_view partial) {
    std::uint64_t res = 0, r = 0, file = 0, names = 0;
    std::uint32_t commands = 0, pool = 0;
    std::int32_t count = 0;
    if (controller == 0 || !GuestValue(guest, controller + addr::kAsResource, res) || res == 0 ||
        !GuestValue(guest, res + addr::kAsResourceInner, r) || r == 0 || !GuestValue(guest, r + addr::kAsFile, file) ||
        file == 0 || !GuestValue(guest, file + addr::kAsbCommandCount, commands) ||
        !GuestValue(guest, file + addr::kAsbPartialCount, count) || !GuestValue(guest, file + addr::kAsbPool, pool) ||
        !GuestValue(guest, r + addr::kAsPartials, names) || names == 0) {
        return -1;
    }
    if (commands == 0) {
        return -2;  // the game's own Dm_Npc_Navi file: nothing to play
    }
    for (std::int32_t i = 0; i < count && i < 16; ++i) {
        std::int32_t offset = 0;
        if (!GuestValue(guest, names + 16u * static_cast<std::uint64_t>(i), offset)) {
            return -1;
        }
        std::array<char, 32> text{};
        const std::uint64_t at = file + pool + static_cast<std::uint64_t>(static_cast<std::int64_t>(offset));
        if (!guest.Read(at, text.data(), partial.size() + 1)) {
            continue;
        }
        if (std::string_view(text.data(), partial.size()) == partial && text[partial.size()] == '\0') {
            return i;
        }
    }
    return -1;
}

std::optional<CoopPuppet::Call> NaviRedNext(NaviRed& red, CoopPuppet::Guest& guest, std::uint64_t main_base,
                                            std::uint64_t fairy, std::uint64_t block, std::uint64_t now_ms) {
    if (fairy != red.fairy) {
        red.fairy = fairy;
        red.shown = false;  // a new fairy (or none): her AS plays no red
        red.unable = 0;
    }
    const bool want = now_ms < red.until_ms;
    if (fairy == 0 || main_base == 0 || block == 0 || want == red.shown || fairy == red.unable) {
        return std::nullopt;
    }
    const std::uint64_t controller = AsController(guest, fairy);
    const std::int32_t slot = PartialSlot(guest, controller, kNaviRedPartial);
    if (slot == -2) {
        red.unable = fairy;  // the game's own file (no commands): the red cannot show on her, not asked again
        return std::nullopt;
    }
    if (slot < 0) {
        return std::nullopt;  // not readable yet (a fairy being made) or no such partial: asked again next frame
    }
    CoopPuppet::Call c;
    if (want) {
        std::array<char, 0x20> name{};
        std::memcpy(name.data(), kNaviRedCommand.data(), kNaviRedCommand.size());
        const std::uint64_t text = block + block::kNaviRedText;
        // The play request (CoopPuppet::block::kPlayRequest's layout): +0 actor, +8 name, +0x10 slot, +0x14 rate,
        // +0x18 and +0x1c -1.0, +0x20 skip-if-same (1, as OneShotASPlay's), +0x28 node 0.
        std::array<std::uint8_t, 0x30> request{};
        const float rate = 1.0f, unset = -1.0f;
        std::memcpy(request.data() + 0x00, &fairy, 8);
        std::memcpy(request.data() + 0x08, &text, 8);
        std::memcpy(request.data() + 0x10, &slot, 4);
        std::memcpy(request.data() + 0x14, &rate, 4);
        std::memcpy(request.data() + 0x18, &unset, 4);
        std::memcpy(request.data() + 0x1c, &unset, 4);
        request[0x20] = 1;
        const std::uint64_t at = block + block::kNaviRedRequest;
        if (!guest.Write(text, name.data(), name.size()) || !guest.Write(at, request.data(), request.size())) {
            return std::nullopt;
        }
        c.function = main_base + CoopPuppet::addr::kPlayAs;
        c.x[0] = at;
    } else {
        std::uint8_t b = 0;
        if (!GuestValue(guest, controller + addr::kAsBlendKind, b)) {
            return std::nullopt;
        }
        const std::int32_t kind = b == 1 ? 3 : static_cast<std::int32_t>(static_cast<std::int8_t>(b));
        c.function = main_base + addr::kRemoveAs;
        c.x[0] = controller;
        c.x[1] = static_cast<std::uint32_t>(slot);
        c.x[2] = static_cast<std::uint32_t>(kind);
        c.s0 = -1.0f;  // the controller's own blend
    }
    red.asked = want;
    return c;
}

void NaviRedFinish(NaviRed& red) {
    red.shown = red.asked;
}

void NaviRedDropped(NaviRed&) {
    // shown is unchanged: the next Next asks again.
}

} // namespace CoopLinkSound

#ifdef LICHII_COOP

#include "common/logging.h"
#include "coop/host/session.hpp"
#include "coop/net/client.hpp"
#include "coop_enemy_sound.h"        // build-sync-net-lanes-0144 P3: our shared enemies' sounds sent here
#include "coop_native_guard.h"       // design-fix-coop-sfx-dropout: the copies' refused event asks
#include "coop_pause_world_mode.h"   // design-fix-coop-sfx-dropout: World runs in force (the kept count's n/a)

namespace CoopLinkSound {

void Frame(coop::host::Session* session, std::uint64_t now_ms) {
    static Limiter limiter;  // the frame's thread only
    static std::uint64_t sent = 0;
    static std::uint64_t dropped = 0;
    for (const auto& line : TakeProbeLines()) {
        LOG_INFO(Core, "{}", line);
    }
    for (const auto& line : TakeFormLines()) {  // design-form-sound: what our form body and the copies emit
        LOG_INFO(Core, "{}", line);
    }
    if (const auto line = TakeEffectCountLine()) LOG_INFO(Core, "{}", *line);  // fix-puppet-link-effects-0144
    // design-fix-coop-sfx-dropout phase 1: the count line while co-op is live (a copy listed in the window).
    static bool live = false;  // the frame's thread only
    if (session != nullptr) {
        // A session's start: the copies' refusals noted before it (an earlier session's last partial window) are
        // not this session's A.
        if (!std::exchange(live, true)) CoopNativeGuard::TakeRefusedWindow();
        if (const auto line = SoundCountDue(now_ms, CoopPauseWorldMode::InForce(), [] {
                return CoopNativeGuard::TakeRefusedWindow();
            })) {
            LOG_INFO(Core, "{}", *line);
        }
    } else if (std::exchange(live, false)) {
        ResetSoundCounts();  // a session's end: the next one starts its own window
    }
    std::vector<std::string> names = TakeCaught();
    std::vector<EffectOut> effects = TakeCaughtEffects();
    std::vector<std::string> navi_voices = TakeCaughtNaviVoices();
    // build-sync-net-lanes-0144 P3: our shared enemies' sounds (ENEMY_SOUND), their replays' notes, a count line.
    std::vector<CoopEnemySound::Out> enemy = CoopEnemySound::TakeCaught();
    for (const auto& line : CoopEnemySound::TakeNotes()) {
        LOG_INFO(Core, "{}", line);
    }
    static std::uint64_t enemy_sent = 0;
    static std::uint64_t enemy_line_ms = 0;
    if (now_ms - std::min(now_ms, enemy_line_ms) >= 30000) {
        enemy_line_ms = now_ms;
        const CoopEnemySound::Counts n = CoopEnemySound::CountsNow();
        static std::uint64_t said = 0;
        if (n.caught + n.heard + enemy_sent != said) {
            said = n.caught + n.heard + enemy_sent;
            LOG_INFO(Core,
                     "coop: enemy sounds: caught {}, sent {}, heard {}, played {}, already the copy's own {}, copy's own "
                     "answered {}, no copy {}, not in its user {}, stale {}, stopped {}",
                     n.caught, enemy_sent, n.heard, n.played, n.same, n.answered, n.no_copy, n.missing, n.stale,
                     n.stopped);
        }
    }
    if (session == nullptr) {
        CoopEnemySound::Reset(true);  // co-op idle: nothing shared, nothing waits (replays playing still stop)
    }
    if ((names.empty() && effects.empty() && navi_voices.empty() && enemy.empty()) || session == nullptr) {
        return;
    }
    static CoopEnemySound::Limiter enemy_limiter;  // the frame's thread only
    static Limiter navi_limiter;  // the frame's thread only: her voice has its own (a call never takes the Link's)
    static std::uint64_t navi_sent = 0;
    static Limiter effect_limiter;  // the frame's thread only; an end always goes (one per start)
    static std::uint64_t effects_sent = 0;
    session->with_client([&](coop::net::Client& c) {
        static std::set<std::pair<std::uint8_t, std::string>> held_back;  // owner5b U5: first hold-back per key
        for (auto& e : effects) {
            if (!e.end && !effect_limiter.Allow(e.name, now_ms)) {
                if (held_back.size() < 64 && held_back.emplace(e.piece, e.name).second) {
                    LOG_INFO(Core, "coop: link effect '{}'{} held back by the rate limit (first time)", e.name,
                             e.piece != 0 ? " of held piece " + std::to_string(e.piece - 1) : std::string());
                }
                continue;
            }
            // The first ones, then every 200th: enough to see it work, no spam (the probe: every one, for the tests).
            if (++effects_sent <= 20 || effects_sent % 200 == 0 || g_probe.load(std::memory_order_relaxed)) {
                LOG_INFO(Core, "coop: link effect '{}'{}{} sent ({} sent)", e.name, e.end ? " end" : "",
                         e.piece != 0 ? " of held piece " + std::to_string(e.piece - 1) : std::string(), effects_sent);
            }
            c.send(coop::protocol::LinkEffect{coop::protocol::kPlayerSelf,
                                              e.end ? coop::protocol::kLinkEffectEnd : std::uint8_t{0},
                                              std::move(e.name), e.piece});
        }
        for (auto& name : names) {
            if (!limiter.Allow(name, now_ms)) {
                ++dropped;
                continue;
            }
            // The first ones, then every 500th: enough to see it work, no spam.
            if (++sent <= 5 || sent % 500 == 0) {
                LOG_INFO(Core, "coop: link sound '{}' sent ({} sent, {} held back by the rate limit)", name,
                         sent, dropped);
            }
            c.send(coop::protocol::LinkSound{coop::protocol::kPlayerSelf, std::move(name)});
        }
        for (auto& name : navi_voices) {
            if (!navi_limiter.Allow(name, now_ms)) {
                continue;
            }
            if (++navi_sent <= 10 || navi_sent % 200 == 0) {
                LOG_INFO(Core, "coop: navi voice '{}' sent ({} sent)", name, navi_sent);
            }
            c.send(coop::protocol::LinkSound{coop::protocol::kPlayerSelf, std::move(name), kNaviPiece});
        }
        for (auto& e : enemy) {
            if (!enemy_limiter.Allow(e, now_ms)) {
                continue;
            }
            if (++enemy_sent <= 10 || enemy_sent % 500 == 0) {
                LOG_INFO(Core, "coop: enemy sound '{}' sent ({} sent)", e.name, enemy_sent);
            }
            c.send(coop::protocol::EnemySound{coop::protocol::kPlayerSelf, e.id, std::move(e.name)});
        }
    });
}

} // namespace CoopLinkSound

#endif // LICHII_COOP
