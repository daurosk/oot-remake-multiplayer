// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_dbno_body.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <numbers>
#include <utility>

namespace CoopDbno::Body {

namespace {
// "Crawl (234)" for the log (the offline graders match these).
std::string Named(std::int32_t v) {
    return std::string(VerbName(v)) + " (" + std::to_string(v) + ")";
}
}  // namespace

// --- Raising ---

void Raising::Start(std::int32_t to, std::uint64_t now_us) noexcept {
    to_.store(to, std::memory_order_release);
    since_us_ = now_us == 0 ? 1 : now_us;
}

std::optional<std::int32_t> Raising::Frame(std::optional<std::int32_t> life, std::uint64_t now_us) noexcept {
    const std::int32_t to = to_.load(std::memory_order_acquire);
    if (to < 0 || since_us_ == 0) {
        return std::nullopt;
    }
    if (life && *life >= to) {
        Drop();  // the step took it (or something raised it further)
        return std::nullopt;
    }
    if (now_us < since_us_ + kHealWaitUs) {
        return std::nullopt;
    }
    Drop();
    return to;
}

void Raising::Drop() noexcept {
    to_.store(-1, std::memory_order_release);
    since_us_ = 0;
}

// --- The adult's lying pose ---

bool Riding(std::string_view c) {
    const auto starts = [c](std::string_view p) { return c.substr(0, p.size()) == p; };
    return starts("Horse") || starts("AimHorse") || starts("Rideon") || starts("RideOn") || c == "DismountHorse";
}

bool CrawlCommand(std::string_view c) {
    // Read from AS/Player_Child.root.asb (471 commands): none is named Tunnel* or Crawl*. The crawl's clips
    // are played by three commands: `Crouch` (its root node is the Tunnel_Wait clip itself),
    // `CrouchLockOnMove` (Tunnel_St, Tunnel_Move_F) and `CrouchLockOnMoveEnd` (Tunnel_Ed, Tunnel_Ed_B).
    // (Issue 337, 0.11.13: Tunnel* / Crawl* were guessed here, so a crawl that ran was never seen and its
    // slot was given back to the game's Wait 30 frames after it started.)
    return c == "Crouch" || c == "CrouchLockOnMove" || c == "CrouchLockOnMoveEnd";
}

std::optional<AnchorSpot> AnchorFor(bool lying, bool event, bool adult, const std::array<float, 3>& link,
                                    const CoopPuppet::Mat3& rows) {
    if (!lying || event || adult) {
        return std::nullopt;
    }
    // His front on the ground: the rotation's +Z column, flat.
    float fx = rows[2], fz = rows[8];
    const float len = std::sqrt(fx * fx + fz * fz);
    if (!std::isfinite(len) || len < 1e-4f || !std::isfinite(link[0]) || !std::isfinite(link[1]) ||
        !std::isfinite(link[2])) {
        return std::nullopt;
    }
    fx /= len;
    fz /= len;
    AnchorSpot spot;
    spot.position = {link[0] + fx * kAnchorAhead, link[1], link[2] + fz * kAnchorAhead};
    // Facing him: +Z = -front. A turn about Y by yaw maps +Z to (sin, 0, cos).
    const float s = -fx, c = -fz;
    spot.rotation = {c, 0, s, 0, 1, 0, -s, 0, c};
    return spot;
}

namespace {
std::mutex g_anchor_mutex;
std::optional<AnchorSpot> g_anchor;
std::uint32_t g_anchor_downs = 0;
std::uint32_t g_anchor_live = 0;  // the down whose anchor the copy director made a live actor
}  // namespace

void SetAnchor(std::optional<AnchorSpot> spot) {
    std::lock_guard lock(g_anchor_mutex);
    if (spot) {
        spot->down = g_anchor ? g_anchor->down : ++g_anchor_downs;
    }
    g_anchor = spot;
}

std::optional<AnchorSpot> Anchor() {
    std::lock_guard lock(g_anchor_mutex);
    return g_anchor;
}

void AnchorLive(std::uint32_t down) {
    std::lock_guard lock(g_anchor_mutex);
    g_anchor_live = down;
}

bool AnchorReady() {
    std::lock_guard lock(g_anchor_mutex);
    return g_anchor && g_anchor->down != 0 && g_anchor->down == g_anchor_live;
}

std::uint64_t ReadAsController(CoopPuppet::Guest& guest, std::uint64_t actor) {
    std::uint64_t at = actor;
    for (const std::uint64_t step : CoopPuppet::addr::kControllerPath) {
        std::uint64_t next = 0;
        if (at == 0 || !guest.Read(at + step, &next, sizeof next) || next == 0) {
            return 0;
        }
        at = next;
    }
    return at;
}

std::optional<AsSlot> ReadSlot0(CoopPuppet::Guest& guest, std::uint64_t actor) {
    namespace pa = CoopPuppet::addr;
    const std::uint64_t at = ReadAsController(guest, actor);
    if (at == 0) {
        return std::nullopt;
    }
    std::int32_t count = 0;
    std::uint64_t slots = 0, slot = 0, text = 0;
    if (!guest.Read(at + pa::kSlotCount, &count, sizeof count) || count < 1 ||
        !guest.Read(at + pa::kSlots, &slots, sizeof slots) || slots == 0 ||
        !guest.Read(slots, &slot, sizeof slot) || slot == 0 ||
        !guest.Read(slot + pa::kSlotName, &text, sizeof text) || text == 0) {
        return std::nullopt;
    }
    AsSlot out;
    std::array<char, 64> name{};
    if (!guest.Read(text, name.data(), name.size() - 1) || !guest.Read(slot + pa::kSlotFrame, &out.frame, sizeof out.frame) ||
        !guest.Read(slot + addr::kAsSlotRate, &out.rate, sizeof out.rate) || !std::isfinite(out.frame) ||
        !std::isfinite(out.rate)) {
        return std::nullopt;
    }
    out.name.assign(name.data(), strnlen(name.data(), name.size()));
    return out;
}

namespace {
// Our Link's Player work [[actor+0x270]+0x358] (the x0 of the game's move + turn, main+0x2e78250), or 0.
std::uint64_t ReadWork(CoopPuppet::Guest& guest, std::uint64_t actor) {
    std::uint64_t parts = 0, work = 0;
    if (actor == 0 || !guest.Read(actor + addr::kActorComponents, &parts, sizeof parts) || parts == 0 ||
        !guest.Read(parts + addr::kComponentWork, &work, sizeof work)) {
        return 0;
    }
    return work;
}
}  // namespace

std::optional<std::uint32_t> ReadDoAction(CoopPuppet::Guest& guest, std::uint64_t actor) {
    std::uint64_t parts = 0, work = 0;
    std::uint32_t action = 0;
    if (actor == 0 || !guest.Read(actor + addr::kActorComponents, &parts, sizeof parts) || parts == 0 ||
        !guest.Read(parts + addr::kComponentWork, &work, sizeof work) || work == 0 ||
        !guest.Read(work + addr::kWorkDoAction, &action, sizeof action)) {
        return std::nullopt;
    }
    return action;
}

std::optional<AttentionRange> ReadAttention(CoopPuppet::Guest& guest, std::uint64_t actor) {
    std::uint64_t parts = 0, recv = 0, list = 0;
    AttentionRange r;
    if (actor == 0 || !guest.Read(actor + addr::kActorComponents, &parts, sizeof parts) || parts == 0 ||
        !guest.Read(parts + attn::kComponentReceiver, &recv, sizeof recv) || recv == 0 ||
        !guest.Read(recv + attn::kMode, &r.mode, sizeof r.mode) ||
        !guest.Read(recv + attn::kCount, &r.count, sizeof r.count) ||
        !guest.Read(recv + attn::kStart, &r.start, sizeof r.start) ||
        !guest.Read(recv + attn::kEnd, &r.end, sizeof r.end) || !guest.Read(recv + attn::kList, &list, sizeof list)) {
        return std::nullopt;
    }
    for (std::size_t i = 0; r.end == -1 && i < attn::kEndMoreSlots; ++i) {
        if (!guest.Read(recv + attn::kEndMore + 4 * i, &r.end, sizeof r.end)) {
            return std::nullopt;
        }
    }
    if (r.end == -1) {
        r.end = r.count;
    }
    const std::int32_t n = std::clamp<std::int32_t>(r.count, 0, static_cast<std::int32_t>(attn::kMaxEntries));
    for (std::int32_t i = 0; list != 0 && i < n; ++i) {
        std::uint64_t entry = 0, record = 0;
        std::uint16_t flags = 0;
        std::uint32_t type = 0;
        const bool ok = guest.Read(list + 8 * static_cast<std::uint64_t>(i), &entry, sizeof entry) && entry != 0 &&
                        guest.Read(entry, &record, sizeof record) && record != 0 &&
                        guest.Read(record + attn::kRecordFlags, &flags, sizeof flags) && (flags & 1) != 0 &&
                        guest.Read(record + attn::kRecordActionType, &type, sizeof type);
        r.types.push_back(ok ? static_cast<std::int64_t>(type) : -1);
    }
    return r;
}

std::string DescribeAttention(const AttentionRange& r) {
    std::string s = "mode " + std::to_string(r.mode) + ", " + std::to_string(r.count) + " targets, pick range [" +
                    std::to_string(r.start) + ", " + std::to_string(r.end) + "):";
    for (std::size_t i = 0; i < r.types.size(); ++i) {
        s += " " + std::to_string(i) + ":" + std::to_string(r.types[i]);
        if (r.types[i] == addr::kDoActionCrawl) {
            s += "(anchor?)";
        }
    }
    return s;
}

std::optional<std::uint64_t> CrawlEntry(const GuestRead& read, std::uint64_t receiver) {
    std::int32_t count = 0;
    std::uint64_t list = 0;
    if (receiver == 0 || !read(receiver + attn::kCount, &count, sizeof count) || count < 1 ||
        !read(receiver + attn::kList, &list, sizeof list) || list == 0) {
        return std::nullopt;
    }
    const std::int32_t n = std::min(count, kPickEntries);
    for (std::int32_t i = 0; i < n; ++i) {
        const std::uint64_t slot = list + 8 * static_cast<std::uint64_t>(i);
        std::uint64_t at = 0, record = 0;
        std::uint16_t flags = 0;
        std::uint32_t type = 0;
        // (the pick returns the entry, x8 = [[recv+0x30] + 8 i] (L_7100206e48); its callers read [x0] -> the record)
        if (read(slot, &at, sizeof at) && at != 0 && read(at, &record, sizeof record) && record != 0 &&
            read(record + attn::kRecordFlags, &flags, sizeof flags) && (flags & 1) != 0 &&
            read(record + attn::kRecordActionType, &type, sizeof type) && type == addr::kDoActionCrawl) {
            return at;
        }
    }
    return std::nullopt;
}

// --- Crawl ---

void Crawl::StepOffer(CoopPuppet::Guest& guest) {
    // (the lock is held) Issue 337. The game's crawl starts only when the game itself offers it: the
    // attention receiver has taken the CrawlAnchor as its target and the do action reads Crawl. A live anchor
    // is not enough (asked in the frame it appeared, the Crawl was taken and nothing crawled).
    const bool ours = want_.lying && !want_.event && !want_.adult && want_.actor != 0 && Anchor().has_value();
    // Row 337 root fix: the receiver PickCrawl answers for, read each frame of the down ([actor+0x270]+0x158); none
    // while up, in an event, adult or with no anchor wanted.
    std::uint64_t parts = 0, receiver = 0;
    if (!ours || !guest.Read(want_.actor + addr::kActorComponents, &parts, sizeof parts) || parts == 0 ||
        !guest.Read(parts + attn::kComponentReceiver, &receiver, sizeof receiver)) {
        receiver = 0;
    }
    if (pick_receiver_.exchange(receiver, std::memory_order_acq_rel) != receiver && receiver == 0) {
        pick_noted_ = false;
        pick_none_noted_ = false;
    }
    if (!want_.lying) {
        offers_seen_.clear();
        false_starts_ = 0;
        start_reads_ = 0;
        lie_ = false;
        lie_no_offer_ = false;
        late_offers_ = 0;
        crawl_ran_ = false;
        crawl_frames_ = 0;
        offer_waits_ = 0;
    }
    if (ours && lie_ && lie_no_offer_ && !crawl_ran_ && late_offers_ < kMaxLateOffers && AnchorReady()) {
        // downed-move-0130: laid down only because no offer came, and the game offers Crawl now (the anchor got into
        // the receiver's list late): the slot is the game's again for one frame (as a false start), then Crawl is
        // asked on this offer (Next). Our Crawl is still the BSA's verb, and asking it again would not enter the crawl.
        const std::optional<std::uint32_t> late = ReadDoAction(guest, want_.actor);
        if (late && *late == addr::kDoActionCrawl) {
            ++late_offers_;
            ++counts_.late_offers;
            lie_ = lie_no_offer_ = false;
            crawling_ = false;
            awaits_offer_ = true;  // (the next StepOffer reads the offer and lets Next ask)
            offer_waits_ = 0;
            start_reads_ = 0;
            asks_ = 0;
            next_ask_ms_ = 0;
            Note("our downed Link: the game offers Crawl late (its do action is " + std::to_string(*late) +
                 "): the lying pose is let go and Crawl is asked on the offer");
            return;
        }
    }
    if (!ours || crawling_) {
        awaits_offer_ = false;  // (no anchor wanted: asked as before; taken: StepPose watches slot 0)
        return;
    }
    if (!lie_ && false_starts_ >= kMaxFalseStarts) {
        LieDown("the game's crawl did not start " + std::to_string(kMaxFalseStarts) + " times");
    }
    if (lie_) {
        awaits_offer_ = false;  // part 2: Crawl is asked as for an adult; StepPose lays him down
        return;
    }
    const std::optional<std::uint32_t> action = AnchorReady() ? ReadDoAction(guest, want_.actor) : std::nullopt;
    const bool offered = action && *action == addr::kDoActionCrawl;
    if (offered && awaits_offer_) {
        Note("our downed Link: the game offers Crawl (its do action is " + std::to_string(*action) + "): Crawl asked");
    } else if (!offered && action && offers_seen_.size() < 8 &&
               std::find(offers_seen_.begin(), offers_seen_.end(), *action) == offers_seen_.end()) {
        offers_seen_.push_back(*action);
        Note("our downed Link: the game's do action is " + std::to_string(*action) + ", not Crawl (" +
             std::to_string(addr::kDoActionCrawl) + "): Crawl waits for the game's offer");
    }
    awaits_offer_ = !offered;
    if (offered) {
        offer_waits_ = 0;
    } else if (++offer_waits_ >= kOfferWaitReads) {
        const auto range = ReadAttention(guest, want_.actor);
        Note("our downed Link: the game's attention receiver: " +
             (range ? DescribeAttention(*range) : std::string("not read")));
        LieDown("the game offered no Crawl in " + std::to_string(kOfferWaitReads) + " frames");
        lie_no_offer_ = lie_;
        awaits_offer_ = false;
    }
}

void Crawl::LieDown(std::string why) {
    if (std::exchange(lie_, true)) {
        return;
    }
    ++counts_.lie_downs;
    Note("our downed Link: " + std::move(why) + ": the game's AS '" + std::string(kChildLyingPose) +
         "' (Tunnel_Wait, its lying wait) is held on slot 0 for the rest of this down");
}

bool Crawl::LaidDown() const {
    std::lock_guard lock(mutex_);
    return lie_;
}

bool Crawl::UpWatching() const {
    std::lock_guard lock(mutex_);
    return up_watch_ != 0;
}

void Crawl::UpHolds() {
    // (the lock is held) Row 329: the settle frame after up. Each of these is let go by its own step the frame he is
    // up (Want, StepPose, StepSteer, Step); one still set here kept a game function answering for a Link who is up.
    std::string left;
    const auto mark = [&left](bool on, const char* what) {
        if (on) {
            left += left.empty() ? what : std::string(", ") + what;
        }
    };
    const bool held = held_actor_.load(std::memory_order_acquire) != 0;
    const bool turn = turn_actor_.load(std::memory_order_acquire) != 0;
    const bool pick = pick_receiver_.load(std::memory_order_acquire) != 0;
    const bool steer = steer_work_.load(std::memory_order_acquire) != 0;
    mark(held, "the held pose (SkipPlay)");
    mark(turn, "the crawl's turn (TurnAxis)");
    mark(pick, "the Crawl pick (PickCrawl)");
    mark(steer, "the steer (SkipMove)");
    mark(camera_actor_ != 0 || CameraWant() != 0, "the Crawl camera bit (taken off by StepPose)");
    mark(shield_.on_at != 0, "the invincibility key (taken out by its step)");
    mark(unseen_.on_at != 0, "the unseen key (taken out by its step)");
    if (left.empty()) {
        return;
    }
    ++counts_.up_holds;
    Note("after getting up: still set from the down: " + left);
    if (held) {
        SetHeld(nullptr, 0);
    }
    pick_receiver_.store(0, std::memory_order_release);
    turn_actor_.store(0, std::memory_order_release);
    if (steer) {
        ReleaseMover();
    }
}

std::optional<CoopPuppet::Call> Crawl::UpWatch(CoopPuppet::Guest& guest, std::uint64_t main_base) {
    // (the lock is held; the block exists; our Link's BSA and slot are known) Row 329 (kUpWatchReads).
    if (up_watch_ == 0 || want_.lying || std::exchange(up_tried_, true)) {
        return std::nullopt;  // (once a frame: Next runs again after each call)
    }
    --up_watch_;
    if (++up_reads_ == kUpSettleReads) {
        UpHolds();
    }
    if (up_reads_ < up_next_fix_) {
        return std::nullopt;
    }
    std::int32_t now = 0;
    namespace ba = CoopBossNative::addr;
    if (slot_ < 0 || static_cast<std::size_t>(slot_) >= ba::kBsaActionSlots ||
        !guest.Read(ba::ActionVerbAt(want_.bsa, static_cast<std::size_t>(slot_)), &now, sizeof now)) {
        up_watch_ = 0;
        up_clear_ = false;
        Note("after getting up: our Link's main action could not be read: not watched");
        return std::nullopt;
    }
    if (now != verb::kCrawl) {
        if (up_fixes_ > 0) {
            Note("after getting up: our Link's main action is " + std::to_string(now) +
                 " now: the Crawl left from the down is cleared");
        }
        up_watch_ = 0;
        up_clear_ = false;
        return std::nullopt;
    }
    if (!up_ours_) {
        // A child's game crawl at the up: its own (its room check is the game's again), it ends where he fits.
        up_watch_ = 0;
        return std::nullopt;
    }
    if (up_fixes_ >= kUpFixes) {
        Note("after getting up: our Link's main action is still Crawl (234) after " + std::to_string(up_fixes_) +
             " stand-ups: left to the game");
        up_watch_ = 0;
        up_clear_ = false;
        return std::nullopt;
    }
    if (held_back_ && !up_clear_) {
        // The game's own request took the slot this frame (ours would get kSlotBusy): the next frame's is skipped.
        up_clear_ = true;
        return std::nullopt;
    }
    up_clear_ = false;
    ++up_fixes_;
    up_next_fix_ = up_reads_ + kUpFixEveryReads;
    ++counts_.up_leftovers;
    const std::optional<AsSlot> slot = want_.adult && want_.actor != 0 ? ReadSlot0(guest, want_.actor) : std::nullopt;
    const bool pose = slot && AdultLyingCommand(slot->name);  // (held, or the stand-up played from it)
    Note("after getting up: our Link's main action is still our Crawl (234), left from the down: the game's " +
         std::string(VerbName(UpVerb(pose))) + " asked (" + std::to_string(up_fixes_) + " of " +
         std::to_string(kUpFixes) + ")");
    return Ask(guest, UpVerb(pose), main_base);
}

void Crawl::Want(const Wanted& w) {
    std::lock_guard lock(mutex_);
    if (w.lying && !want_.lying) {
        lie_ = false;  // (a new down: the game's crawl is tried first)
        lie_no_offer_ = false;
        late_offers_ = 0;
        crawl_ran_ = false;
        crawl_frames_ = 0;
        offer_waits_ = 0;
    }
    if (w.lying && !want_.lying && !w.adult && Anchor().has_value()) {
        awaits_offer_ = true;  // (until this frame's StepOffer: the game's own verbs are not skipped before it)
    }
    // An adult laid down by kLyingPose gets up through the game's
    // LDamageStandUp: the game's own requests on our slot are skipped from
    // now (Skip), before its own Walk / Wait would take the slot this frame.
    // Only on the Link the pose was held on (a new Link after a reload, a
    // Game Over or a scene's re-entry was never laid down).
    if (want_.lying && !w.lying && !w.event && w.adult && crawling_ && posed_actor_ != 0 &&
        posed_actor_ == w.actor) {
        standing_ = true;
        up_asks_ = 0;
        releases_left_ = kMaxReleases;
    }
    if (w.lying || w.event || w.actor != posed_actor_) {
        standing_ = false;
    }
    // Row 329: the after-up watch (kUpWatchReads) starts on the up of a down in which our Crawl held the slot, on
    // the same Link. Ours unless a child's game crawl runs (not laid down): that crawl gets him up by itself.
    if (want_.lying && !w.lying && crawling_ && w.actor == want_.actor && w.bsa == want_.bsa) {
        up_watch_ = kUpWatchReads;
        up_reads_ = 0;
        up_fixes_ = 0;
        up_next_fix_ = kUpSettleReads;
        up_clear_ = false;
        up_ours_ = w.adult || lie_ || !game_crawl_.load(std::memory_order_acquire);
    } else if (w.lying || w.actor != want_.actor || w.bsa != want_.bsa) {
        up_watch_ = 0;  // (down again, or another Link: a reload, an age change)
        up_clear_ = false;
    }
    if (!w.lying || w.event || w.actor != want_.actor) {
        // Up again, in an event or another Link: the game's plays run from this frame on (an adult's
        // LDamageStandUp plays its own get-up before StepPose runs again).
        SetHeld(nullptr, 0);
        play_noted_ = false;
        pick_receiver_.store(0, std::memory_order_release);  // (the game's own pick from this frame on: its get-up)
        turn_actor_.store(0, std::memory_order_release);  // (the game's own axis from this frame on)
        turn_noted_ = turn_camera_noted_ = false;
        push_.End();
        steer_noted_ = steer_camera_noted_ = still_noted_ = false;
        camera_miss_noted_ = camera_unwrapped_noted_ = false;
        steer_heading_.reset();  // (a new down starts its own heading: crawl-44-turn)
        steer_heading_actor_ = steer_heading_us_ = 0;
        turn_last_us_ = 0;
    }
    if (w.actor != want_.actor) {
        // fix-dbno-world-check-no-work-0144: another Link (remade, or none): our Crawl was taken on the old one, never
        // on this one; its world checks, steer and stand-up are asked again only once ours is taken on him.
        crawling_ = false;
        airborne_ = false;
        world_next_ = kWorldChecks.size();
        world_verb_ = 0;
    }
    if (w.actor != want_.actor || w.bsa != want_.bsa) {
        ForgetAsk();  // (the node is in the old Link's AI tree: learnt again from this one's first Walk / Wait)
    }
    want_ = w;
    bsa_.store(w.bsa, std::memory_order_release);
}

std::optional<std::string> UnseenWhy(bool downed_or_spectating, std::uint8_t status) {
    namespace st = coop::protocol::status;
    if (downed_or_spectating) {
        return std::string("downed");
    }
    if ((status & st::dead) != 0) {
        return std::string("dead");
    }
    if ((status & st::loading) != 0) {
        return std::string("loading");
    }
    if ((status & st::in_cutscene) != 0) {
        return std::string("in their event");
    }
    if ((status & st::in_menu) != 0) {
        return std::string("in a menu");
    }
    if ((status & st::paused) != 0) {
        return std::string("paused");
    }
    static_assert(st::away == (st::paused | st::loading | st::in_cutscene | st::in_menu | st::dead),
                  "UnseenWhy names every away bit");
    return std::nullopt;
}

void Crawl::SetPuppetActor(PuppetActor find, ActorLive live) {
    std::lock_guard lock(mutex_);
    puppet_actor_ = std::move(find);
    actor_live_ = std::move(live);
}

void Crawl::SetRealActor(PuppetActor find) {
    std::lock_guard lock(mutex_);
    real_actor_ = std::move(find);
}

void Crawl::SetGroundOf(GroundOf ground) {
    std::lock_guard lock(mutex_);
    ground_of_ = std::move(ground);
}

std::optional<Crawl::Steer> Crawl::SteerFor(float stick_yaw, float stick_length) {
    if (!std::isfinite(stick_yaw) || !std::isfinite(stick_length) || !(stick_length >= kCrawlTurnDeadZone)) {
        return std::nullopt;
    }
    // (yaw as Pad::camera_yaw and TurnedAxis: x = sin, z = cos; the mover normalises it again)
    Steer s;
    s.dir = {std::sin(stick_yaw), 0.0f, std::cos(stick_yaw)};
    s.speed = kSteerMetresPerS * std::min(stick_length, 1.0f) / 60.0f;
    return s;
}

std::optional<Crawl::Steer> Crawl::SteerAlong(std::optional<std::array<float, 3>>& heading, float stick_yaw,
                                               float stick_length, double dt_s) {
    static constexpr double kPi = 3.14159265358979323846;
    std::optional<Steer> s = SteerFor(stick_yaw, stick_length);
    if (!s) {
        return std::nullopt;  // (the heading stays for the next push)
    }
    if (!heading) {
        heading = s->dir;  // (the first stick of a down: he sets off toward it)
        return s;
    }
    // crawl-44-6 (rc17d: a stick held straight back turned him ~97 degrees instead of backing off): the game's move
    // + turn (main+0x2e78250, main+0x9318e0 / main+0x930b60) always turns his body to the direction it moves him, so
    // a move along -heading swung the body round toward it while the heading stayed: body and heading parted. So every
    // stick off the heading, back too, turns the heading toward the stick at most kCrawlTurnRadPerS a second (a stall
    // counts as kCrawlTurnMaxStepS) and he moves along it: held back, he turns round in a small arc and crawls toward
    // the stick, his body always along his move. (Straight back: the turn's side is the float sign of the angle.)
    const double now = std::atan2(static_cast<double>((*heading)[0]), static_cast<double>((*heading)[2]));
    double delta = std::fmod(static_cast<double>(stick_yaw) - now + kPi, 2.0 * kPi);
    delta = (delta < 0 ? delta + 2.0 * kPi : delta) - kPi;  // (-pi, pi]
    const double step = std::isfinite(dt_s) && dt_s > 0.0
                            ? static_cast<double>(kCrawlTurnRadPerS) * std::min(dt_s, kCrawlTurnMaxStepS)
                            : 0.0;
    const double yaw = now + std::clamp(delta, -step, step);
    heading = std::array<float, 3>{static_cast<float>(std::sin(yaw)), 0.0f, static_cast<float>(std::cos(yaw))};
    s->dir = *heading;
    return s;
}

namespace {
// The turn from one yaw to another, the short way (-pi to pi).
float Between(float from, float to) {
    return std::remainder(to - from, 2.0f * std::numbers::pi_v<float>);
}
// The stick from the camera's ahead, right positive (yaw grows to the left).
float StickSide(const Crawl::Ground& ground) {
    return Between(ground.yaw, ground.view);
}
}  // namespace

void Crawl::Push::Frame(const Ground& now, std::uint64_t now_us, std::uint32_t id) {
    // (the two steps' clocks may be a millisecond apart: his crawl and the held steer)
    if (!on || id != push_id || now_us > last_us + kPushGapUs || last_us > now_us + kPushGapUs) {
        *this = Push{};
        on = true;
        push_id = id;
        stick_start = StickSide(now);
    }
    last_us = now_us;
    stick = StickSide(now);
}

Crawl::Ground Crawl::Push::Steer(const Ground& now, bool keep) {
    if (!keep) {
        kept = false;
        return now;
    }
    if (!kept || std::abs(Between(view_stick, stick)) > kPushTurnRad) {
        kept = true;
        view = now.view;
        view_stick = stick;
    }
    Ground out = now;
    out.view = view;
    out.yaw = Between(stick, view);
    return out;
}

bool Crawl::Push::Turned(float heading, const Ground& now) {
    if (std::exchange(summed, true)) {
        turned += Between(last_heading, heading);
        view_turned += Between(last_view, now.view);
    }
    last_heading = heading;
    last_view = now.view;
    return std::abs(turned) > kSpinRad && !std::exchange(noted, true);
}

// Only child Link's view turns with him (adult Link's stood still in the same play test: his steer stays as it is), and
// only the low crawl view. While the player turns the camera himself he is steered by it, as ever.
bool Crawl::KeepsView() const {
    return !want_.adult && camera_want_.load(std::memory_order_acquire) != 0 &&
           !camera_stick_.load(std::memory_order_relaxed);
}

void Crawl::WorldMoves() {
    airborne_ = true;
    push_.End();
}

void Crawl::NoteSpin() {
    const auto degrees = [](float rad) {
        return std::to_string(std::lround(rad * 180.0f / std::numbers::pi_v<float>));
    };
    Note(std::string("our downed ") + (want_.adult ? "adult" : "child") + " Link turned " + degrees(push_.turned) +
         " degrees in one push of the stick; the camera turned " + degrees(push_.view_turned) +
         " meanwhile; the stick from the camera's ahead (right positive): " + degrees(push_.stick_start) +
         " at the start, " + degrees(push_.stick) + " now");
}

std::optional<CoopPuppet::Call> Crawl::StepSteer(CoopPuppet::Guest& guest, std::uint64_t main_base,
                                                 std::uint64_t now_us) {
    // (the lock is held; the block exists) Rows 44 + 337, patch 0056: our Link held lying is moved and turned along
    // the stick by the game's own main+0x2e78250, once a frame; the wrap skips the game's own mover writes for him
    // meanwhile (SkipMove). The stick let go he is still held: the mover at speed 0, every frame (adult-slide-0130).
    // Once he is not held lying any more, one stop (the mover, speed 0) and the mover is the game's again.
    if (steer_tried_) {
        return std::nullopt;
    }
    steer_tried_ = true;
    const std::uint64_t held = held_actor_.load(std::memory_order_acquire);
    const std::uint64_t was = steer_work_.load(std::memory_order_acquire);
    // (airborne_: a pass verb let through and no ground verb since: the world moves him, the mover is the game's)
    const bool on = held != 0 && held == want_.actor && want_.lying && !want_.event && !riding_ && !airborne_;
    std::optional<Steer> move;
    if (on && !steer_wrapped_.load(std::memory_order_acquire)) {
        if (!std::exchange(steer_unwrapped_noted_, true)) {
            Note("our downed Link held lying: this Hookshot has no mover wrap (patch 0056): he is not moved by the stick");
        }
    } else if (on) {
        if (const auto stick = FreshStick(now_us)) {
            const std::optional<Ground> ground = ground_of_ ? ground_of_(stick->x, stick->y) : std::nullopt;
            if (ground) {
                // crawl-44-turn / crawl-44-6: a stick off his heading (back too) turns him toward it.
                if (held != steer_heading_actor_) {
                    steer_heading_.reset();  // (another held Link: his own heading)
                    steer_heading_actor_ = held;
                    steer_heading_us_ = 0;
                }
                const double dt_s = steer_heading_us_ != 0 && now_us > steer_heading_us_
                                        ? static_cast<double>(now_us - steer_heading_us_) / 1e6
                                        : 0.0;
                push_.Frame(*ground, now_us, push_id_.load(std::memory_order_acquire));
                const Ground on_push = push_.Steer(*ground, KeepsView());
                move = SteerAlong(steer_heading_, on_push.yaw, on_push.length, dt_s);
                if (move) {
                    steer_heading_us_ = now_us == 0 ? 1 : now_us;
                    if (push_.Turned(std::atan2(move->dir[0], move->dir[2]), *ground)) {
                        NoteSpin();
                    }
                } else {
                    push_.End();  // (the stick let go)
                }
            } else if (!std::exchange(steer_camera_noted_, true)) {  // (once a down)
                Note("our downed Link held lying: no camera or stick this frame: he is not moved");
            }
        }
    }
    const std::uint64_t dir_at = block_ + addr::kBlockDir;
    // adult-slide-0130: held lying (with the wrap), his mover is ours every frame. The stick let go, our call is the
    // mover at speed 0 along the direction the block holds: this down's last steer (his body stays as it is), or none
    // yet: zero, the "no wanted move" main+0x9352f0 itself stores for a direction under its length threshold
    // (c_053.cpp L_7100935538). Meanwhile SkipMove skips every game write for his work, so no node of the game's
    // (the adult's Crawl moving him by slot 0's root motion, its walk to a start point, a knock-back) slides him.
    const bool still = on && !move && steer_wrapped_.load(std::memory_order_acquire);
    const std::uint64_t work = move || still ? ReadWork(guest, held) : 0;
    bool dir_ok = false;
    if (move && work != 0) {
        dir_ok = guest.Write(dir_at, move->dir.data(), sizeof move->dir);
    } else if (still && work != 0) {
        static constexpr std::array<float, 3> kNoMove{0.0f, 0.0f, 0.0f};
        const bool kept = steer_heading_ && steer_heading_actor_ == held;  // (the block holds his last steer's)
        dir_ok = kept || guest.Write(dir_at, kNoMove.data(), sizeof kNoMove);
    }
    if (dir_ok) {
        steer_dir_.store(dir_at, std::memory_order_release);
        steer_at_us_.store(now_us == 0 ? 1 : now_us, std::memory_order_release);
        steer_work_.store(work, std::memory_order_release);
        steer_actor_ = held;
        CoopPuppet::Call c;
        c.x[0] = work;
        c.x[1] = dir_at;
        pending_ = Pending::steer;
        if (!move) {
            ++counts_.still_holds;
            if (!std::exchange(still_noted_, true)) {  // (once a down)
                Note(std::string("our downed ") + (want_.adult ? "adult" : "child") +
                     " Link held lying lies still while the stick is let go (his mover at speed 0, main+0x9352f0; "
                     "the game's own mover writes for him skipped, patch 0056)");
            }
            c.function = main_base + addr::kMoverSet;
            c.s0 = 0.0f;
            return c;
        }
        ++counts_.steers;
        if (!std::exchange(steer_noted_, true)) {  // (once a down)
            Note(std::string("our downed ") + (want_.adult ? "adult" : "child") +
                 " Link held lying moves with the stick (the game's move + turn, main+0x2e78250; its own mover writes "
                 "for him skipped while steered, patch 0056)");
        }
        c.function = main_base + addr::kMoveTurn;
        c.s0 = move->speed;
        return c;
    }
    steer_work_.store(0, std::memory_order_release);
    if (was == 0) {
        return std::nullopt;
    }
    // The steer ended (stick let go, up, an event, a horse): one stop through the game's mover, along our last
    // direction (as the game's own stop passes the mover's own, f_71026b20d0), only on the same live Link.
    const std::uint64_t actor = std::exchange(steer_actor_, 0);
    if (actor == 0 || actor != want_.actor || ReadWork(guest, actor) != was) {
        return std::nullopt;  // (another Link, or none: his own mover is the game's)
    }
    ++counts_.steer_stops;
    CoopPuppet::Call c;
    c.function = main_base + addr::kMoverSet;
    c.x[0] = was;
    c.x[1] = dir_at;
    c.s0 = 0.0f;
    pending_ = Pending::steer;
    return c;
}

std::optional<CoopPuppet::Call> Crawl::StepWorld(CoopPuppet::Guest& guest, std::uint64_t main_base) {
    // (the lock is held; the block exists) downed-ledge-0122. The game's crawl scheduler (Player.scheduler.crawl)
    // picks only Crawl / Wait / Walk / LockOn*: never Fall or Swim, which the other schedulers get from the game's
    // next-verb judgment (main+0x7fb090). In the game a crawl is inside a tunnel; a downed Link crawls (or is steered,
    // StepSteer) on open ground, over a ledge, into deep water or onto a steep slope, and the game never let the world
    // have him: no fall, no swim, no void. So while our Crawl is his action we call the judgment's own checks for him
    // (kWorldChecks, its order, up to the first yes) and ask the verb of a yes on his slot, through the same request
    // as our Crawl; Next's Pending::world_ask then hands him to the world as Skip does a kPassVerbs verb.
    const bool on = want_.lying && crawling_ && !want_.event && !riding_ && !airborne_ && !standing_ && learnt_ &&
                    want_.actor != 0 && want_.bsa != 0 && !held_back_;
    if (!on) {
        world_next_ = kWorldChecks.size();
        world_verb_ = 0;
        return std::nullopt;
    }
    if (world_verb_ != 0) {
        const std::int32_t v = std::exchange(world_verb_, 0);
        auto c = Ask(guest, v, main_base);
        if (c) {
            pending_ = Pending::world_ask;
        }
        return c;
    }
    if (world_next_ >= kWorldChecks.size()) {
        return std::nullopt;
    }
    ++counts_.world_checks;
    CoopPuppet::Call c;
    c.function = main_base + kWorldChecks[world_next_].function;
    c.x[0] = want_.actor;
    c.x[1] = 0;
    pending_ = Pending::world;
    return c;
}

void Crawl::ForgetAsk() {
    learnt_ = false;
    node_ = 0;
    slot_ = 0;
    flags_ = 0;
}

std::optional<Crawl::OwnAsk> Crawl::LinkAsk() const {
    std::lock_guard lock(mutex_);
    if (want_.bsa == 0 || !learnt_) {
        return std::nullopt;
    }
    return OwnAsk{want_.bsa, node_, slot_, flags_};
}

bool Crawl::Skip(std::uint64_t bsa, const CoopBossNative::Request& request, bool own) {
    if (bsa == 0 || own || bsa != bsa_.load(std::memory_order_acquire)) {
        return false;  // (every other actor's request: no lock)
    }
    std::lock_guard lock(mutex_);
    if (bsa != want_.bsa) {
        return false;
    }
    const auto a = CoopBossNative::ActionFromRequest(request);
    if (!a) {
        return false;
    }
    std::uint64_t node = 0;
    std::memcpy(&node, request.data() + CoopBossNative::addr::kReqNode, sizeof node);
    const bool ground = a->verb == verb::kWalk || a->verb == verb::kWait;
    if (ground && node != 0) {
        node_ = node;  // the scheduler's own node, on its main slot
        slot_ = a->slot;
        flags_ = a->flags;
        learnt_ = true;
    }
    // Our ask's slot: a request the game takes on it now keeps it busy
    // until the BSA's next update (ours would get kSlotBusy).
    const bool our_slot = learnt_ && a->slot == slot_;
    if (standing_ && our_slot && !want_.lying && !want_.event && !Passes(a->verb) &&
        a->verb != verb::kLDamageStandUp) {
        // Our adult gets up from the pose: the slot is left to our LDamageStandUp.
        ++counts_.cleared;
        return true;
    }
    if (up_clear_ && our_slot && !want_.lying && !want_.event && !Passes(a->verb)) {
        // Row 329: our Crawl is still his action after up and the watch's stand-up is due: the slot is left to it.
        ++counts_.cleared;
        return true;
    }
    if (!want_.lying || want_.event || a->verb == DownVerb(want_.adult)) {
        slot_taken_ = slot_taken_ || our_slot;  // (the frame our Link goes down or gets up, too)
        return false;
    }
    if (!crawling_) {
        if (Passes(a->verb)) {
            WorldMoves();  // the world moves our Link: its own runs, the crawl waits for the ground
            ReleaseMover();
            moved_ = true;
            slot_taken_ = slot_taken_ || our_slot;
            return false;
        }
        if (ground) {
            airborne_ = false;
            ground_seen_ = true;  // (Next starts a new round when one is due)
        }
        if (our_slot && Trying()) {
            // A crawl round is on: the game takes one request per slot a
            // frame, so its own (asked before our caller runs) would take
            // the slot and ours would get kSlotBusy. (Its requests on other
            // slots have their own records: they run.)
            ++counts_.cleared;
            if (!std::exchange(cleared_noted_, true)) {
                Note("our downed Link: the game's own action verb " + std::to_string(a->verb) +
                     " skipped so our " + VerbName(DownVerb(want_.adult)) + " gets the slot");
            }
            return true;
        }
        // Not in our crawl and no round on (really refused, or out of asks),
        // or another slot's: the game's own runs. On our slot it takes the
        // slot for this frame, and anything but Walk / Wait is a move of our
        // Link (a ladder, an item, a reaction): a new round after it.
        if (our_slot) {
            slot_taken_ = true;
            moved_ = moved_ || !ground;
        }
        return false;
    }
    if (Passes(a->verb)) {
        crawling_ = false;  // the world moves our Link (a fall, water, the void): asked again after it
        WorldMoves();
        ReleaseMover();
        moved_ = true;
        slot_taken_ = slot_taken_ || our_slot;
        ++counts_.passed;
        Note("our downed Link: the game's action verb " + std::to_string(a->verb) + " let through; crawl again after");
        return false;
    }
    // Rows 44 + 337 (rc17 tour, crawl-44-4): with the mover wrap (patch 0056) StepSteer moves him lying through the
    // game's own main+0x2e78250, and the mover's own frame update (main+0x932590, run by the game for every mover, not
    // by a verb's node) applies it, as in the game's crawl. So his Walk / Wait stay skipped then, as in v0.12.0: in
    // rc17 the game's Wait won slot 0 over the held pose every frame (SkipPlay never caught its play) and a downed
    // child stood upright in a crouch-walk. Without 0056 the game's ground verb is still his only move.
    if (ground && our_slot && (want_.adult || lie_) && !steer_wrapped_.load(std::memory_order_acquire)) {
        // 0.13.0 downed-move: a Link held in a lying pose (an adult's kLyingPose, a child's kChildLyingPose once the
        // game's crawl could not go on) has no crawl to move him: with the game's Walk / Wait skipped too, nothing
        // read the stick and he lay still. The game's own ground move runs (the pad's slow stick); its plays of
        // Wait / Walk / Run on slot 0 are skipped (SkipPlay, patch 0049), so he moves in the held pose. (Before,
        // StepPose played the pose again after each of them and the game's Wait won on screen: he stood.)
        slot_taken_ = true;
        ++counts_.ground_moves;
        if (!std::exchange(ground_noted_, true)) {
            Note("our downed Link: the game's action verb " + std::to_string(a->verb) +
                 " let through: he moves lying, in the held pose");
        }
        return false;
    }
    ++counts_.skipped;
    if (counts_.skipped_verbs.size() < 16 &&
        std::find(counts_.skipped_verbs.begin(), counts_.skipped_verbs.end(), a->verb) ==
            counts_.skipped_verbs.end()) {
        counts_.skipped_verbs.push_back(a->verb);
        Note("our downed Link: the game's action verb " + std::to_string(a->verb) + " (slot " +
             std::to_string(a->slot) + ") skipped");
    }
    return true;
}

void Crawl::SetHeld(CoopPuppet::Guest* guest, std::uint64_t actor) {
    // (the lock is held) The controller is read again each frame the Link is held (a reload or a new Link: another).
    const std::uint64_t controller = actor != 0 && guest ? ReadAsController(*guest, actor) : 0;
    held_actor_.store(actor, std::memory_order_release);
    held_controller_.store(controller, std::memory_order_release);
}

bool Crawl::SkipSlotPlay(std::uint64_t controller, std::int32_t slot, std::string_view command) {
    if (controller == 0 || slot != 0) {
        return false;
    }
    if (controller != held_controller_.load(std::memory_order_acquire)) {
        return SeatSkips(controller, 0, command);  // (every other actor's play: one compare, one load)
    }
    return SkipPlay(held_actor_.load(std::memory_order_acquire), slot, command);
}

bool Crawl::SkipPlay(std::uint64_t actor, std::int32_t slot, std::string_view command) {
    if (actor == 0 || slot != 0) {
        return false;
    }
    if (actor != held_actor_.load(std::memory_order_acquire)) {
        return SeatSkips(0, actor, command);
    }
    if (Riding(command)) {
        return false;  // a horse's (StepPose reads riding_ from it)
    }
    std::lock_guard lock(mutex_);
    if (actor != held_actor_.load(std::memory_order_relaxed)) {
        return false;
    }
    if (command == (want_.adult ? kLyingPose : kChildLyingPose)) {
        return false;  // the held pose itself (our own play; for a child also the game's own Crouch, the same clip)
    }
    ++counts_.plays_skipped;
    if (!std::exchange(play_noted_, true)) {  // (once a hold) the probe line of the root fix
        Note("our downed Link: the game's play of '" + std::string(command) +
             "' on slot 0 skipped (the lying pose is held; the game's ground verb still runs)");
    }
    return true;
}

bool Crawl::NoRoom(std::uint64_t actor) {
    std::lock_guard lock(mutex_);
    if (actor == 0 || actor != want_.actor || !want_.lying || want_.event || want_.adult || !crawling_) {
        return false;
    }
    ++counts_.kept_crawling;
    if (!std::exchange(kept_noted_, true)) {  // (once a down)
        Note("our downed Link: the game's crawl asks for room to stand up: answered no room, the crawl goes on");
    }
    return true;
}

std::optional<std::uint64_t> Crawl::PickCrawl(std::uint64_t receiver, std::uint64_t mask, std::uint32_t a2,
                                             std::uint32_t a3, const GuestRead& read) {
    if (receiver == 0 || receiver != pick_receiver_.load(std::memory_order_acquire) || mask != 0 ||
        a2 != 0xffffffffu || a3 != 0xffffffffu) {
        return std::nullopt;  // (every other receiver or call: no lock)
    }
    std::lock_guard lock(mutex_);
    if (receiver != pick_receiver_.load(std::memory_order_relaxed)) {
        return std::nullopt;
    }
    const std::optional<std::uint64_t> entry = CrawlEntry(read, receiver);
    if (!entry) {
        if (!std::exchange(pick_none_noted_, true)) {  // (once a down)
            Note("our downed Link: the game's attention pick: no Crawl target in the receiver's list (the anchor is "
                 "not in it): the game's own pick");
        }
        return std::nullopt;
    }
    ++counts_.crawl_picks;
    if (!std::exchange(pick_noted_, true)) {  // (once a down) the line of the root fix
        Note("our downed Link: the game's attention pick answered with the Crawl target (the anchor) before any "
             "other: the game offers its crawl");
    }
    return entry;
}

std::optional<std::array<float, 3>> Crawl::TurnedAxis(const std::array<float, 3>& axis, float stick_yaw,
                                                      float stick_length, double dt_s) {
    static constexpr double kPi = 3.14159265358979323846;
    if (!std::isfinite(stick_yaw) || !std::isfinite(stick_length) || !(stick_length >= kCrawlTurnDeadZone) ||
        !std::isfinite(dt_s) || !(dt_s > 0.0) || !std::isfinite(axis[0]) || !std::isfinite(axis[1]) ||
        !std::isfinite(axis[2])) {
        return std::nullopt;
    }
    const double h = std::hypot(static_cast<double>(axis[0]), static_cast<double>(axis[2]));
    if (!(h > 1e-6)) {
        return std::nullopt;  // (straight up or down, or no length: no direction on the ground to turn)
    }
    const auto wrap = [](double a) {
        a = std::fmod(a + kPi, 2.0 * kPi);
        return (a < 0 ? a + 2.0 * kPi : a) - kPi;  // (-pi, pi]
    };
    const double now = std::atan2(static_cast<double>(axis[0]), static_cast<double>(axis[2]));  // (as Pad::camera_yaw)
    double delta = wrap(static_cast<double>(stick_yaw) - now);
    // Only a stick clearly back (more than kCrawlBackRad from the axis) is the game's back crawl, along the line's
    // other end; sideways (a real stick is noise around 90 degrees) always turns toward the stick. (Build 46325195086:
    // with the tie at exactly pi/2, a float 90 degrees, a hair past the double pi/2, turned a stick right into a left
    // turn.)
    if (std::abs(delta) > static_cast<double>(kCrawlBackRad)) {
        delta = wrap(delta - kPi);
    }
    const double step = static_cast<double>(kCrawlTurnRadPerS) * std::min(dt_s, kCrawlTurnMaxStepS);
    delta = std::clamp(delta, -step, step);
    const double yaw = now + delta;
    return std::array<float, 3>{static_cast<float>(h * std::sin(yaw)), axis[1], static_cast<float>(h * std::cos(yaw))};
}

void Crawl::NoteStick(float x, float y, std::uint64_t now_us, bool camera_stick) {
    if (!(std::hypot(x, y) >= kCrawlTurnDeadZone)) {
        push_id_.fetch_add(1, std::memory_order_acq_rel);  // (let go: the next push is another one)
    }
    camera_stick_.store(camera_stick, std::memory_order_relaxed);
    stick_x_bits_.store(std::bit_cast<std::uint32_t>(x), std::memory_order_relaxed);
    stick_y_bits_.store(std::bit_cast<std::uint32_t>(y), std::memory_order_relaxed);
    stick_at_us_.store(now_us == 0 ? 1 : now_us, std::memory_order_release);
}

std::optional<Crawl::StickNow> Crawl::FreshStick(std::uint64_t now_us) const {
    const std::uint64_t at = stick_at_us_.load(std::memory_order_acquire);
    if (at == 0 || now_us < at || now_us - at > kCrawlStickFreshUs) {
        return std::nullopt;
    }
    return StickNow{std::bit_cast<float>(stick_x_bits_.load(std::memory_order_relaxed)),
                    std::bit_cast<float>(stick_y_bits_.load(std::memory_order_relaxed))};
}

std::optional<std::array<float, 3>> Crawl::TurnAxis(std::uint64_t actor, std::uint32_t state,
                                                    const std::array<float, 3>& axis, std::optional<Ground> ground,
                                                    std::uint64_t now_us) {
    if (actor == 0 || actor != turn_actor_.load(std::memory_order_acquire)) {
        return std::nullopt;  // (every other crawl: no lock)
    }
    std::lock_guard lock(mutex_);
    if (actor != want_.actor || !want_.lying || want_.event || want_.adult || !crawling_ ||
        !game_crawl_.load(std::memory_order_relaxed) || state != kCrawlMoveState) {
        turn_last_us_ = 0;  // (the next move starts its own step)
        return std::nullopt;
    }
    if (!ground) {
        if (!std::exchange(turn_camera_noted_, true)) {  // (once a down)
            Note("our downed Link: the crawl's turn has no camera or stick this frame: the game's own straight crawl");
        }
        turn_last_us_ = 0;
        return std::nullopt;
    }
    const double dt_s = turn_last_us_ != 0 && now_us > turn_last_us_
                            ? static_cast<double>(now_us - turn_last_us_) / 1e6
                            : 0.0;
    turn_last_us_ = now_us == 0 ? 1 : now_us;
    push_.Frame(*ground, now_us, push_id_.load(std::memory_order_acquire));
    const Ground on_push = push_.Steer(*ground, KeepsView());
    const std::optional<std::array<float, 3>> turned = TurnedAxis(axis, on_push.yaw, on_push.length, dt_s);
    const std::array<float, 3>& now = turned ? *turned : axis;
    if (!(ground->length >= kCrawlTurnDeadZone)) {
        push_.End();
    } else if (push_.Turned(std::atan2(now[0], now[2]), *ground)) {
        NoteSpin();
    }
    if (!turned || *turned == axis) {
        return std::nullopt;
    }
    ++counts_.crawl_turns;
    if (!std::exchange(turn_noted_, true)) {  // (once a down)
        Note("our downed Link: the game's crawl turns with the stick (its axis, the game's step crawls along it)");
    }
    return turned;
}

std::optional<CoopPuppet::Call> Crawl::Ask(CoopPuppet::Guest& guest, std::int32_t v, std::uint64_t main_base) {
    // (the lock is held; the block exists)
    coop::protocol::BossAction action;
    action.slot = slot_;
    action.verb = v;
    action.flags = flags_;
    action.changed = true;
    const CoopBossNative::Request r = CoopBossNative::RequestFromAction(action, node_);
    if (!guest.Write(block_, r.data(), r.size())) {
        return std::nullopt;
    }
    CoopPuppet::Call c;
    c.function = main_base + CoopBossNative::addr::kRequestActionVerb;
    c.x[0] = want_.bsa;
    c.x[1] = block_;
    c.x[2] = 1;
    pending_ = v == verb::kCrawl ? Pending::crawl : Pending::stand;
    asked_verb_ = v;
    ++counts_.asked;
    return c;
}

std::optional<CoopPuppet::Call> Crawl::Play(CoopPuppet::Guest& guest, std::string_view command, float rate,
                                            std::uint64_t main_base) {
    return PlayOn(guest, want_.actor, command, rate, main_base);
}

std::optional<CoopPuppet::Call> Crawl::PlayOn(CoopPuppet::Guest& guest, std::uint64_t actor, std::string_view command,
                                              float rate, std::uint64_t main_base) {
    // (the lock is held; the block exists) The lying pose (kLyingPose, a child's kChildLyingPose) on our Link's slot 0
    // through the game's own play call, as the puppets play a command
    // (coop_puppet.cpp): +0 actor, +8 the name, +0x10 index 0, +0x14 rate,
    // +0x18 DefaultMorphFrame -1 (unset), +0x1c ForceFadeInFrame: 0 for the held pose (rate 0: its fade-in from
    // the standing pose would never finish, CoopPuppet::addr::FadeInFrames), else -1, +0x20 skip-if-same 0 (kStandUpPose is played on at
    // rate 1 to get up).
    std::array<char, addr::kTextSize> name{};
    if (command.size() >= name.size()) {
        return std::nullopt;  // (a command of the game's played on: a longer name does not fit our block)
    }
    static_assert(kLyingPose.size() < addr::kTextSize && kStandUpPose.size() < addr::kTextSize &&
                  kChildLyingPose.size() < addr::kTextSize);
    std::memcpy(name.data(), command.data(), command.size());
    const std::uint64_t text = block_ + addr::kBlockText;
    if (!guest.Write(text, name.data(), name.size())) {
        return std::nullopt;
    }
    std::array<std::uint8_t, addr::kPlaySize> request{};
    const float unset = -1.0f;
    const float fade_in = CoopPuppet::addr::FadeInFrames(rate);
    const std::int32_t index = 0;
    std::memcpy(request.data() + 0x00, &actor, 8);
    std::memcpy(request.data() + 0x08, &text, 8);
    std::memcpy(request.data() + 0x10, &index, 4);
    std::memcpy(request.data() + CoopPuppet::addr::kPlayRate, &rate, 4);
    std::memcpy(request.data() + CoopPuppet::addr::kPlayDefaultMorph, &unset, 4);
    std::memcpy(request.data() + CoopPuppet::addr::kPlayFadeIn, &fade_in, 4);
    if (!guest.Write(block_ + addr::kBlockPlay, request.data(), request.size())) {
        return std::nullopt;
    }
    CoopPuppet::Call c;
    c.function = main_base + CoopPuppet::addr::kPlayAs;
    c.x[0] = block_ + addr::kBlockPlay;
    pending_ = Pending::pose;
    pending_rate_ = rate;
    pending_child_ = command == kChildLyingPose;
    pending_as_ = command;
    return c;
}

namespace {

// crawl-44-8: `a` is the game's PlayerCamera actor (its name, actor+0x260 -> a C string, is "PlayerCamera").
bool IsPlayerCamera(CoopPuppet::Guest& guest, std::uint64_t a) {
    std::uint64_t text = 0;
    std::array<char, addr::kCameraActor.size() + 1> name{};
    return a != 0 && guest.Read(a + addr::kActorNameText, &text, sizeof text) && text != 0 &&
           guest.Read(text, name.data(), name.size()) &&
           std::string_view(name.data(), addr::kCameraActor.size()) == addr::kCameraActor &&
           name[addr::kCameraActor.size()] == '\0';
}

// The PlayerCamera on the live actor list (0: none, or the list is not readable).
std::uint64_t FindPlayerCamera(CoopPuppet::Guest& guest, std::uint64_t main_base) {
    std::uint64_t manager = 0, lists = 0, node = 0;
    if (!guest.Read(main_base + CoopPuppet::addr::kActorManagerPtr, &manager, sizeof manager) || manager == 0 ||
        !guest.Read(manager + addr::kManagerLists, &lists, sizeof lists) || lists == 0) {
        return 0;
    }
    const std::uint64_t head = lists + addr::kListHead;
    if (!guest.Read(head, &node, sizeof node)) {
        return 0;
    }
    for (std::size_t walked = 0; node != 0 && node != head && walked < addr::kMaxActorWalk; ++walked) {
        std::uint64_t owner = 0;
        if (guest.Read(node + addr::kNodeOwner, &owner, sizeof owner) && owner != 0 &&
            owner + addr::kActorNode == node && IsPlayerCamera(guest, owner)) {
            return owner;
        }
        if (!guest.Read(node, &node, sizeof node)) {
            return 0;
        }
    }
    return 0;
}

}  // namespace

// downed-fp-adult: the game's 'Crawl' camera while `actor` (our downed Link: an adult held lying, a child in our taken
// Crawl, crawl-cam-child) is down, or off (0). The bit is the PlayerCamera's (crawl-44-8: the switcher's AI owner is the
// camera, not our Link; addr::kComponentState). cam-shake-0131: this (the present thread) only finds that word and
// publishes it (camera_want_); the bit is set by SwitcherCamera, patch 0064's wrap of the switcher, on the game's thread
// right before the switcher reads it. Nothing is written here: the game rebuilds the word every frame, so a write from
// this thread was seen by the switcher in some frames and not in others, and the view flipped between Crawl and the
// normal camera (owner-final3: "the camera shakes like crazy"). Off: the wrap stops setting it, and the game's own
// rebuild takes it off the next frame (a Crawl view the game had on itself, a crawlspace's, stays the game's). Without
// the wrap (an older hookshot.exe) no Crawl view is asked at all.
void Crawl::CrawlCamera(CoopPuppet::Guest& guest, std::uint64_t main_base, std::uint64_t actor) {
    const auto flags_of = [&guest](std::uint64_t cam) -> std::uint64_t {
        std::uint64_t parts = 0, state = 0;
        if (cam == 0 || !guest.Read(cam + addr::kActorComponents, &parts, sizeof parts) || parts == 0 ||
            !guest.Read(parts + addr::kComponentState, &state, sizeof state) || state == 0) {
            return 0;
        }
        return state + addr::kStateFlags;
    };
    counts_.crawl_camera_set = camera_switch_sets_.load(std::memory_order_acquire);
    if (camera_actor_ != 0 && camera_actor_ != actor) {
        camera_want_.store(0, std::memory_order_release);
        Note(std::string("our downed ") + (want_.adult ? "adult" : "child") +
             " Link: the game's Crawl camera off again (" + std::to_string(counts_.crawl_camera) +
             " frames wanted, set by the switcher's wrap " + std::to_string(counts_.crawl_camera_set) + " times)");
        camera_actor_ = 0;
        camera_flags_ = 0;
        camera_cam_ = 0;
        camera_find_wait_ = 0;
    }
    if (actor == 0) {
        camera_want_.store(0, std::memory_order_release);
        return;
    }
    if (!camera_wrapped_.load(std::memory_order_acquire)) {
        camera_want_.store(0, std::memory_order_release);
        if (!std::exchange(camera_unwrapped_noted_, true)) {
            Note(std::string("our downed ") + (want_.adult ? "adult" : "child") +
                 " Link: no Crawl camera: the camera switcher is not wrapped in this hookshot.exe (patch 0064)");
        }
        return;
    }
    // The PlayerCamera: the one found in this down while it still is one, else looked up on the actor list (a walk;
    // while none is found, at most once every kCameraFindFrames frames).
    if (camera_cam_ != 0 && !IsPlayerCamera(guest, camera_cam_)) {
        camera_cam_ = 0;
    }
    if (camera_cam_ == 0 && camera_find_wait_ > 0) {
        --camera_find_wait_;
    } else if (camera_cam_ == 0) {
        camera_cam_ = FindPlayerCamera(guest, main_base);
        camera_find_wait_ = camera_cam_ == 0 ? addr::kCameraFindFrames : 0;
    }
    const std::uint64_t flags = flags_of(camera_cam_);
    std::uint32_t before = 0;
    if (flags == 0 || !guest.Read(flags, &before, sizeof before)) {
        camera_want_.store(0, std::memory_order_release);
        // The owner's log names the failing step (once a down), with the words read.
        if (camera_cam_ != 0 || camera_find_wait_ == addr::kCameraFindFrames) {
            if (!std::exchange(camera_miss_noted_, true)) {
                std::uint64_t parts = 0, state = 0;
                const bool parts_read =
                    camera_cam_ != 0 && guest.Read(camera_cam_ + addr::kActorComponents, &parts, sizeof parts);
                const bool state_read =
                    parts != 0 && guest.Read(parts + addr::kComponentState, &state, sizeof state);
                char line[240];
                std::snprintf(line, sizeof line,
                              "our downed %s: the Crawl camera bit NOT set (%s; actor 0x%llx, "
                              "camera 0x%llx, [+0x270] 0x%llx, [+0x360] 0x%llx)",
                              want_.adult ? "adult Link held lying" : "child Link",
                              camera_cam_ == 0                ? "no PlayerCamera on the actor list"
                              : !parts_read || parts == 0     ? "no component table"
                              : !state_read || state == 0     ? "no state component"
                                                              : "the flags word not readable",
                              static_cast<unsigned long long>(actor), static_cast<unsigned long long>(camera_cam_),
                              static_cast<unsigned long long>(parts), static_cast<unsigned long long>(state));
                Note(line);
            }
        }
        return;
    }
    const bool fresh = camera_actor_ != actor || camera_flags_ != flags;
    camera_actor_ = actor;
    camera_flags_ = flags;
    camera_want_.store(flags, std::memory_order_release);
    ++counts_.crawl_camera;
    if (fresh) {
        char hex[24];
        std::snprintf(hex, sizeof hex, "0x%08x", static_cast<unsigned>(before));
        Note(std::string(want_.adult ? "our downed adult Link held lying" : "our downed child Link") +
             ": the game's Crawl camera on (PlayerCamera state flags were " + hex +
             "), set by the switcher's wrap on the game's thread" +
             ((before & addr::kCrawlCameraBit) != 0 ? " (already on: the game's own, left on after)" : ""));
    }
}

bool Crawl::SwitcherCamera(CoopPuppet::Guest& guest, std::uint64_t node) {
    const std::uint64_t want = camera_want_.load(std::memory_order_acquire);
    if (want == 0 || node == 0) {
        return false;  // (every other frame and camera: one load)
    }
    // The switcher's owner's state word, as main+0x27bf960 reaches it (c_228.cpp f_71027bf960: x22 =
    // [[[[[x0+8]+8]+0x1f0]+0x270]+0x360], read at +0x7d0 at main+0x27bfba8).
    std::uint64_t a = 0, owner = 0, parts = 0, state = 0;
    if (!guest.Read(node + 8, &a, sizeof a) || a == 0 || !guest.Read(a + 8, &a, sizeof a) || a == 0 ||
        !guest.Read(a + 0x1f0, &owner, sizeof owner) || owner == 0 ||
        !guest.Read(owner + addr::kActorComponents, &parts, sizeof parts) || parts == 0 ||
        !guest.Read(parts + addr::kComponentState, &state, sizeof state) || state == 0 ||
        state + addr::kStateFlags != want) {
        return false;  // another camera's switcher
    }
    std::uint32_t before = 0;
    if (!guest.Fetch32(want, addr::kCrawlCameraBit, 0, &before)) {
        return false;
    }
    if ((before & addr::kCrawlCameraBit) == 0) {
        camera_switch_sets_.fetch_add(1, std::memory_order_acq_rel);
    }
    return true;
}

std::optional<CoopPuppet::Call> Crawl::StepPose(CoopPuppet::Guest& guest, std::uint64_t main_base) {
    // (the lock is held; the block exists) An adult is held in kLyingPose. A child's crawl is the game's
    // own; once it ended (or could not start) in this down he is held in kChildLyingPose (lie_).
    if (pose_tried_) {
        return std::nullopt;
    }
    pose_tried_ = true;
    if (!want_.adult) {
        // Issue 337: a child's crawl is the game's own; slot 0 tells whether it runs.
        riding_ = false;
        const std::optional<AsSlot> slot =
            want_.lying && want_.actor != 0 ? ReadSlot0(guest, want_.actor) : std::nullopt;
        // (Only under our taken Crawl: `Crouch` is also a standing child's own crouch.)
        const bool crawl = crawling_ && slot && CrawlCommand(slot->name);
        // The crawl's get-up is over when its clip's frame stands still (its node then ends).
        bool end_over = false;
        if (crawl && slot->name == kCrawlEnd) {
            if (slot->frame == end_frame_) {
                end_over = ++end_stalls_ >= kEndStallReads;
            } else {
                end_frame_ = slot->frame;
                end_stalls_ = 0;
            }
        } else {
            end_frame_ = -1.0f;
            end_stalls_ = 0;
        }
        // Laid down by us: the lying wait in slot 0 is ours, not the game's crawl (the pad's slow stick).
        const bool held = lie_ && crawl && slot->name == kChildLyingPose;
        const bool now = crawl && !end_over && !held;
        const bool down = want_.lying && !want_.event && crawling_;
        if (now) {
            ++counts_.game_crawl;
            ++crawl_frames_;
            crawl_ran_ = true;
            start_reads_ = 0;
            false_starts_ = 0;
        } else if (down && !lie_ && crawl_ran_) {
            // Part 2: it ran and ended by itself (room to stand up). The slot stays ours.
            ++counts_.crawl_ended;
            LieDown("the game's crawl ended by itself after " + std::to_string(crawl_frames_) + " frames ('" +
                    (slot ? slot->name : std::string("-")) + "')");
        } else if (down && !lie_ && Anchor() && ++start_reads_ >= kCrawlStartReads) {
            // Taken, and the game's crawl is not in slot 0 (its enter failed, or the crawl ended): while
            // crawling_ every verb of the game's is skipped, so our Link would stay as he is for the whole
            // down. The slot is the game's again; StepOffer waits for its next offer.
            start_reads_ = 0;
            crawling_ = false;
            awaits_offer_ = true;
            ++false_starts_;
            Note("our downed Link: the game's crawl is not running ('" + (slot ? slot->name : std::string("-")) +
                 "'): the game's own verbs run again, Crawl waits for its next offer (" +
                 std::to_string(false_starts_) + " of " + std::to_string(kMaxFalseStarts) + ")");
        }
        if (now != game_crawl_.load(std::memory_order_relaxed)) {
            game_crawl_.store(now, std::memory_order_release);
            crawl_seen_ = slot ? slot->name : std::string("-");
            if (now) {
                Note("our downed Link: the game's own crawl runs ('" + crawl_seen_ + "')");
            } else if (want_.lying && crawling_ && !lie_) {
                Note("our downed Link: Crawl taken but not crawling ('" + crawl_seen_ + "')");
            }
        } else if (want_.lying && crawling_ && !now && !held && crawl_seen_.empty()) {
            crawl_seen_ = slot ? slot->name : std::string("-");  // once a down (the log)
            Note("our downed Link: Crawl taken but not crawling ('" + crawl_seen_ + "')");
        }
        if (!want_.lying) {
            crawl_seen_.clear();
        }
        // crawl-cam-child: the game's low Crawl view while our Crawl is taken (the game's crawl or laid down), as the
        // adult's; the game's own crawl does not turn it on in open ground. Off when up, carried, in an event or
        // spectating (the camera watches a player still up), and while the world moves him (a fall: crawling_ off).
        CrawlCamera(guest, main_base, down && !want_.spectating ? want_.actor : 0);
        // Held in kChildLyingPose: the game's own slot-0 plays are skipped from now (SkipPlay), so the pose stays.
        SetHeld(&guest, lie_ && down && !now ? want_.actor : 0);
        // Rows 44 + 337 (patch 0055): the game's crawl runs on our downed child: its axis follows the stick (TurnAxis).
        turn_actor_.store(now && down && !want_.adult ? want_.actor : 0, std::memory_order_release);
        if (lie_ && down && !now && !held) {
            pose_seen_ = slot ? slot->name : std::string("?");
            return Play(guest, kChildLyingPose, kPlayRate, main_base);
        }
        return std::nullopt;
    }
    game_crawl_.store(false, std::memory_order_release);
    SetHeld(nullptr, 0);  // (set again below while the pose is wanted)
    turn_actor_.store(0, std::memory_order_release);
    if (want_.actor == 0 || (!want_.lying && releases_left_ == 0)) {
        riding_ = false;
        CrawlCamera(guest, main_base, 0);
        return std::nullopt;
    }
    const std::optional<AsSlot> slot = ReadSlot0(guest, want_.actor);
    const bool was_riding = riding_;
    riding_ = want_.lying && slot && Riding(slot->name);
    if (riding_) {
        CrawlCamera(guest, main_base, 0);
        ++counts_.riding;
        if (!was_riding) {
            Note("our downed Link rides a horse ('" + slot->name + "'): no crawl asked while he is on it");
        }
        return std::nullopt;
    }
    const bool held = slot && slot->name == kLyingPose && slot->rate == kHeldRate;
    const bool pose = PoseWanted(want_.adult, want_.lying, want_.event, crawling_, riding_);
    // Held in kLyingPose: the game's own slot-0 plays are skipped from now (SkipPlay), so the pose stays.
    SetHeld(&guest, pose ? want_.actor : 0);
    // downed-fp-adult: held lying, he gets the game's own low Crawl view (the downed child's), off when he is not.
    CrawlCamera(guest, main_base, pose && !want_.spectating ? want_.actor : 0);
    if (pose) {
        if (held) {
            return std::nullopt;
        }
        pose_seen_ = slot ? slot->name : std::string("?");
        return Play(guest, kLyingPose, kHeldRate, main_base);
    }
    if (releases_left_ > 0 && want_.actor != posed_actor_) {
        releases_left_ = 0;  // (another Link: never held)
    }
    if (releases_left_ > 0 && slot && !want_.event) {
        // fix-dbno-adult-pose-0144: up from the held kLyingPose by the game's own stand-up, kStandUpPose, played on;
        // again while slot 0 still shows either held (our play not landed, or the game's skip-if-same kept it).
        // A278: our rate 0 outlives our pose (HeldRateLeft): it is what says the slot is still held, not the name.
        const bool lying = AdultLyingCommand(slot->name);
        if (!HeldRateLeft(*slot)) {
            if (!lying) {
                releases_left_ = 0;  // the game plays its own now
            }
        } else if (!want_.lying && (standing_ || lying)) {
            --releases_left_;
            return Play(guest, kStandUpPose, kPlayRate, main_base);
        } else if (!lying) {
            // The game's own command (a fall or a swim while down, or what an event left) stands still at our rate.
            --releases_left_;
            return Play(guest, slot->name, kPlayRate, main_base);
        }
    }
    return std::nullopt;
}

std::optional<CoopPuppet::Call> Crawl::Step(CoopPuppet::Guest& guest, Hold& h, Pending kind, std::uint64_t now_at,
                                            std::uint64_t main_base, bool want) {
    // (the lock is held; the block exists) One hold's step this frame: on
    // while lying, on the component now; off when up, only on the component
    // it was put on and only while that is still our Link's (a new scene's
    // Link has a new one: the old key went with the old component).
    h.tried = true;
    const bool want_on = want && now_at != 0;
    if (want_on && h.on_at == now_at) {
        return std::nullopt;
    }
    if (!want_on && h.on_at == 0) {
        return std::nullopt;
    }
    if (!want_on && h.on_at != now_at) {
        if (now_at == 0 && kind != Pending::puppet && kind != Pending::real) {
            // Row 329 (player-ideas item 3: "impossible to hurt after the revive"): our Link's component not read this
            // frame is not a gone one: our key stays noted, and is taken out the frame it is read again. (Before, a
            // frame with no read at the up forgot the key, and our revived Link could stay invincible and unseen.)
            return std::nullopt;
        }
        h.on_at = 0;  // (that component is gone: another Link's, or the puppet's left)
        return std::nullopt;
    }
    const std::uint32_t key = addr::kOurKey;
    if (!guest.Write(block_ + addr::kBlockKey, &key, sizeof key)) {
        return std::nullopt;
    }
    CoopPuppet::Call c;
    if (kind == Pending::shield) {
        c.function = main_base + addr::kInvincibleNoReaction;
        c.x[0] = now_at;
        c.x[1] = want_on ? 1 : 0;  // Bool: add our key / take it out
        c.x[2] = block_ + addr::kBlockKey;
    } else {
        c.function = main_base + addr::kEmitterSwitch;
        c.x[0] = now_at + addr::kEmitterKeys;
        c.x[1] = block_ + addr::kBlockKey;
        c.x[2] = want_on ? 0 : 1;  // IsEnable
    }
    pending_ = kind;
    pending_on_ = want_on;
    pending_at_ = now_at;
    return c;
}

std::optional<CoopPuppet::Call> Crawl::StepPuppets(CoopPuppet::Guest& guest, std::uint64_t main_base) {
    // (the lock is held; the block exists) Every teammate downed now, and
    // every puppet still holding our key (they got up, or left: their puppet
    // is gone and so is its component).
    for (const auto& u : want_.unseen_puppets) {
        puppets_.try_emplace(u.number);
    }
    for (auto it = puppets_.begin(); it != puppets_.end();) {
        const std::uint8_t n = it->first;
        Hold& h = it->second;
        const auto wanted = std::find_if(want_.unseen_puppets.begin(), want_.unseen_puppets.end(),
                                         [n](const Wanted::Unseen& u) { return u.number == n; });
        const bool want = wanted != want_.unseen_puppets.end();
        if (!want && h.on_at == 0 && !(pending_ == Pending::puppet && pending_number_ == n)) {
            unseen_said_.erase(n);
            it = puppets_.erase(it);
            continue;
        }
        ++it;
        if (want && h.on_at != 0) {
            // fix-puppet-menu-stuck-0144: still unseen, for another reason now (a menu closed, an event begun): said.
            if (const auto s = unseen_said_.find(n); s != unseen_said_.end() && s->second != wanted->why) {
                Note("player " + std::to_string(n) + "'s puppet stays unseen: they are " + wanted->why + " now (were " +
                     s->second + ")");
                s->second = wanted->why;
            }
        }
        if (h.tried) {
            continue;
        }
        // Their shown body's PerceptionEmitter now: [[actor + 0x270] + 0x328] (0:
        // no body seen here, or a pack without perception).
        std::uint64_t component = 0;
        const std::uint64_t actor = puppet_actor_ ? puppet_actor_(n) : 0;
        if (actor != 0) {
            std::uint64_t table = 0;
            if (guest.Read(actor + CoopBossNative::addr::kActorComponents, &table, sizeof table) && table != 0 &&
                !guest.Read(table + addr::kComponentEmitter, &component, sizeof component)) {
                component = 0;
            }
        }
        if (h.on_at != 0 && h.on_at != component) {
            // review-owner5c-u3-r2: our key is on a body that is no longer their shown one (donor <-> real Player <->
            // fresh spare, a remade puppet, or none now). Still a live slot: its component is still there, so the key
            // comes out of it first (its emitter on again; a parked donor drawn later is seen), and the shown body
            // gets it the next frame while still wanted. Gone: its component went with it; nothing is called on it.
            if (h.on_actor != 0 && actor_live_ && actor_live_(h.on_actor)) {
                if (auto c = Step(guest, h, Pending::puppet, h.on_at, main_base, false)) {
                    pending_number_ = n;
                    pending_why_.clear();
                    pending_actor_ = h.on_actor;
                    pending_moved_ = true;
                    return c;
                }
                continue;
            }
            h.on_at = 0;
            h.on_actor = 0;
        }
        if (auto c = Step(guest, h, Pending::puppet, component, main_base, want)) {
            pending_number_ = n;
            pending_why_ = want ? wanted->why : std::string();
            pending_actor_ = actor;
            pending_moved_ = false;
            return c;
        }
    }
    return std::nullopt;
}

std::optional<CoopPuppet::Call> Crawl::StepReals(CoopPuppet::Guest& guest, std::uint64_t main_base) {
    // (the lock is held; the block exists) As StepPuppets, on the real Player: never the same body (LiveSeenActor is
    // never a real Player), so the one key of ours has one writer per emitter.
    for (const std::uint8_t n : want_.unseen_reals) {
        reals_.try_emplace(n);
    }
    for (auto it = reals_.begin(); it != reals_.end();) {
        const std::uint8_t n = it->first;
        Hold& h = it->second;
        const bool want = std::find(want_.unseen_reals.begin(), want_.unseen_reals.end(), n) != want_.unseen_reals.end();
        if (!want && h.on_at == 0) {
            it = reals_.erase(it);
            continue;
        }
        ++it;
        if (h.tried) {
            continue;
        }
        const auto emitter_of = [&guest](std::uint64_t actor) {
            std::uint64_t table = 0, component = 0;
            if (actor == 0 || !guest.Read(actor + CoopBossNative::addr::kActorComponents, &table, sizeof table) ||
                table == 0 || !guest.Read(table + addr::kComponentEmitter, &component, sizeof component)) {
                component = 0;
            }
            return component;
        };
        std::uint64_t actor = real_actor_ ? real_actor_(n) : 0;
        std::uint64_t component = emitter_of(actor);
        bool on = want;
        if (h.on_at != 0 && h.on_at != component) {
            // Another real Player now (remade, a twin) or none: our key comes out of the old one while it still lives.
            if (h.on_actor != 0 && actor_live_ && actor_live_(h.on_actor)) {
                actor = h.on_actor;
                component = h.on_at;
                on = false;
            } else {
                h.on_at = 0;  // (its component went with it)
                h.on_actor = 0;
            }
        }
        if (auto c = Step(guest, h, Pending::real, component, main_base, on)) {
            pending_number_ = n;
            pending_actor_ = actor;
            return c;
        }
    }
    return std::nullopt;
}

void Crawl::EndGoneLink(CoopPuppet::Guest& guest, std::uint64_t main_base) {
    // (the lock is held; want_.actor has no components or work this frame) Nothing of ours stays on that body: no
    // Crawl, world check, pose, steer, camera bit or stand-up is asked on it, and its components' keys went with it.
    if (std::exchange(gone_actor_, want_.actor) != want_.actor) {
        char hex[24];
        std::snprintf(hex, sizeof hex, "0x%llx", static_cast<unsigned long long>(want_.actor));
        Note(std::string("our Link ") + hex + " has no component table or player work now (torn down or remade: a " +
             "scene load, the title, Character Select, a save load): no game call on him" +
             (want_.lying ? "; the down's crawl, pose and steer on him end" : ""));
    }
    ForgetAsk();  // (his AI tree went too; a Link remade at the same address is not seen as another by Want)
    crawling_ = false;
    airborne_ = false;
    standing_ = false;
    stand_due_ = false;
    releases_left_ = 0;
    up_watch_ = 0;
    up_clear_ = false;
    world_next_ = kWorldChecks.size();
    world_verb_ = 0;
    posed_actor_ = 0;
    SetHeld(nullptr, 0);
    pick_receiver_.store(0, std::memory_order_release);
    turn_actor_.store(0, std::memory_order_release);
    ReleaseMover();
    CrawlCamera(guest, main_base, 0);
    shield_.on_at = 0;  // (the keys were in his Life / emitter components)
    unseen_.on_at = 0;
}

std::optional<CoopPuppet::Call> Crawl::Next(CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                            std::uint64_t now_ms, std::uint64_t main_base) {
    std::lock_guard lock(mutex_);
    if (!after_call) {
        held_back_ = std::exchange(slot_taken_, false);
        shield_.tried = false;
        pose_tried_ = false;
        steer_tried_ = false;
        up_tried_ = false;
        world_next_ = 0;
        world_verb_ = 0;
        unseen_.tried = false;
        for (auto& [n, h] : puppets_) {
            h.tried = false;
        }
        for (auto& [n, h] : reals_) {
            h.tried = false;
        }
        for (auto& [k, s] : seats_) {
            s.shield.tried = s.unseen.tried = s.pose_tried = false;
        }
        // fix-dbno-world-check-no-work-0144: our Link as the game keeps him now. With no component table or no work,
        // every game function we call on him (the world checks: main+0x7f76b0 writes [work+0x1c34]) or his BSA would
        // run on a gone body: nothing this frame, the down's holds on him end.
        link_gone_ = want_.actor != 0 && ReadWork(guest, want_.actor) == 0;
        if (link_gone_) {
            EndGoneLink(guest, main_base);
            return std::nullopt;
        }
        StepOffer(guest);
    } else {
        const Pending was = std::exchange(pending_, Pending::none);
        switch (was) {
        case Pending::malloc:
            block_ = result;
            break;
        case Pending::shield:
        case Pending::unseen: {
            Hold& h = was == Pending::shield ? shield_ : unseen_;
            h.on_at = pending_on_ ? pending_at_ : 0;
            if (pending_on_) {
                ++(was == Pending::shield ? counts_.shield_on : counts_.unseen_on);
            }
            Note(std::string(was == Pending::shield ? "the game's invincibility (no reaction)" : "the game's perception emitter") +
                 (pending_on_ ? (was == Pending::shield ? (want_.lying ? " on for our downed Link" : " on: an event holds our Link while the world runs, or an effect bomb is near him")
                                                         : " off for our downed Link")
                              : (was == Pending::shield ? " off: our Link is up" : " on again: our Link is up")));
            break;
        }
        case Pending::puppet: {
            Hold& h = puppets_[pending_number_];
            h.on_at = pending_on_ ? pending_at_ : 0;
            h.on_actor = pending_on_ ? pending_actor_ : 0;
            if (pending_on_) {
                ++counts_.puppets_unseen_on;
            }
            if (std::exchange(pending_moved_, false)) {
                Note("the game's perception emitter on again for player " + std::to_string(pending_number_) +
                     "'s earlier body: their shown body changed");
                break;
            }
            if (pending_on_) {
                unseen_said_[pending_number_] = pending_why_;
            } else {
                unseen_said_.erase(pending_number_);
            }
            Note("the game's perception emitter " + std::string(pending_on_ ? "off" : "on again") + " for player " +
                 std::to_string(pending_number_) + "'s puppet: " + (pending_on_ ? "they are " + pending_why_ : "they are back"));
            break;
        }
        case Pending::real: {
            Hold& h = reals_[pending_number_];
            h.on_at = pending_on_ ? pending_at_ : 0;
            h.on_actor = pending_on_ ? pending_actor_ : 0;
            Note("the game's perception emitter " + std::string(pending_on_ ? "off" : "on again") + " for player " +
                 std::to_string(pending_number_) + "'s real Player: " +
                 (pending_on_ ? "Dark Link is here, he fights our Link only" : "Dark Link is gone, or another body"));
            break;
        }
        case Pending::seat: {
            const auto it = seats_.find(pending_seat_);
            if (it == seats_.end()) {
                break;  // (it left play meanwhile: its components went with its Player)
            }
            SeatHold& s = it->second;
            const std::string who = "local seat " + std::to_string(pending_seat_);
            if (pending_seat_kind_ == Pending::pose) {
                ++counts_.seat_poses;
                if (counts_.seat_poses <= 4 || counts_.seat_poses % 100 == 0) {
                    Note(who + ": the game's AS '" + std::string(pending_rate_ == kPlayRate && s.want.adult && !s.want.lying
                                                                     ? kStandUpPose
                                                                     : s.want.adult ? kLyingPose : kChildLyingPose) +
                         "' played on slot 0 (" + (s.want.lying ? "lying" : "getting up") + "; " +
                         std::to_string(counts_.seat_poses) + " seat plays so far)");
                }
                break;
            }
            Hold& h = pending_seat_kind_ == Pending::shield ? s.shield : s.unseen;
            h.on_at = pending_on_ ? pending_at_ : 0;
            Note(who + ": " +
                 (pending_seat_kind_ == Pending::shield ? "the game's invincibility (no reaction) " : "the game's perception emitter ") +
                 (pending_seat_kind_ == Pending::shield ? (pending_on_ ? "on" : "off") : (pending_on_ ? "off" : "on again")) +
                 (s.want.lying ? ": downed" : ": up"));
            break;
        }
        case Pending::pose:
            if (std::exchange(pending_child_, false)) {
                if (++counts_.child_poses <= 4 || counts_.child_poses % 100 == 0) {
                    Note("our downed child Link: the game's AS '" + std::string(kChildLyingPose) +
                         "' played on slot 0 (lying; the game played '" + pose_seen_ + "'; " +
                         std::to_string(counts_.child_poses) + " so far)");
                }
            } else if (pending_rate_ == kHeldRate) {
                ++counts_.poses;
                const bool first = posed_actor_ != want_.actor;
                posed_actor_ = want_.actor;
                releases_left_ = kMaxReleases;  // (our rate 0 is on his slot until a play sets another)
                if (first) {
                    Note("our downed adult Link: the game's AS '" + std::string(kLyingPose) +
                         "' held at frame 0, no fade-in (lying; the crawl's own clips are the child's)");
                } else if (counts_.poses <= 4 || counts_.poses % 100 == 0) {
                    Note("our downed adult Link: '" + std::string(kLyingPose) + "' held again (the game played '" +
                         pose_seen_ + "'; " + std::to_string(counts_.poses) + " so far)");
                }
            } else {
                ++counts_.releases;
                if (pending_as_ != kStandUpPose) {
                    Note("our Link: the game's own AS '" + pending_as_ + "' stood still at the held pose's rate 0: "
                         "played on at rate 1");
                    break;
                }
                Note("our Link up: the game's AS '" + std::string(kStandUpPose) + "' played on from the held '" +
                     std::string(kLyingPose) + "' (the game's stand-up from lying)");
            }
            break;
        case Pending::crawl:
        case Pending::stand: {
            const bool taken = result == CoopBossNative::addr::kActionTaken;
            if (result == kSlotBusy) {
                ++counts_.busy;
            } else if (!taken) {
                ++counts_.refused;
            }
            if (was == Pending::crawl) {
                crawling_ = taken;
                if (taken) {
                    asks_ = 0;  // (a later fall or water may need a fresh round)
                    spot_rounds_ = 0;
                    moved_ = false;
                    Note("our downed Link: " + Named(asked_verb_) + " asked and taken");
                } else if (result == kSlotBusy) {
                    // Not a refusal of the crawl: the slot took another
                    // request this frame. Skipping is on now: next frame.
                    next_ask_ms_ = 0;
                    if (++refusals_noted_ <= 3) {   // (as the refusals below: a boss fight's events start many rounds)
                        Note("our downed Link: " + Named(asked_verb_) +
                             " waits: the slot took a request this frame (3); asked next frame" +
                             (refusals_noted_ == 3 ? "; more while down are not noted" : ""));
                    }
                } else {
                    blocked_ = true;  // a real refusal: the game's own runs
                    // A refusal repeats while the game keeps our Link busy (60 lines in a boss fight's
                    // log): the first three are noted, the rest only counted (counts_.refused).
                    if (++refusals_noted_ <= 3) {
                        Note("our downed Link: " + Named(asked_verb_) + " refused (" + std::to_string(result) + ")" +
                             (refusals_noted_ == 3 ? "; more refusals while down are not noted" : ""));
                    }
                }
            } else {
                if (standing_ && !taken && result == kSlotBusy && up_asks_ < kMaxAsks) {
                    Note("our Link up: " + Named(asked_verb_) +
                         " waits: the slot took a request this frame (3); asked next frame");
                    return std::nullopt;
                }
                if (standing_ && !taken && result != kSlotBusy) {
                    Note("our Link up: " + Named(asked_verb_) + " refused (" + std::to_string(result) +
                         "): the game's own Wait stands our Link up");
                    standing_ = false;
                    return std::nullopt;
                }
                standing_ = false;  // taken, or out of asks
                // (kSlotBusy: the game's own Walk or Wait, no longer skipped, took the slot first this frame.)
                Note("our Link up: " + Named(asked_verb_) +
                     (taken                 ? " asked and taken"
                      : result == kSlotBusy ? " not needed: the game's own request took the slot this frame (3) and stands our Link up"
                                            : " refused (" + std::to_string(result) + ")"));
            }
            return std::nullopt;  // (one action ask a frame)
        }
        case Pending::world:
            // (the game's check: w0 bit 0)
            if (world_next_ < kWorldChecks.size()) {
                if ((result & 1) != 0) {
                    world_verb_ = kWorldChecks[world_next_].verb;
                    world_next_ = kWorldChecks.size();  // (the first yes, as the game's judgment)
                } else {
                    ++world_next_;
                }
            }
            break;
        case Pending::world_ask:
            if (result == CoopBossNative::addr::kActionTaken) {
                // As a kPassVerbs verb the game let through (Skip): the world moves our Link now.
                crawling_ = false;
                WorldMoves();
                ReleaseMover();
                moved_ = true;
                ++counts_.world_moves;
                Note("our downed Link: the game's own check wants " + Named(asked_verb_) +
                     " where he crawls (the game's crawl never asks it): asked and taken; crawl again after");
            } else if (result == kSlotBusy) {
                ++counts_.busy;  // (the checks run again next frame)
            } else {
                ++counts_.refused;
                if (++world_refusals_noted_ <= 3) {
                    Note("our downed Link: the game's own check wants " + Named(asked_verb_) + ", refused (" +
                         std::to_string(result) + ")" +
                         (world_refusals_noted_ == 3 ? "; more while down are not noted" : ""));
                }
            }
            break;  // (on: StepPose drops the held pose this frame when the crawl ended)
        case Pending::steer:  // (the game's move: no result)
        case Pending::none:
            break;
        }
    }

    bool puppets_held = !want_.unseen_puppets.empty() || !want_.unseen_reals.empty();
    for (const auto& [n, h] : reals_) {
        puppets_held = puppets_held || h.on_at != 0;
    }
    for (const auto& [n, h] : puppets_) {
        puppets_held = puppets_held || h.on_at != 0;
    }
    for (const auto& [k, s] : seats_) {  // (design-trial-seats-0145 S2: a seat down, or one of its keys still on)
        puppets_held = puppets_held || s.want.lying || s.posed || s.shield.on_at != 0 || s.unseen.on_at != 0;
    }
    const bool need_block = want_.lying || want_.shielded || shield_.on_at != 0 || unseen_.on_at != 0 || stand_due_ ||
                            want_.lying != was_lying_ || puppets_held || standing_ || releases_left_ > 0;
    if (block_ == 0) {
        if (!need_block || pending_ != Pending::none || (after_call && result == 0)) {
            return std::nullopt;  // (nothing to do, or the game had no memory: next frame)
        }
        CoopPuppet::Call c;
        c.function = main_base + CoopBossNative::addr::kMalloc;
        c.x[0] = addr::kBlockSize;
        pending_ = Pending::malloc;
        return c;
    }

    // Shield and unseen (any time, events too).
    if (!shield_.tried) {
        if (auto c = Step(guest, shield_, Pending::shield, want_.life, main_base, want_.lying || want_.shielded)) {
            return c;
        }
    }
    if (!unseen_.tried) {
        if (auto c = Step(guest, unseen_, Pending::unseen, want_.emitter, main_base, want_.lying)) {
            return c;
        }
    }
    if (auto c = StepPuppets(guest, main_base)) {
        return c;
    }
    if (auto c = StepReals(guest, main_base)) {
        return c;
    }
    if (auto c = StepSeats(guest, main_base)) {
        return c;
    }
    if (auto c = StepWorld(guest, main_base)) {
        return c;
    }
    if (auto c = StepPose(guest, main_base)) {
        return c;
    }
    if (auto c = StepSteer(guest, main_base, now_ms * 1000)) {
        return c;
    }

    // The crawl.
    const auto new_round = [this] {
        ++counts_.rounds;
        asks_ = 0;
        next_ask_ms_ = 0;
        blocked_ = false;
        moved_ = false;
        cleared_noted_ = false;
    };
    if (want_.lying != was_lying_) {
        was_lying_ = want_.lying;
        refusals_noted_ = 0;  // (the first few misses noted again each time our Link goes down, not each round)
        world_refusals_noted_ = 0;
        new_round();
        spot_rounds_ = 0;
        airborne_ = false;
        ground_seen_ = false;
        stand_due_ = !want_.lying && crawling_ && !standing_;
        crawling_ = false;
        anchor_wait_noted_ = false;
        kept_noted_ = false;
        ground_noted_ = false;
    }
    if (want_.event) {
        crawling_ = false;  // the event moves our Link; asked again after it
        if (asks_ != 0 || blocked_ || moved_) {
            new_round();
        }
        spot_rounds_ = 0;
        airborne_ = false;
        return std::nullopt;
    }
    if (std::exchange(ground_seen_, false) && !crawling_ && !airborne_) {
        // Back on the ground. After a move of our Link: a new round (never
        // more than one each kAskEveryMs: a slope that slides our Link off
        // every frame). A round that ended on the spot: only kRetryMs after
        // its last ask, kSpotRounds times; then our Link has to move first.
        const bool over = blocked_ || asks_ >= kMaxAsks;
        if (moved_) {
            if (asks_ == 0 && !blocked_) {
                moved_ = false;  // (this round asked nothing yet: it is the new one)
                spot_rounds_ = 0;
            } else if (now_ms >= last_ask_ms_ + kAskEveryMs) {
                spot_rounds_ = 0;
                new_round();
            } else {
                ground_seen_ = true;  // (looked at again next frame)
            }
        } else if (over && spot_rounds_ < kSpotRounds && now_ms >= last_ask_ms_ + kRetryMs) {
            ++spot_rounds_;
            new_round();
        }
    }
    if (want_.bsa == 0 || !learnt_) {
        return std::nullopt;
    }
    if (standing_) {
        // Our adult up from the pose: the game's LDamageStandUp, its getting
        // up from lying (the game's own requests on the slot are skipped).
        if (held_back_) {
            // A kPassVerbs verb of the game's ran on the slot (a fall, water):
            // it moves our Link; asked next frame, at most kMaxAsks frames.
            if (++up_asks_ >= kMaxAsks) {
                standing_ = false;
            }
            return std::nullopt;
        }
        ++up_asks_;
        return Ask(guest, UpVerb(true), main_base);
    }
    if (stand_due_) {
        stand_due_ = false;
        if (held_back_) {
            // The game's own Walk or Wait (skipped while down, asked every
            // frame) ran on the slot this frame: that stands our Link up,
            // and ours on top would only get kSlotBusy.
            Note("our Link up: the game's own request stands it up (no " + Named(UpVerb(false)) + " of ours needed)");
            return std::nullopt;
        }
        return Ask(guest, UpVerb(false), main_base);
    }
    if (auto c = UpWatch(guest, main_base)) {
        return c;
    }
    if (want_.lying && !crawling_ && !airborne_ && !blocked_ && !riding_ && asks_ < kMaxAsks && now_ms >= next_ask_ms_) {
        if (!want_.adult && !lie_ && Anchor() && !AnchorReady()) {  // (laid down: asked as for an adult)
            // Issue 337: the game reads verb 234 against the CrawlAnchor's attention; asked before the anchor
            // (made async by the copy director) is live, it is taken and nothing crawls (slot 0 stays DamageS).
            if (!std::exchange(anchor_wait_noted_, true)) {
                Note("our downed Link: Crawl waits for this down's CrawlAnchor to be a live actor");
            }
            return std::nullopt;
        }
        if (!want_.adult && AnchorReady() && std::exchange(anchor_wait_noted_, false)) {
            Note("our downed Link: this down's CrawlAnchor is live");  // (never live: no ask; the director
        }                                                             // logs its request)
        if (awaits_offer_) {
            return std::nullopt;  // (StepOffer: the game does not offer Crawl yet; its own verbs run)
        }
        if (held_back_) {
            // The game's own request ran on our slot this frame (a round
            // that starts now, or a kPassVerbs verb): the slot is busy.
            // Not an ask: the next frame's is skipped for ours.
            ++counts_.held_back;
            return std::nullopt;
        }
        ++asks_;
        next_ask_ms_ = now_ms + kAskEveryMs;
        last_ask_ms_ = now_ms;
        return Ask(guest, DownVerb(want_.adult), main_base);
    }
    return std::nullopt;
}

bool Crawl::PuppetUnseen(std::uint8_t number) const {
    std::lock_guard lock(mutex_);
    return std::any_of(want_.unseen_puppets.begin(), want_.unseen_puppets.end(),
                       [number](const Wanted::Unseen& u) { return u.number == number; });
}

Crawl::Counts Crawl::Totals() const {
    std::lock_guard lock(mutex_);
    Counts c = counts_;
    c.seat_plays_skipped = seat_plays_skipped_.load(std::memory_order_relaxed);
    return c;
}

// --- design-trial-seats-0145 S2: the seats' downed bodies ---

void Crawl::WantSeats(const std::vector<SeatBody>& seats) {
    std::lock_guard lock(mutex_);
    for (auto it = seats_.begin(); it != seats_.end();) {
        const int k = it->first;
        const bool named = std::any_of(seats.begin(), seats.end(), [k](const SeatBody& b) { return b.seat == k; });
        if (named) {
            ++it;
            continue;
        }
        SetSeatHeld(nullptr, k, 0, false);  // (it left play: its Player, and the keys in its components, are gone)
        it = seats_.erase(it);
    }
    for (const SeatBody& b : seats) {
        if (b.seat < 1 || b.seat > kMostSeatBodies) {
            continue;
        }
        SeatHold& s = seats_[b.seat];
        if (s.want.actor != b.actor) {
            s.posed = false;  // (another Player: a scene's new one was never laid down)
            s.releases_left = 0;
        }
        if (s.want.lying && !b.lying && s.posed) {
            s.releases_left = kMaxReleases;  // (up: the adult's stand-up from the held pose)
        }
        s.want = b;
    }
}

bool Crawl::SeatsHeld() const {
    std::lock_guard lock(mutex_);
    for (const auto& [k, s] : seats_) {
        if (s.want.lying || s.posed || s.shield.on_at != 0 || s.unseen.on_at != 0) return true;
    }
    return false;
}

void Crawl::SetSeatHeld(CoopPuppet::Guest* guest, int seat, std::uint64_t actor, bool child) {
    // (the lock is held) The controller is read again each frame the seat is held (a new Player: another).
    const auto i = static_cast<std::size_t>(seat - 1);
    seat_held_child_[i].store(child, std::memory_order_release);
    seat_held_controller_[i].store(actor != 0 && guest ? ReadAsController(*guest, actor) : 0, std::memory_order_release);
    seat_held_actor_[i].store(actor, std::memory_order_release);
    bool any = false;
    for (const auto& a : seat_held_actor_) {
        any = any || a.load(std::memory_order_acquire) != 0;
    }
    seats_held_.store(any, std::memory_order_release);
}

bool Crawl::SeatSkips(std::uint64_t controller, std::uint64_t actor, std::string_view command) noexcept {
    if (!seats_held_.load(std::memory_order_acquire)) {
        return false;
    }
    for (std::size_t i = 0; i < seat_held_actor_.size(); ++i) {
        const bool mine = controller != 0 ? controller == seat_held_controller_[i].load(std::memory_order_acquire)
                                          : actor != 0 && actor == seat_held_actor_[i].load(std::memory_order_acquire);
        if (!mine) {
            continue;
        }
        if (Riding(command) || command == (seat_held_child_[i].load(std::memory_order_acquire) ? kChildLyingPose
                                                                                               : kLyingPose)) {
            return false;  // (a horse's, or the held pose itself: our own play)
        }
        seat_plays_skipped_.fetch_add(1, std::memory_order_relaxed);
        return true;
    }
    return false;
}

std::optional<CoopPuppet::Call> Crawl::StepSeats(CoopPuppet::Guest& guest, std::uint64_t main_base) {
    // (the lock is held; the block exists) Each seat: its shield, its unseen key, then its pose.
    for (auto& [k, s] : seats_) {
        const auto call = [&](std::optional<CoopPuppet::Call> c, Pending kind) {
            if (c) {
                pending_ = Pending::seat;
                pending_seat_ = k;
                pending_seat_kind_ = kind;
            }
            return c;
        };
        if (!s.shield.tried) {
            if (auto c = call(Step(guest, s.shield, Pending::shield, s.want.life, main_base, s.want.lying),
                              Pending::shield)) {
                return c;
            }
        }
        if (!s.unseen.tried) {
            if (auto c = call(Step(guest, s.unseen, Pending::unseen, s.want.emitter, main_base, s.want.lying),
                              Pending::unseen)) {
                return c;
            }
        }
        if (s.pose_tried) {
            continue;
        }
        s.pose_tried = true;
        const std::uint64_t actor = s.want.actor;
        const std::optional<AsSlot> slot =
            actor != 0 && (s.want.lying || s.posed) ? ReadSlot0(guest, actor) : std::nullopt;
        const bool hold = s.want.lying && actor != 0 && !(slot && Riding(slot->name));
        SetSeatHeld(&guest, k, hold ? actor : 0, !s.want.adult);
        if (hold) {
            const std::string_view pose = s.want.adult ? kLyingPose : kChildLyingPose;
            const bool shown = slot && slot->name == pose && (!s.want.adult || slot->rate == kHeldRate);
            if (!shown) {
                s.posed = true;
                if (auto c = call(PlayOn(guest, actor, pose, s.want.adult ? kHeldRate : kPlayRate, main_base),
                                  Pending::pose)) {
                    pending_rate_ = s.want.adult ? kHeldRate : kPlayRate;
                    pending_child_ = false;
                    return c;
                }
            }
            continue;
        }
        if (!s.posed || s.want.lying) {
            continue;
        }
        // Up: an adult held in kLyingPose gets up by the game's own stand-up, played on (again while slot 0 still
        // shows the held one); anything else on slot 0: the game's own plays, the down is over for the body.
        // A278: also a command of the game's own that stands at our rate 0 (HeldRateLeft); a slot not read this frame
        // is looked at again in the next one.
        if (s.want.adult && s.releases_left > 0 && actor != 0 &&
            (!slot || AdultLyingCommand(slot->name) || HeldRateLeft(*slot))) {
            if (slot && HeldRateLeft(*slot)) {
                --s.releases_left;
                if (auto c = call(PlayOn(guest, actor, kStandUpPose, kPlayRate, main_base), Pending::pose)) {
                    pending_rate_ = kPlayRate;
                    pending_child_ = false;
                    return c;
                }
            }
            continue;
        }
        s.posed = false;
        s.releases_left = 0;
    }
    return std::nullopt;
}

std::vector<std::string> Crawl::TakeNotes() {
    std::lock_guard lock(mutex_);
    std::vector<std::string> out;
    out.swap(notes_);
    return out;
}

void Crawl::Note(std::string line) {
    if (notes_.size() < 32) {
        notes_.push_back(std::move(line));
    }
}

Crawl& TheCrawl() {
    static Crawl crawl;
    return crawl;
}

Raising& TheRaising() {
    static Raising raising;
    return raising;
}

}  // namespace CoopDbno::Body
