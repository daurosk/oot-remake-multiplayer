// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_link_sound.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstring>
#include <iterator>
#include <mutex>
#include <set>
#include <utility>

#include "coop/protocol/messages.hpp"
#include "coop_puppet.h"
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
static_assert(block::kNaviRedEnd <= CoopPuppet::block::kThirdLink);  // the third-game hold's cells (lift-model-b) follow her Navi's

namespace {

std::atomic<std::uint64_t> g_our_user{0};
std::atomic<std::uint64_t> g_our_effect_user{0};
std::array<std::atomic<std::uint64_t>, kPieces> g_our_piece_users{};
std::atomic<std::uint64_t> g_our_navi_user{0};
std::atomic<bool> g_probe{false};

std::mutex& CaughtMutex() {
    static std::mutex m;
    return m;
}
std::vector<std::string>& Caught() {  // under CaughtMutex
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

} // namespace

void SetOurUser(std::uint64_t user) {
    g_our_user.store(user, std::memory_order_relaxed);
}

std::uint64_t OurUser() {
    return g_our_user.load(std::memory_order_relaxed);
}

void SetOurEffectUser(std::uint64_t user) {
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

std::uint64_t OurPieceEffectUser(std::size_t slot) {
    return slot < kPieces ? g_our_piece_users[slot].load(std::memory_order_relaxed) : 0;
}

void SetOurNaviEffectUser(std::uint64_t user) {
    g_our_navi_user.store(user, std::memory_order_relaxed);
}

std::uint64_t OurNaviEffectUser() {
    return g_our_navi_user.load(std::memory_order_relaxed);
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
        if (CaughtEffects().size() < kCaughtMax) {
            CaughtEffects().push_back(EffectOut{std::move(name), false, 0});  // the same start again (not Started)
        }
    }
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
    if (user == 0 || (!probe && user != ours && user != our_effects && piece == 0)) {
        return false;  // nearly every call: not our Link
    }
    std::string name = NameAt(asset_cell, read);
    std::lock_guard lock(CaughtMutex());
    if (probe) {
        auto& seen = ProbeSeen();
        if (seen.size() < kProbePairsMax && seen.emplace(user, name).second) {
            const std::string owner = OwnerOf(user, read);
            ProbeLines().push_back("coop: sound probe: user " + Hex(user) +
                                   (user == ours ? " (our Link)" : user == our_effects ? " (our Link's effects)"
                                    : piece == kNaviPiece ? std::string(" (our Navi)")
                                    : piece != 0 ? " (our Link's held piece " + std::to_string(piece - 1) + ")" : "") +
                                   (owner.empty() ? std::string() : " of '" + owner + "'") + " emits '" +
                                   (name.empty() ? std::string("?") : name) + "'");
        }
    }
    if ((user == our_effects || piece != 0) && user != ours) {
        // Our Link's effect (row 310), or one of a piece it holds (the sword trail): sent as LINK_EFFECT, and
        // watched for its end on that user.
        if (name.empty() || CaughtEffects().size() >= kCaughtMax) {
            return false;
        }
        OurEnds(piece).Started(name, SteadyMs());
        CaughtEffects().push_back(EffectOut{std::move(name), false, piece});
        return true;
    }
    if (user != ours || name.empty() || OwnOnly(name)) {
        return false;  // OwnOnly: only this player hears it (row 163)
    }
    auto& caught = Caught();
    if (caught.size() >= kCaughtMax) {
        return false;
    }
    caught.push_back(std::move(name));
    return true;
}

std::vector<std::string> TakeCaught() {
    std::lock_guard lock(CaughtMutex());
    return std::exchange(Caught(), {});
}

void SetProbe(bool on) {
    g_probe.store(on, std::memory_order_relaxed);
}

std::vector<std::string> TakeProbeLines() {
    std::lock_guard lock(CaughtMutex());
    return std::exchange(ProbeLines(), {});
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

bool AnswerFormEmit(std::uint64_t user, std::uint64_t asset_cell, const Read& read) {
    if (!OurLinkUser(user)) {
        return false;  // nearly every call: one compare per user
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
    if (sent_ms_.size() >= kSendPerSecond) {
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
    if (actor != player.actor || user != player.user) {
        // Made again (or its user changed): the assets found belong to the old user.
        player.actor = actor;
        player.user = user;
        player.assets.clear();
        player.missing_said = false;
        player.found = false;
        player.started = {};  // the old puppet's sounds went with it
        player.carried.clear();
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
                return Kill(player, main_base, block, i);  // the sender's game no longer plays it
            }
        }
    }
    if (const auto old = Expired(player, now_ms)) {
        return Kill(player, main_base, block, *old);  // not counted in the budget: it starts nothing
    }
    if (player.heard.Empty() && !player.found) {
        return std::nullopt;
    }
    if (user == 0) {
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
        // not in its user: dropped (said once when looked for)
    }
    if (!sound) {
        return std::nullopt;
    }
    const auto known = player.assets.find(sound->name);
    if (known != player.assets.end() && AlreadyPlaying(playing(), sound->name)) {
        return std::nullopt;  // its own animation started it: not twice
    }
    if (!budget.Take(now_ms)) {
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
            return std::nullopt;
        }
        c.function = main_base + addr::kSearchAsset;
        c.x[0] = accessor;
        c.x[1] = block + player.cells.asset;
        c.x[2] = block + player.cells.text;
        player.pending = Player::Step::search;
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
        const bool missing = asset != player.assets.end() && asset->second == 0;  // not in this body's user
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
    if (done != Player::Step::search) {
        return;
    }
    std::uint64_t asset = 0;
    if ((result & 1) == 0 || !guest.Read(block + player.cells.asset, &asset, sizeof asset) ||
        asset == 0) {
        player.assets[player.name] = 0;
        if (debug) {
            say(who + ": the " + std::string(player.cells.what) + " '" + player.name + "' is not in its " +
                player.cells.what + " user");
        }
        return;
    }
    player.assets[player.name] = asset;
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
    std::vector<std::string> names = TakeCaught();
    std::vector<EffectOut> effects = TakeCaughtEffects();
    if ((names.empty() && effects.empty()) || session == nullptr) {
        return;
    }
    static Limiter effect_limiter;  // the frame's thread only; an end always goes (one per start)
    static std::uint64_t effects_sent = 0;
    session->with_client([&](coop::net::Client& c) {
        for (auto& e : effects) {
            if (!e.end && !effect_limiter.Allow(e.name, now_ms)) {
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
    });
}

} // namespace CoopLinkSound

#endif // LICHII_COOP
