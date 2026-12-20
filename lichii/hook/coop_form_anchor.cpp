// Squadala co-op: row 342 P-ANCHOR, our Link anchored under the player's enemy form (coop_form_anchor.h).
#include "coop_form_anchor.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "coop_boss_native.h"

namespace CoopFormAnchor {
namespace {

namespace ef = CoopEnemyForms;
namespace bn = CoopBossNative;

constexpr std::uint64_t kActorComponents = bn::addr::kActorComponents;      // 0x270
constexpr std::uint64_t kActorPosition = CoopPuppet::addr::kActorPosition;  // 0x31c
constexpr std::uint64_t kActorFlags = CoopCharColours::kActorFlags;         // 0x4ac (ef::BodyHide bits)
static_assert(ef::BodyHide::kShownBit == CoopCharColours::kShownBit);

std::string Hex(std::uint64_t v) {
    char b[24];
    std::snprintf(b, sizeof b, "0x%llx", static_cast<unsigned long long>(v));
    return b;
}

void Put64(std::array<std::uint8_t, FakeNode::kSize>& out, std::size_t at, std::uint64_t v) {
    std::memcpy(out.data() + at, &v, sizeof v);
}

// design-fix-493-2 10.3 / 11.1 (c_033.cpp main+0x5e8d00, c_004.cpp:8577-8771): our Link's attention receiver.
namespace attn {
constexpr std::uint64_t kReceiver = 0x158;     // [actor+0x270]+0x158 (coop_dbno_body.h attn::kComponentReceiver)
constexpr std::uint64_t kRequestMask = 0x464;  // actor u32: OR of the request masks (G1: bits 0xC4 skip the update)
constexpr std::uint32_t kGateRequestBits = 0xC4;
constexpr std::uint64_t kRequestTree = 0x468;  // the request tree (coop_puppet.cpp: nodes left +0, right +8, key +0x18, mask +0x1c)
constexpr std::uint64_t kAllCount = 0x28, kAllList = 0x30;  // s32 count, entry pointers (entry+0 -> record)
constexpr std::uint64_t kStarts = 0x38;                     // s32 x 11 (+0x38..+0x60): category starts, -1 none
constexpr std::size_t kStartSlots = 11;
constexpr std::uint64_t kLockCount = 0x78, kLockList = 0x80;  // u32 count, node pointers (node+0 -> record)
constexpr std::uint64_t kTimer = 0x180;                       // f32 (G2: > 1.19e-7 = the other path)
constexpr std::uint64_t kFlags = 0x1bc;                       // u16 (G2: bit 0 clear = the other path)
constexpr std::uint64_t kCommand = 0xc8, kResult = 0xcc;      // u32 command (1/2/3) and result flag
constexpr std::uint64_t kRecordFlags = 0x20, kRecordState = 0x40;  // u16 (bit 0 valid), u32 (4 = leaving)
constexpr std::uint32_t kMaxValid = 8;  // entries checked for `valid`
}  // namespace attn

}  // namespace

std::string AttnLine(CoopPuppet::Guest& guest, std::uint64_t link, int frame, std::optional<std::int32_t> state,
                     std::size_t nohit, bool placed) {
    std::string out = "anchor attn: f " + std::to_string(frame);
    std::uint32_t req = 0;
    out += " req464 " + (guest.Read(link + attn::kRequestMask, &req, sizeof req) ? Hex(req) : std::string("-"));
    const std::string tail = " state " + (state ? std::to_string(*state) : std::string("-")) + " nohit " +
                             std::to_string(nohit) + " placed " + (placed ? "1" : "0");
    std::uint64_t parts = 0, recv = 0;
    if (link == 0 || !guest.Read(link + kActorComponents, &parts, sizeof parts) || parts == 0 ||
        !guest.Read(parts + attn::kReceiver, &recv, sizeof recv) || recv == 0) {
        return out + " recv none" + tail;
    }
    std::uint16_t flags = 0;
    float timer = 0;
    std::int32_t all = 0;
    std::array<std::int32_t, attn::kStartSlots> starts{};
    std::uint32_t lock = 0, cmd = 0, res = 0;
    std::uint64_t all_list = 0, lock_list = 0;
    if (!guest.Read(recv + attn::kFlags, &flags, sizeof flags) || !guest.Read(recv + attn::kTimer, &timer, sizeof timer) ||
        !guest.Read(recv + attn::kAllCount, &all, sizeof all) ||
        !guest.Read(recv + attn::kStarts, starts.data(), sizeof starts) ||
        !guest.Read(recv + attn::kLockCount, &lock, sizeof lock) || !guest.Read(recv + attn::kCommand, &cmd, sizeof cmd) ||
        !guest.Read(recv + attn::kResult, &res, sizeof res)) {
        return out + " recv " + Hex(recv) + " unread" + tail;
    }
    guest.Read(recv + attn::kAllList, &all_list, sizeof all_list);
    guest.Read(recv + attn::kLockList, &lock_list, sizeof lock_list);
    // A list's entry i -> its record (0: unread / none).
    const auto record = [&guest](std::uint64_t list, std::uint64_t i) {
        std::uint64_t entry = 0, rec = 0;
        if (list == 0 || !guest.Read(list + 8 * i, &entry, sizeof entry) || entry == 0 ||
            !guest.Read(entry, &rec, sizeof rec)) {
            return std::uint64_t{0};
        }
        return rec;
    };
    std::uint32_t valid = 0;
    for (std::uint32_t i = 0; i < std::min(lock, attn::kMaxValid); ++i) {
        std::uint16_t f = 0;
        const std::uint64_t rec = record(lock_list, i);
        if (rec != 0 && guest.Read(rec + attn::kRecordFlags, &f, sizeof f) && (f & 1) != 0) ++valid;
    }
    // rec0: the first lock node's record, else the first category-1 entry (start +0x3c, its end the first of
    // +0x40..+0x60 not -1, else the count: c_033.cpp:39115-39142).
    std::uint64_t rec0 = 0;
    if (lock >= 1) {
        rec0 = record(lock_list, 0);
    } else if (const std::int32_t start = starts[1]; start >= 0) {
        std::int32_t end = all;
        for (std::size_t i = 2; i < attn::kStartSlots; ++i) {
            if (starts[i] != -1) {
                end = starts[i];
                break;
            }
        }
        if (end > start) rec0 = record(all_list, static_cast<std::uint64_t>(start));
    }
    char num[32];
    std::snprintf(num, sizeof num, "%g", static_cast<double>(timer));
    out += " flags1bc " + Hex(flags) + " t180 " + num + " all " + std::to_string(all) + " cat1 " +
           std::to_string(starts[1]) + " starts";
    for (const std::int32_t v : starts) out += " " + std::to_string(v);
    out += " lock " + std::to_string(lock) + " valid " + std::to_string(valid);
    std::uint16_t rf = 0;
    std::uint32_t rs = 0;
    if (rec0 != 0 && guest.Read(rec0 + attn::kRecordFlags, &rf, sizeof rf) &&
        guest.Read(rec0 + attn::kRecordState, &rs, sizeof rs)) {
        out += " rec0 " + Hex(rf) + " st " + std::to_string(rs);
    } else {
        out += " rec0 - st -";
    }
    return out + " cmd " + std::to_string(cmd) + " res " + std::to_string(res) + tail;
}

std::string RequestList(CoopPuppet::Guest& guest, std::uint64_t actor) {
    std::string out;
    std::uint64_t root = 0;
    std::vector<std::uint64_t> todo;
    if (guest.Read(actor + attn::kRequestTree, &root, sizeof root) && root != 0) todo.push_back(root);
    int listed = 0;
    while (!todo.empty() && listed < 12) {
        const std::uint64_t node = todo.back();
        todo.pop_back();
        std::uint64_t left = 0, right = 0;
        std::uint32_t key = 0, mask = 0;
        if (!guest.Read(node, &left, sizeof left) || !guest.Read(node + 8, &right, sizeof right) ||
            !guest.Read(node + 0x18, &key, sizeof key) || !guest.Read(node + 0x1c, &mask, sizeof mask)) {
            break;
        }
        char req[40];
        std::snprintf(req, sizeof req, " %08x:%08x", key, mask);
        out += req;
        ++listed;
        if (right != 0) todo.push_back(right);
        if (left != 0) todo.push_back(left);
    }
    return out.empty() ? std::string(" none") : out;
}

std::vector<EntityOff::Set> EntityOff::Off(const std::vector<Body>& now) {
    std::vector<Set> calls;
    for (const Body& b : now) {
        if (b.body == 0 || !b.settled || (b.mask & bit_) == 0) {
            continue;  // (not read as the node reads it, or the layer already off: nothing to do)
        }
        auto it = std::find_if(kept_.begin(), kept_.end(), [&](const Set& k) { return k.first == b.body; });
        if (it == kept_.end()) {
            kept_.emplace_back(b.body, b.mask);
        } else {
            it->second = b.mask;  // the game turned it on again: its newer mask is the one given back
        }
        calls.emplace_back(b.body, b.mask & ~bit_);
    }
    return calls;
}

std::vector<EntityOff::Set> EntityOff::Back(const std::vector<Body>& now) {
    std::vector<Set> calls;
    for (const Set& k : kept_) {
        const auto it = std::find_if(now.begin(), now.end(), [&](const Body& b) { return b.body == k.first; });
        if (it != now.end() && it->mask == (k.second & ~bit_)) {
            calls.push_back(k);
        }
    }
    kept_.clear();
    return calls;
}

TgtOpen::Do TgtOpen::Step(const std::optional<EntityOff::Body>& tgt) {
    Do d;
    switch (st_) {
    case St::none:
        if (tgt && tgt->body != 0 && tgt->settled && (tgt->mask & kSensorAttackBits) != 0) {
            Ask(*tgt);
            d.set = EntityOff::Set{body_, want_};
        }
        return d;
    case St::asked:
        if (tgt && tgt->body == body_ && tgt->settled && tgt->mask == want_) {
            st_ = St::open;  // (read back: from this frame on no attack layer is on the body, its no-hit may go)
            d.no_hit = false;
            return d;
        }
        if (++wait_ >= addr::kReadBackFrames) st_ = St::failed;
        return d;
    case St::open:
        if (!tgt || tgt->body != body_) {
            st_ = St::failed;  // (the body went: nothing of ours to judge, no-hit again)
            return d;
        }
        if (tgt->settled && (tgt->mask & kSensorAttackBits) != 0) {
            // The game put an attack layer back (its own mask write): no-hit again this frame, masked again.
            if (++reasks_ > kMaxReasks) {
                st_ = St::failed;
                return d;
            }
            Ask(*tgt);
            d.set = EntityOff::Set{body_, want_};
            return d;
        }
        d.no_hit = false;
        return d;
    case St::failed:
        return d;
    }
    return d;
}

std::optional<EntityOff::Set> TgtOpen::Back(const std::optional<EntityOff::Body>& tgt) {
    std::optional<EntityOff::Set> out;
    if (body_ != 0 && tgt && tgt->body == body_ && tgt->mask == want_) {
        out = EntityOff::Set{body_, kept_};  // (a mask the game set itself in between is the game's: kept)
    }
    const bool failed = st_ == St::failed;
    *this = TgtOpen{};
    if (failed) st_ = St::failed;  // (the session's fallback sticks: no-hit as before on every later form)
    return out;
}

bool TgtOpen::Fail() {
    if (st_ != St::open) return false;
    st_ = St::failed;
    return true;
}

MoveState::Do MoveState::Step(bool in_form, std::optional<std::int32_t> now) {
    if (!now) {
        return Do::none;
    }
    if (in_form) {
        if (!std::exchange(seen_, true) && *now == addr::kStateFree) {
            return Do::none;  // (Free before our first ask: the game's own, never given back by us)
        }
        if (*now != addr::kStateFree) {
            ours_ = true;
            return Do::free;
        }
        return Do::none;
    }
    seen_ = false;
    if (!std::exchange(ours_, false)) {
        return Do::none;
    }
    return *now == addr::kStateFree ? Do::back : Do::none;
}

std::string HoldVerdict(bool capped, float dy, std::optional<float> read_off, std::optional<float> slope) {
    std::string why;
    const auto add = [&why](const char* w) { why += why.empty() ? w : std::string(", ") + w; };
    if (capped) add("capped");
    if (!(std::fabs(dy) <= kCleanDyM)) add("dy");
    if (read_off && !(*read_off <= kCleanReadM)) add("read off");
    if (slope && !(std::fabs(*slope) <= kCleanSlope)) add("slope");
    return why.empty() ? "clean" : "not clean (" + why + ")";
}

std::array<std::uint8_t, FakeNode::kSize> FakeNode::Build(std::uint64_t at, std::uint64_t actor) {
    std::array<std::uint8_t, kSize> out{};
    Put64(out, 0x08, at + 0x40);
    Put64(out, 0x40 + 0x08, at + 0x80);
    Put64(out, 0x80 + addr::kNodeActor, actor);
    return out;
}

void Anchor::Begin(CoopPuppet::Guest& guest, std::uint64_t main, std::uint64_t link, std::uint64_t form,
                   const std::array<float, 3>& form_at, const std::optional<std::array<float, 9>>& form_rows,
                   bool keep_hidden) {
    pending_ = Pending::none;
    spirit_free_ = false;  // (BeginHidden sets it after; a form's own Begin never)
    calls_.clear();
    lock_.reset();
    const std::optional<std::uint32_t> live_lock = std::exchange(live_lock_, std::nullopt);  // (this Begin's only)
    tgt_open_ = std::exchange(tgt_open_set_, false);  // (design-form-world-parity-0143 phase 3: this Begin's only)
    const bool form_no_hit = std::exchange(form_no_hit_set_, false);  // (phase 4: this Begin's only)
    const bool zl = std::exchange(zl_set_, false);           // (design-forms-known-issues-0141: this Begin's only)
    target_at_ = std::exchange(target_set_, std::nullopt);
    std::vector<NearPlayer> near_players = std::exchange(near_set_, {});  // (fix-form-target-player-0142)
    std::optional<std::vector<NearPlayer>> enemies_now = std::exchange(enemies_set_, std::nullopt);  // (0143 phase 3)
    // design-form-lockon-enemies-0143 phase 1 (this Begin's only)
    const bool lead_pass = std::exchange(lead_pass_set_, false), lead_by_ms = std::exchange(lead_by_ms_set_, false);
    const std::optional<GameLock> game_lock = std::exchange(game_lock_set_, std::nullopt);
    // fix-form-player-lockon-0144 (this Begin's only)
    const int lead_override = std::exchange(lead_override_set_, 0);
    const std::uint8_t hold_player = std::exchange(hold_player_set_, 0);
    const std::optional<std::array<float, 3>> face_at = std::exchange(face_set_, std::nullopt);
    const std::optional<float> view_yaw = std::exchange(view_set_, std::nullopt);
    face_at_.reset();
    nearest_due_ = false;
    near_.reset();
    const bool placed_last = std::exchange(placed_, false);
    malloc_tried_ = state_done_ = false;
    if (main != main_) {
        // A new game (or none): the node block was the old game's heap, never written or called again
        // (as coop_form_copies_game.cpp NewFrame on a main change).
        block_ = 0;
        frees_ = 0;
    }
    if (main == 0 || link != link_) {
        // No game, or another Link (or none): nothing of ours is on him, never a call on his old bodies.
        hidden_ = false;
        reshown_ = 0;
        body_.Reset();
        gear_.clear();
        Drop();
    }
    main_ = main;
    link_ = main == 0 ? 0 : link;
    const std::uint64_t was = form_;
    form_ = link_ == 0 ? 0 : form;
    form_at_ = form_at;
    form_rows_.reset();
    if (form_rows && std::all_of(form_rows->begin(), form_rows->end(), [](float v) { return std::isfinite(v); })) {
        form_rows_ = form_rows;
    }
    const std::optional<float> aim = std::exchange(aim_set_, std::nullopt);
    // Today's place (the gap log's reference, and the place with no hold): kLeadM along the aim or the facing.
    const std::array<float, 3> lead = aim ? AimPlace(form_at_, *aim) : LeadPlace(form_at_, form_rows_);
    const std::array<float, 3> set_last = place_at_;
    place_at_ = lead;
    if (form_ != was) {
        // design-forms-known-issues-0141: a form swap or end ends the ZL hold (its winner line), a new hold starts at
        // the new form's own R if ZL is still held.
        HoldEnd(form_ == 0 ? "form end" : "form swap");
        if (was != 0 && std::exchange(out_, false) && link_ != 0 && link_ == link) {
            // The leave (or swap gap) with Link last set R out: back on the form's own place before anything else
            // (before Show gives him back), never R ahead.
            place_at_ = last_form_at_;
            if (guest.Write(link_ + kActorPosition, place_at_.data(), sizeof place_at_)) {
                CoopPuppet::Call c;
                c.function = main_ + CoopPuppet::addr::kSetMatrix;
                c.x[0] = link_;
                c.x[1] = 0;
                calls_.push_back(c);
            }
        }
        slope_from_.reset();
        slope_.reset();
        formed_ = 0;
        form_entities_.Reset();  // design-forms-0433 F4: another form (or none): its bodies are new
        form_entities_said_ = false;
        layers_said_ = false;  // another form (or none): its sensor layers are logged afresh (design-form-attack A1 step 4)
        link_layers_said_ = false;  // owner8 P3: Link's sensor layers line again for the next spell
        switch_body_ = 0;      // design-fix-492 F1b: the new form's body is asked afresh (nothing given back: deleted)
        switch_wait_ = 0;
        // design-form-world-parity-0143 phase 4: the old form's bodies went with it (nothing given back: deleted).
        form_no_hit_.Reset();
        form_direct_.clear();
        form_game_bit_.reset();
    }
    if (link_ == 0) {
        return;
    }
    if (form_ != 0) {
        ++formed_;
        Hide(guest);
        FormNoHit(guest, form_no_hit);  // (design-form-world-parity-0143 phase 4: hit spacing on the form)
        CheckSelfLock(guest, live_lock);
        // design-forms-known-issues-0141 phase 1: the ZL hold (ZL up: off the same frame, Link at kLeadM again).
        if (zl && !hold_.on) {
            hold_ = {};
            hold_.on = true;
            hold_.from = formed_;
            if (++hold_serial_ == 0) ++hold_serial_;  // (design-form-lockon-enemies-0143: 0 is 'no hold')
            hold_.id = hold_serial_;
            hold_.rows0 = form_rows_;  // (fix-form-player-lockon-0144: Link's rows with no target, HoldRows)
        } else if (!zl && hold_.on) {
            HoldEnd("zl up");
        }
        if (hold_.on) {
            ++hold_.frames;
            if (enemies_now) hold_.enemies = std::move(*enemies_now);  // (0143 phase 3: kept for the hold)
            // design-form-lockon-enemies-0143 phase 2: Link stood out last frame (out_): did his area sensors hold the
            // no-hit (Hide's read this frame)? The worst frame (most not set) is kept for the line.
            if (out_ && area_held_ != 0) {
                const std::size_t miss = area_held_ - area_set_;
                if (!hold_.area_nohit || miss > hold_.area_nohit->second - hold_.area_nohit->first) {
                    hold_.area_nohit = std::make_pair(area_set_, area_held_);
                }
            }
            // design-form-lockon-enemies-0143 phase 1: the line's fields. The list as the game left it last frame:
            // at the hold's first frame that is the press (Link still inside the body), at the pass, and the last.
            const std::optional<LockList> list = LockListOf(guest, link_);
            if (hold_.frames == 1) hold_.at_press = list;
            if (lead_pass && !hold_.lead) {
                hold_.lead = true;
                hold_.lead_by_ms = lead_by_ms;
                hold_.override_at_pass = lead_override;
                hold_.lead_frames = hold_.out_frames;
                hold_.at_pass = list;
                nearest_due_ = true;
            } else if (hold_.lead && hold_.frames % kNearestEvery == 0) {
                nearest_due_ = true;
            }
            hold_.at_end = list;
            if (game_lock) hold_.game = game_lock;
            // fix-form-player-lockon-0144: the hold player, the target Link faces, the view's turn per hold frame.
            if (hold_player != 0) hold_.player = hold_player;
            face_at_ = face_at;
            if (view_yaw && std::isfinite(*view_yaw)) {
                if (hold_.view_last) {
                    const float turn = ViewTurnDeg(*hold_.view_last, *view_yaw);
                    hold_.view_max = std::max(hold_.view_max.value_or(0.0f), turn);
                }
                hold_.view_last = view_yaw;
            }
            if (std::uint32_t id = 0; guest.Read(link_ + addr::kActorId, &id, sizeof id)) hold_.link_id = id;
        }
        // The slope under the form: its height change per metre over its last 0.5 m walked (log only).
        if (!slope_from_) {
            slope_from_ = form_at_;
        } else {
            const float sx = form_at_[0] - (*slope_from_)[0], sz = form_at_[2] - (*slope_from_)[2];
            const float walked = std::sqrt(sx * sx + sz * sz);
            if (std::isfinite(walked) && walked >= 0.5f) {
                slope_ = (form_at_[1] - (*slope_from_)[1]) / walked;
                slope_from_ = form_at_;
            }
        }
        std::array<float, 3> link_at{};
        if (placed_last && guest.Read(link_ + kActorPosition, link_at.data(), sizeof link_at)) {
            const float dx = link_at[0] - lead[0], dz = link_at[2] - lead[2];
            const float off = std::sqrt(dx * dx + dz * dz);
            if (std::isfinite(off) && !out_) {  // (the gap log is for the kLeadM place only)
                ++gap_.frames;
                gap_.sum_m += off;
                gap_.max_m = std::max(gap_.max_m, off);
            }
            if (hold_.on && out_) {
                const float rx = link_at[0] - set_last[0], ry = link_at[1] - set_last[1], rz = link_at[2] - set_last[2];
                const float read = std::sqrt(rx * rx + ry * ry + rz * rz);
                if (std::isfinite(read)) {
                    hold_.read_off = std::max(hold_.read_off.value_or(0.0f), read);
                }
            }
        }
        // fix-form-target-player-0142: ZL held with no live lock: the nearest player up close ahead of the form.
        if (hold_.on && !lock_) {
            // (design-form-lockon-enemies-0143 phase 3: one list for players and enemies, the nearest wins)
            near_players.insert(near_players.end(), hold_.enemies.begin(), hold_.enemies.end());
            // (fix-form-swap-camera-again-0144: "ahead" of the hold's first facing, the way the view looks)
            near_ = NearPlayerAhead(form_at_, HoldPlaceRows(hold_.rows0, form_rows_), reach_.r, near_players);
            if (near_ && (!hold_.near || near_->flat_m < hold_.near->flat_m)) hold_.near = near_;
        }
        place_at_ = PlaceNow(aim);
        out_ = hold_.on;
        if (hold_.on) {
            // (design-form-lockon-enemies-0143: OutFrames, the frames Link is set past kLeadM, out of the body)
            const float ox = place_at_[0] - form_at_[0], oz = place_at_[2] - form_at_[2];
            if (std::sqrt(ox * ox + oz * oz) > addr::kLeadM + 0.01f) ++hold_.out_frames;
        }
        last_form_at_ = form_at_;
        if (hold_.on) {
            hold_.dy = place_at_[1] - form_at_[1];
            if (lock_ && !hold_.said) {
                hold_.said = true;
                say_(HoldLine("target " + Hex(*lock_) + " after " + std::to_string(hold_.frames) + " frames"));
            }
        }
    } else if (keep_hidden && hidden_) {
        Hide(guest);  // (form to form: the next form is on its way; Link is not seen between, design-form-unlock-counts)
    } else {
        self_locks_ = 0;
        Show(guest);
    }
    // design-fix-493-2 10.4 + 11.4: the phase 2 gate log (read only).
    if (attn_.spells < AttnLog::kSpells || attn_.frame >= 0) {
        const auto line = [&](int f) {
            return AttnLine(guest, link_, f, StateNow(guest), no_hit_.Count(), placed_last);
        };
        if (form_ == 0) {
            attn_.frame = -1;
            if (!keep_hidden || !hidden_) attn_.before = line(-1);  // (form to form: the gap is no Link frame)
        } else {
            if (form_ != was && attn_.spells < AttnLog::kSpells) {
                ++attn_.spells;
                attn_.frame = 0;
                attn_.late = 0;
                attn_.reqs_said = false;
                if (!attn_.before.empty()) say_(std::exchange(attn_.before, std::string()));
            } else if (form_ != was) {
                attn_.frame = -1;  // (a fourth spell: nothing)
            }
            if (attn_.frame >= 0) {
                const int f = attn_.frame++;
                bool due = f <= AttnLog::kEarly || (f <= AttnLog::kDenseTo && f % AttnLog::kDenseEvery == 0);
                if (!due && f % AttnLog::kEvery == 0 && attn_.late < AttnLog::kLate) {
                    ++attn_.late;
                    due = true;
                }
                if (due) {
                    say_(line(f));
                    std::uint32_t req = 0;
                    if (!attn_.reqs_said && guest.Read(link_ + attn::kRequestMask, &req, sizeof req) &&
                        (req & attn::kGateRequestBits) != 0) {
                        attn_.reqs_said = true;
                        say_("anchor attn: req464 " + Hex(req) + " has bits 0xc4 (G1): Link's requests" +
                             RequestList(guest, link_));
                    }
                }
            }
        }
    }
}

void Anchor::BeginHidden(CoopPuppet::Guest& guest, std::uint64_t main, std::uint64_t link, bool hide, bool free) {
    Begin(guest, main, link, 0, {}, std::nullopt, hide);  // (keep_hidden: a Link hidden last frame is hidden again)
    spirit_free_ = hide && free && link_ != 0;
    if (hide && link_ != 0 && !hidden_) {
        Hide(guest);  // (the first frame)
    }
}

void Anchor::CheckSelfLock(CoopPuppet::Guest& guest, std::optional<std::uint32_t> live_id) {
    // design-fix-493-2 phase 1: only the live lock (Navi LockingOn 1 + her manager's target id, from the caller); the
    // cursor link is never read (it names our own Link by default). No live lock: no target (moves go ahead).
    if (!live_id) {
        return;
    }
    std::uint32_t form_id = addr::kNoLock, link_id = addr::kNoLock;
    if (!guest.Read(form_ + addr::kActorId, &form_id, sizeof form_id)) {
        return;  // (the form's id unread: no lock rather than one that may be the form itself)
    }
    guest.Read(link_ + addr::kActorId, &link_id, sizeof link_id);
    const bool on_form = SelfLock(*live_id, form_id), on_link = SelfLock(*live_id, link_id);
    if (!on_form && !on_link) {
        lock_ = live_id;
        return;
    }
    if (self_locks_++ % 600 == 0) {
        say_("our lock-on is on our own " + std::string(on_form ? "form" : "hidden Link") + " (id " + Hex(*live_id) +
             ", " + std::to_string(self_locks_) + " frames this spell): no target, moves go ahead");
    }
}

std::optional<CoopPuppet::Call> Anchor::Next(CoopPuppet::Guest& guest) {
    if (main_ == 0 || link_ == 0 || pending_ != Pending::none) {
        return std::nullopt;
    }
    if (!calls_.empty()) {
        const CoopPuppet::Call c = calls_.front();
        calls_.erase(calls_.begin());
        pending_ = Pending::call;
        return c;
    }
    if (!state_done_) {
        if (form_ == 0 && !spirit_free_ && !state_.Ours()) {
            state_.Reset();  // (nothing of ours on his controller)
            state_done_ = true;
        } else if (block_ == 0) {
            if (malloc_tried_) {
                state_done_ = true;  // (asked again next frame)
            } else {
                malloc_tried_ = true;
                CoopPuppet::Call c;
                c.function = main_ + bn::addr::kMalloc;
                c.x[0] = FakeNode::kSize;
                pending_ = Pending::malloc;
                return c;
            }
        } else {
            state_done_ = true;
            const auto now = StateNow(guest);
            switch (state_.Step(form_ != 0 || spirit_free_, now)) {
            case MoveState::Do::free:
                if (frees_++ < 4) {
                    say_("anchor: our Link's controller to the game's Free move state (" + std::to_string(frees_) +
                         ")");
                }
                if (auto c = FreeCall(guest, addr::kFreeEnter)) {
                    return c;
                }
                break;
            case MoveState::Do::back:
                say_("anchor: our Link's controller back on the ground move state");
                if (auto c = FreeCall(guest, addr::kFreeLeave)) {
                    return c;
                }
                break;
            case MoveState::Do::none:
                break;
            }
            if (form_ != 0 && !now) {
                Failed(kFailState, "his move state (no Free asked)");
            }
        }
    }
    if (form_ != 0 && !placed_) {
        placed_ = true;
        // Our Link on the form's place (its actor place: its ground point, no height added), through the game's own
        // setter (as ExecuteActorForceSetMtx): he keeps the camera, the loading zones and the attention there.
        // fix-form-control-0140: kLeadM ahead along the form's facing (LeadPlace), so the kinds' attacks aim forward.
        if (guest.Write(link_ + kActorPosition, place_at_.data(), sizeof place_at_)) {
            // The form's rotation rows as read (no maths of ours): Link faces as the form does, so the camera's
            // re-centre (a ZL tap with no target) goes behind the form. fix-form-player-lockon-0144: while the hold is
            // on, the game's lock camera stays behind Link's facing, so he faces the live lock's target, else keeps the
            // form's rows of the hold's first frame (HoldRows; fix-form-swap-camera-again-0144: never the hold
            // player's bearing with no live lock, which flipped the view as the form ran past them).
            if (const auto rows = HoldRows(hold_.on, form_at_, form_rows_, hold_.rows0,
                                           HoldFaceTarget(lock_.has_value(), target_at_))) {
                guest.Write(link_ + CoopPuppet::addr::kActorRotation, rows->data(), sizeof *rows);
            }
            CoopPuppet::Call c;
            c.function = main_ + CoopPuppet::addr::kSetMatrix;
            c.x[0] = link_;
            c.x[1] = 0;
            pending_ = Pending::call;
            return c;
        }
    }
    return std::nullopt;
}

std::optional<CoopPuppet::Call> Anchor::PlaceAim(CoopPuppet::Guest& guest, float yaw) {
    if (form_ == 0 || link_ == 0 || !placed_ || !std::isfinite(yaw)) {
        return std::nullopt;
    }
    place_at_ = PlaceNow(yaw);  // (design-forms-known-issues-0141 review change 2: ZL held = LockPlace, not AimPlace)
    if (hold_.on) hold_.dy = place_at_[1] - form_at_[1];
    if (!guest.Write(link_ + kActorPosition, place_at_.data(), sizeof place_at_)) {
        return std::nullopt;
    }
    CoopPuppet::Call c;
    c.function = main_ + CoopPuppet::addr::kSetMatrix;
    c.x[0] = link_;
    c.x[1] = 0;
    return c;
}

void Anchor::Answer(std::uint64_t result) {
    if (std::exchange(pending_, Pending::none) == Pending::malloc) {
        block_ = result;
        if (block_ == 0) {
            say_("no memory from the game for the anchor's node block: asked again next frame");
        }
    }
}

std::optional<CoopPuppet::Call> Anchor::FreeCall(CoopPuppet::Guest& guest, std::uint64_t function) {
    const auto node = FakeNode::Build(block_, link_);
    if (!guest.Write(block_, node.data(), node.size())) {
        return std::nullopt;
    }
    CoopPuppet::Call c;
    c.function = main_ + function;
    c.x[0] = block_;
    pending_ = Pending::call;
    return c;
}

std::optional<NearPick> NearPlayerAhead(const std::array<float, 3>& at, const std::optional<std::array<float, 9>>& rows,
                                        float r, const std::vector<NearPlayer>& players) {
    if (!rows || !std::isfinite(r) || r <= 0) return std::nullopt;
    const float fx = (*rows)[2], fz = (*rows)[8];
    const float l = std::sqrt(fx * fx + fz * fz);
    if (!std::isfinite(l) || l < 1e-3f) return std::nullopt;
    std::optional<NearPick> best;
    for (const NearPlayer& p : players) {
        const float dx = p.at[0] - at[0], dz = p.at[2] - at[2];
        if (!std::isfinite(dx) || !std::isfinite(dz) || !std::isfinite(p.at[1])) continue;
        const float ahead = (dx * fx + dz * fz) / l;
        const float flat = std::sqrt(dx * dx + dz * dz);
        // (ahead of the form, but short of where Link stands r out; within reach)
        if (!(ahead > 0.0f) || !(ahead < r) || !(flat <= kNearReachFactor * r)) continue;
        if (!best || flat < best->flat_m) best = NearPick{p.number, p.at, ahead, flat, p.name};
    }
    return best;
}

std::array<float, 3> Anchor::PlaceNow(std::optional<float> aim) const {
    if (hold_.on) {
        // fix-form-target-player-0142: no live lock yet: the nearest player up close ahead (NearPlayerAhead), if any.
        // fix-form-swap-camera-again-0144: else the hold player / ZL foe; no target: along the hold's first facing.
        return LockPlace(form_at_, HoldPlaceRows(hold_.rows0, form_rows_), reach_.r,
                         HoldPlaceTarget(lock_.has_value(), target_at_,
                                         near_ ? std::optional<std::array<float, 3>>(near_->at) : std::nullopt,
                                         face_at_));
    }
    return aim && std::isfinite(*aim) ? AimPlace(form_at_, *aim) : LeadPlace(form_at_, form_rows_);
}

// design-forms-known-issues-0141 section 3: `anchor lock: zl f<n>: <head>, Link <R> m out (kind <radius+0.25> m, capped
// yes|no), dy <m>, read off <m>|n/a, slope <per m>|n/a: clean | not clean (...)`.
std::string Anchor::HoldLine(const std::string& head) const {
    char tail[200];
    char read[16] = "n/a", slope[16] = "n/a";
    if (hold_.read_off) std::snprintf(read, sizeof read, "%.2f m", static_cast<double>(*hold_.read_off));
    if (slope_) std::snprintf(slope, sizeof slope, "%.2f", static_cast<double>(*slope_));
    std::snprintf(tail, sizeof tail, ", Link %.2f m out (kind %.2f m, capped %s), dy %.2f m, read off %s, slope %s: ",
                  static_cast<double>(reach_.r), static_cast<double>(reach_.kind_m), reach_.capped ? "yes" : "no",
                  static_cast<double>(hold_.dy), read, slope);
    // fix-form-target-player-0142: whether a player up close ahead was offered (Link half-way to them) this hold.
    // design-form-lockon-enemies-0143 phase 3: or an enemy (not proven 2's check: an enemy offered and then 'target').
    std::string near = "; no player ahead within R";
    if (hold_.near && !hold_.near->name.empty()) {
        char text[96];
        std::snprintf(text, sizeof text, " %.2f m ahead (%.2f m away): Link half-way to it",
                      static_cast<double>(hold_.near->ahead_m), static_cast<double>(hold_.near->flat_m));
        near = "; enemy " + hold_.near->name + text;
    } else if (hold_.near) {
        char text[96];
        std::snprintf(text, sizeof text, "; player P%u %.2f m ahead (%.2f m away): Link half-way to them",
                      static_cast<unsigned>(hold_.near->number), static_cast<double>(hold_.near->ahead_m),
                      static_cast<double>(hold_.near->flat_m));
        near = text;
    }
    // design-form-lockon-enemies-0143 phase 2 (not proven 4, taken from code: Player_ForArea is on sensor layer Player,
    // so SensorNoHit keeps it no-hit the whole spell and nothing fires while Link stands out). Its check: the worst
    // frame out; 'not all set' = an area sensor could hit while out (phase 2's no-hit is owed: DESIGN QUESTION).
    if (hold_.area_nohit) {
        const auto [set, held] = *hold_.area_nohit;
        near += "; area sensors no-hit " + std::to_string(set) + "/" + std::to_string(held) + " while out" +
                (set == held ? "" : " (not all set)");
    } else {
        near += "; area sensors n/a";
    }
    // design-form-lockon-enemies-0143 phase 1: when the game got our ZL, Link's list then, what the game did, and
    // the nearest enemy (section 6, 'Reading the line').
    const auto list = [](const std::optional<LockList>& l) {
        return l ? std::to_string(l->lock) + "/" + std::to_string(l->valid) : std::string("-");
    };
    std::string lead = "; lead not passed";
    if (hold_.lead) {
        lead = "; lead " + std::to_string(hold_.lead_frames) + " frames (" + (hold_.lead_by_ms ? "150 ms" : "frames") + ")";
    }
    lead += ", list at press " + list(hold_.at_press) + ", at pass " + list(hold_.at_pass) + ", at end " +
            list(hold_.at_end) + "; " + GameLockText(hold_.game, hold_.link_id);
    const auto nearest = [](const std::optional<NearestPick>& p) {
        if (!p) return std::string("none within 8 m");
        char text[48];
        std::snprintf(text, sizeof text, " %.2f m, %.2f m ahead", static_cast<double>(p->flat_m),
                      static_cast<double>(p->ahead_m));
        return p->name + text;
    };
    lead += hold_.nearest_read ? "; nearest " + nearest(hold_.nearest_pass) + ", at end " + nearest(hold_.nearest_end)
                               : std::string("; nearest n/a");
    // fix-form-player-lockon-0144: the hold player, whether the Navi override was on before the game got ZL, the last
    // press's aim, and the view's largest turn in one hold frame.
    lead += "; hold player " + (hold_.player != 0 ? "P" + std::to_string(hold_.player) : std::string("none")) +
            ", override " +
            (hold_.override_at_pass > 0 ? std::to_string(hold_.override_at_pass) + " frames before pass"
                                        : std::string("not on")) +
            ", aim " + hold_.aim + ", view max ";
    if (hold_.view_max) {
        char view[24];
        std::snprintf(view, sizeof view, "%.2f deg/frame", static_cast<double>(*hold_.view_max));
        lead += view;
    } else {
        lead += "n/a";
    }
    return "anchor lock: zl f" + std::to_string(hold_.from) + ": " + head + tail +
           HoldVerdict(reach_.capped, hold_.dy, hold_.read_off, slope_) + near + lead;
}

void Anchor::SetNearest(std::optional<NearestPick> pick) {
    if (!hold_.on) return;
    if (!hold_.nearest_read) {
        hold_.nearest_read = true;
        hold_.nearest_pass = pick;
    }
    hold_.nearest_end = std::move(pick);
}

std::optional<LockList> LockListOf(CoopPuppet::Guest& guest, std::uint64_t link) {
    std::uint64_t parts = 0, recv = 0, nodes = 0;
    LockList l;
    if (link == 0 || !guest.Read(link + kActorComponents, &parts, sizeof parts) || parts == 0 ||
        !guest.Read(parts + attn::kReceiver, &recv, sizeof recv) || recv == 0 ||
        !guest.Read(recv + attn::kLockCount, &l.lock, sizeof l.lock)) {
        return std::nullopt;
    }
    guest.Read(recv + attn::kLockList, &nodes, sizeof nodes);
    for (std::uint32_t i = 0; i < std::min(l.lock, attn::kMaxValid); ++i) {
        std::uint64_t node = 0, rec = 0;
        std::uint16_t f = 0;
        if (nodes != 0 && guest.Read(nodes + 8 * i, &node, sizeof node) && node != 0 &&
            guest.Read(node, &rec, sizeof rec) && rec != 0 && guest.Read(rec + attn::kRecordFlags, &f, sizeof f) &&
            (f & 1) != 0) {
            ++l.valid;
        }
    }
    return l;
}

std::vector<CoopNaviPos::PickEntry> LockEntriesOf(CoopPuppet::Guest& guest, std::uint64_t link) {
    std::uint64_t parts = 0, recv = 0;
    if (link == 0 || !guest.Read(link + kActorComponents, &parts, sizeof parts) || parts == 0 ||
        !guest.Read(parts + attn::kReceiver, &recv, sizeof recv) || recv == 0) {
        return {};
    }
    return CoopNaviPos::ReadLockOnList(
        [&guest](std::uint64_t a, void* out, std::size_t n) { return guest.Read(a, out, n); }, recv);
}

std::string GameLockText(const std::optional<GameLock>& g, std::optional<std::uint32_t> link_id) {
    if (!g) return "game lock: unread";
    std::string out = "game lock: cursor ";
    if (!g->cursor) {
        out += "unread";
    } else if (link_id && *g->cursor == *link_id) {
        out += "own";
    } else {
        out += Hex(*g->cursor);
    }
    out += " navi ";
    if (g->navi == addr::kNoLock) {
        out += "none";
    } else {
        out += Hex(g->navi) + (g->navi_player != 0 ? " (P" + std::to_string(g->navi_player) + " body)" : " (actor)");
    }
    return out + " LockingOn " + (g->locking_on ? std::to_string(*g->locking_on) : std::string("unread"));
}

std::optional<NearestPick> NearestEnemy(const std::array<float, 3>& at, const std::optional<std::array<float, 9>>& rows,
                                        const std::vector<EnemyNear>& enemies) {
    float fx = 0, fz = 0;
    if (rows) {
        const float l = std::sqrt((*rows)[2] * (*rows)[2] + (*rows)[8] * (*rows)[8]);
        if (std::isfinite(l) && l > 1e-4f) {
            fx = (*rows)[2] / l;
            fz = (*rows)[8] / l;
        }
    }
    std::optional<NearestPick> best;
    for (const EnemyNear& e : enemies) {
        if (e.name.rfind("Enemy_", 0) != 0) continue;
        const float dx = e.at[0] - at[0], dz = e.at[2] - at[2];
        const float flat = std::sqrt(dx * dx + dz * dz);
        if (!std::isfinite(flat) || flat > kNearestM) continue;
        if (!best || flat < best->flat_m) best = NearestPick{e.name, flat, dx * fx + dz * fz};
    }
    return best;
}

std::string SensorsLine(const std::vector<std::optional<std::uint32_t>>& layers) {
    std::string out = "anchor sensors: " + std::to_string(layers.size());
    for (std::size_t i = 0; i < layers.size(); ++i) {
        out += (i == 0 ? ": " : ", ") + (layers[i] ? std::to_string(*layers[i]) : std::string("?")) + " nohit " +
               (SensorNoHit(layers[i]) ? "1" : "0");
    }
    return out;
}

void Anchor::HoldEnd(const char* why) {
    if (hold_.on && !hold_.said) {
        say_(HoldLine("no target in " + std::to_string(hold_.frames) + " frames (" + why + ")"));
    }
    hold_ = {};
}

CoopCharColours::Game Anchor::GameOf(CoopPuppet::Guest& guest) const {
    CoopCharColours::Game g;
    g.main_base = main_;
    g.read = [&guest](std::uint64_t a, void* out, std::size_t n) { return guest.Read(a, out, n); };
    g.write = [&guest](std::uint64_t a, const void* in, std::size_t n) { return guest.Write(a, in, n); };
    return g;
}

// Hidden while the form is on: his model bits (ef::BodyHide: only the bits we cleared come back), his sensor bodies'
// no-hit, his entity bodies off the Character layer, his gear pieces. Done each frame: the game may change any of
// them itself.
void Anchor::Hide(CoopPuppet::Guest& guest) {
    area_held_ = area_set_ = 0;  // (design-form-lockon-enemies-0143 phase 2: none read unless the walk below runs)
    std::uint32_t before = 0;
    if (!guest.Fetch32(link_ + kActorFlags, 0, ef::BodyHide::kBits, &before)) {
        Failed(kFailFlags, "his actor flags (nothing hidden this frame)");
        return;
    }
    body_.Hidden(before);
    if (hidden_ && (before & ef::BodyHide::kBits) != 0 && ++reshown_ <= 4) {
        // (fix-hv-link-never-shown-0143 L3: the game drew Link's model again on its own: an arrival, a warp, an event)
        say_("anchor: Link's model bits were on again while hidden (" + Hex(before & ef::BodyHide::kBits) + ", " +
             std::to_string(reshown_) + " this spell): hidden again this frame");
    }
    EntityNoHitReadBack(guest);  // (design-fix-492 F1: last frame's flags, before this frame's calls)
    const auto entities = Entities(guest, link_);
    if (entities.empty()) {
        Failed(kFailEntities, "his entity bodies (no layer changed, none made no-hit)");
    }
    std::vector<std::uint64_t> entity_bodies;
    for (const auto& e : entities) {
        entity_bodies.push_back(e.body);
    }
    // fix-form-control-0140: his controller's own body no-hit too, as the game's no-hit node does first.
    if (const std::uint64_t cb = ControllerBody(guest, link_); cb != 0 &&
        std::find(entity_bodies.begin(), entity_bodies.end(), cb) == entity_bodies.end()) {
        entity_bodies.push_back(cb);
    }
    const auto slots = NoHitSlots(guest, entity_bodies);
    if (std::none_of(slots.begin(), slots.end(), [](const Slot& s) { return !s.entity; })) {
        Failed(kFailSensors, "his sensor bodies or no-hit map (no sensor made no-hit)");
    }
    std::string layer_text;
    std::vector<std::optional<std::uint32_t>> layers;  // (design-form-lockon-enemies-0143: SensorsLine)
    std::size_t kept = 0, held = 0, area_set = 0;
    // design-form-world-parity-0143 phase 3: his Tgt sensor open for pickups (only with a live form the caller allows;
    // otherwise the no-hit stays on it, and a step already made is left as it is for the next allowed frame).
    TgtOpen::Do tgt_do;
    if (form_ != 0 && tgt_open_) tgt_do = TgtStep(guest);
    for (const Slot& slot : slots) {
        if (slot.entity) {
            continue;  // (EntityNoHit below)
        }
        // owner8 form control P3 (SensorNoHit): only his damage sensors (layer Player, or unread) are made no-hit.
        std::optional<std::uint32_t> layer;
        if (const auto l = SensorLayers(guest, {slot.body}); l && l->size() == 1) layer = l->front();
        layer_text += " " + (layer ? std::to_string(*layer) : std::string("?"));
        layers.push_back(layer);
        if (!SensorNoHit(layer)) {
            ++kept;
            continue;
        }
        if (!tgt_do.no_hit && slot.body == tgt_.Body()) {
            // design-form-world-parity-0143 phase 3: his Tgt read back without any attack layer: our no-hit off it
            // (the setter only when our bit was all that held it, as Show; a game requester's bit stays).
            ++kept;
            std::uint32_t before = 0;
            if (no_hit_.Ours(slot.body) && guest.Fetch32(slot.value_at, 0, ef::NoHit::kOurBit, &before)) {
                no_hit_.Forget(slot.body);
                if (ef::NoHit::Unmarked(before)) {
                    CoopPuppet::Call c;
                    c.function = main_ + addr::kNoHitSetter;
                    c.x[0] = slot.body;
                    c.x[1] = 0;
                    calls_.push_back(c);
                }
            }
            continue;
        }
        ++held;
        // (design-form-lockon-enemies-0143 phase 2: the flag as it stands, for the hold line)
        if (std::uint64_t flags = 0;
            guest.Read(slot.body + addr::kBodyFlags, &flags, sizeof flags) && (flags & addr::kBodyNoHitBit) != 0) {
            ++area_set;
        }
        std::uint32_t was = 0;
        if (guest.Fetch32(slot.value_at, ef::NoHit::kOurBit, 0, &was) && no_hit_.Marked(slot.body, was)) {
            CoopPuppet::Call c;
            c.function = main_ + addr::kNoHitSetter;
            c.x[0] = slot.body;
            c.x[1] = 1;
            calls_.push_back(c);
        }
    }
    area_held_ = held;
    area_set_ = area_set;
    if (!link_layers_said_ && held + kept != 0) {
        link_layers_said_ = true;
        say_("anchor: Link's sensor layers:" + layer_text + " (no-hit on " + std::to_string(held) +
             " on Player or unread, " + std::to_string(kept) +
             " kept hitting: the attention receiver's, owner8 P3; its `all` field on the attn gate lines)");
        say_(SensorsLine(layers));  // (design-form-lockon-enemies-0143 phase 1, not proven 4)
    }
    if (tgt_do.set) {
        CoopPuppet::Call c;  // (design-form-world-parity-0143 phase 3: his Tgt's mask without the attack layers)
        c.function = main_ + addr::kLayerMaskSetter;
        c.x[0] = tgt_do.set->first;
        c.x[1] = tgt_do.set->second;
        calls_.push_back(c);
    }
    // design-fix-492 F1: his entity bodies no-hit too (their no-hit calls before the layer-mask calls below; the
    // Character-bit step and F4 stay: they cost nothing and cover the frames before the flag lands).
    EntityNoHit(guest, entity_bodies, slots);
    for (const auto& [body, mask] : entities_.Off(entities)) {
        CoopPuppet::Call c;
        c.function = main_ + addr::kLayerMaskSetter;
        c.x[0] = body;
        c.x[1] = mask;
        calls_.push_back(c);
    }
    // design-forms-0433 F4 (row 476): our form's own entity bodies stop asking to hit the Player layer (our hidden
    // Link inside it), through the same setter, every frame (the game may write a mask back).
    const auto form_bodies = Entities(guest, form_);
    const auto form_calls = form_entities_.Off(form_bodies);
    for (const auto& [body, mask] : form_calls) {
        CoopPuppet::Call c;
        c.function = main_ + addr::kLayerMaskSetter;
        c.x[0] = body;
        c.x[1] = mask;
        calls_.push_back(c);
    }
    if (form_presses_switches_) {
        FormOnPlayerLayer(guest, form_bodies);
    }
    if (!form_bodies.empty() && !std::exchange(form_entities_said_, true)) {
        std::string masks;
        for (const auto& b : form_bodies) {
            masks += (masks.empty() ? "" : " ") + Hex(b.mask) + (b.settled ? "" : " (pending)");
        }
        say_("anchor: the form's " + std::to_string(form_calls.size()) + " of " + std::to_string(form_bodies.size()) +
             " entity bodies off the Player layer (masks " + masks + " before)");
    }
    CoopCharColours::HideGear(GameOf(guest), link_, gear_);
    if (!std::exchange(hidden_, true)) {
        // (design-forms-control-452 P1: the owner's play proves the Anchor ran by this line and its "off" twin.)
        say_("anchor: on (" + std::to_string(entities_.Kept()) + " entity bodies off the " +
             ((entities_.Bit() & addr::kPlayerBit) != 0 ? "Character and Player layers" : "Character layer") +
             ", move state " +
             (state_.Ours() ? "Free" : "Free asked next") + ", " + std::to_string(no_hit_.Count()) +
             " sensors and " + std::to_string(EntityNoHitCount()) + " entity bodies no-hit; model-visible bits " +
             Hex(body_.Ours()) + " off, " + std::to_string(gear_.size()) + " gear pieces hidden)");
    }
    if (!layers_said_) {
        if (const auto note = FormSensorLayersNote(guest, form_)) {
            layers_said_ = true;
            say_(*note);
        }
    }
}

std::vector<std::uint64_t> SensorBodiesOf(CoopPuppet::Guest& guest, std::uint64_t actor) {
    std::vector<std::uint64_t> out;
    std::uint64_t table = 0, physics = 0, lists = 0, list = 0;
    std::int32_t n = 0;
    if (actor == 0 || !guest.Read(actor + kActorComponents, &table, sizeof table) || table == 0 ||
        !guest.Read(table + addr::kComponentPhysics, &physics, sizeof physics) || physics == 0 ||
        !guest.Read(physics + addr::kPhysicsBodies, &lists, sizeof lists) || lists == 0 ||
        !guest.Read(lists + addr::kSensorCount, &n, sizeof n) || n <= 0 || n > addr::kMaxBodyList ||
        !guest.Read(lists + addr::kSensorList, &list, sizeof list) || list == 0) {
        return out;
    }
    for (std::int32_t i = 0; i < n; ++i) {
        std::uint64_t entry = 0, group = 0, items = 0;
        std::int32_t m = 0;
        if (!guest.Read(list + 8 * static_cast<std::uint64_t>(i), &entry, sizeof entry) || entry == 0 ||
            !guest.Read(entry + 8, &group, sizeof group) || group == 0 ||
            !guest.Read(group + 0x10, &m, sizeof m) || m <= 0 || m > addr::kMaxBodyList ||
            !guest.Read(group + 0x18, &items, sizeof items) || items == 0) {
            continue;
        }
        for (std::int32_t j = 0; j < m; ++j) {
            std::uint64_t body = 0;
            if (guest.Read(items + 0x18 * static_cast<std::uint64_t>(j) + 8, &body, sizeof body) && body != 0) {
                out.push_back(body);
            }
        }
    }
    return out;
}

std::optional<std::vector<std::uint32_t>> SensorLayers(CoopPuppet::Guest& guest,
                                                       const std::vector<std::uint64_t>& bodies) {
    std::vector<std::uint32_t> layers;
    for (const std::uint64_t body : bodies) {
        std::uint64_t pending = 0, flags = 0, info = 0;
        std::uint32_t layer = 0;
        if (!guest.Read(body + addr::kBodyPendingB, &pending, sizeof pending)) {
            return std::nullopt;
        }
        if (pending != 0 && guest.Read(pending + addr::kBodyPendingFlags, &flags, sizeof flags) &&
            (flags & addr::kBodyPendingLayerBit) != 0) {
            if (!guest.Read(pending + addr::kBodyPendingLayer, &layer, sizeof layer)) {
                return std::nullopt;
            }
        } else if (!guest.Read(body + addr::kBodyLayerInfo, &info, sizeof info) || info == 0 ||
                   !guest.Read(info + addr::kBodyLayerInfoLayer, &layer, sizeof layer)) {
            return std::nullopt;
        } else {
            layer &= addr::kBodyLayerBits;
        }
        layers.push_back(layer);
    }
    return layers;
}

std::string SensorLayersLine(const std::vector<std::uint32_t>& layers) {
    std::string line = "follow: the form's sensor layers:";
    std::size_t attack = 0, enemy_attack = 0, target = 0, enemy = 0;
    for (const std::uint32_t l : layers) {
        line += " " + std::to_string(l);
        attack += l == addr::kLayerPlayerAttack ? 1 : 0;
        enemy_attack += l == addr::kLayerEnemyAttack ? 1 : 0;
        target += l == addr::kLayerPlayer ? 1 : 0;
        enemy += l == addr::kLayerEnemy ? 1 : 0;
    }
    line += " (" + std::to_string(attack) + " attack sensors on PlayerAttack, " + std::to_string(target) +
            " target sensors on Player";
    if (enemy_attack != 0 || enemy != 0) {
        line += "; still on EnemyAttack " + std::to_string(enemy_attack) + ", on Enemy " + std::to_string(enemy) +
                ": the pack's edit did not reach them";
    }
    return line + ")";
}

std::optional<std::string> FormSensorLayersNote(CoopPuppet::Guest& guest, std::uint64_t form) {
    const std::vector<std::uint64_t> bodies = SensorBodiesOf(guest, form);
    if (bodies.empty()) {
        return std::nullopt;
    }
    const auto layers = SensorLayers(guest, bodies);
    return layers ? std::optional<std::string>(SensorLayersLine(*layers)) : std::nullopt;
}

void Anchor::Show(CoopPuppet::Guest& guest) {
    if (!std::exchange(hidden_, false)) {
        return;
    }
    if (const std::uint32_t back = body_.Back(); back != 0) {
        guest.Fetch32(link_ + kActorFlags, back, 0, nullptr);
    }
    const std::size_t ours = no_hit_.Count();
    std::size_t cleared = 0;
    const auto entities_now = Entities(guest, link_);
    std::vector<std::uint64_t> entity_bodies;
    for (const auto& e : entities_now) {
        entity_bodies.push_back(e.body);
    }
    // fix-form-control-0140: his controller body's no-hit off too (EntityHitAgain undoes only what we hold).
    if (const std::uint64_t cb = ControllerBody(guest, link_); cb != 0 &&
        std::find(entity_bodies.begin(), entity_bodies.end(), cb) == entity_bodies.end()) {
        entity_bodies.push_back(cb);
    }
    const auto slots = NoHitSlots(guest, entity_bodies);
    // design-fix-492 F1: his entity bodies' no-hit off first (before his masks are given back below).
    EntityHitAgain(guest, entity_bodies, slots);
    for (const Slot& slot : slots) {
        std::uint32_t before = 0;
        if (!slot.entity && no_hit_.Ours(slot.body) &&
            guest.Fetch32(slot.value_at, 0, ef::NoHit::kOurBit, &before)) {
            ++cleared;
            if (ef::NoHit::Unmarked(before)) {
                CoopPuppet::Call c;
                c.function = main_ + addr::kNoHitSetter;
                c.x[0] = slot.body;
                c.x[1] = 0;
                calls_.push_back(c);
            }
        }
    }
    no_hit_.Reset();
    // design-form-world-parity-0143 phase 3: his Tgt's kept mask back (only while it still reads ours).
    bool tgt_back = false;
    if (tgt_.Body() != 0) {
        const auto sensors = SensorBodiesOf(guest, link_);
        std::optional<EntityOff::Body> b;
        if (std::find(sensors.begin(), sensors.end(), tgt_.Body()) != sensors.end()) b = BodyRead(guest, tgt_.Body());
        if (const auto set = tgt_.Back(b)) {
            tgt_back = true;
            CoopPuppet::Call c;
            c.function = main_ + addr::kLayerMaskSetter;
            c.x[0] = set->first;
            c.x[1] = set->second;
            calls_.push_back(c);
        }
    } else {
        tgt_.Back(std::nullopt);
    }
    const std::size_t kept = entities_.Kept();
    const auto back = entities_.Back(entities_now);
    form_entities_.Reset();  // (design-forms-0433 F4: nothing given back to the form, which is deleted)
    form_entities_said_ = false;
    for (const auto& [body, mask] : back) {
        CoopPuppet::Call c;
        c.function = main_ + addr::kLayerMaskSetter;
        c.x[0] = body;
        c.x[1] = mask;
        calls_.push_back(c);
    }
    const std::size_t shown = CoopCharColours::ShowOurGear(GameOf(guest), link_, gear_);
    failed_ = 0;  // (a new spell names its failed reads again)
    char gap[128];
    std::snprintf(gap, sizeof gap, "anchor: Link off the body before the set: mean %.2f m, max %.2f m over %llu frames",
                  gap_.frames != 0 ? static_cast<double>(gap_.sum_m) / static_cast<double>(gap_.frames) : 0.0,
                  static_cast<double>(gap_.max_m), static_cast<unsigned long long>(gap_.frames));
    say_(gap);
    gap_ = {};
    say_("anchor: off (" + std::to_string(back.size()) + " of " + std::to_string(kept) + " masks given back, move state " +
         (state_.Ours() ? "back to the ground next" : "not ours, left") + ", our no-hit bit off " +
         std::to_string(cleared) + " of " + std::to_string(ours) + " sensors, " + std::to_string(shown) +
         " gear pieces shown, model bits set again by the game on " + std::to_string(std::exchange(reshown_, 0)) +
         " frames" + (tgt_back ? ", Tgt sensor mask given back" : "") + ")");
}

// design-fix-492 F1: Link's entity bodies no-hit while hidden. A body that is a key of his no-hit map goes through the
// map's bookkeeping, as his sensors do (our bit; the setter called only when the value leaves 0, so a body a game
// requester already holds no-hit is left as it is); a body that is no key is set once directly and kept in
// entity_direct_. Each body at most once a spell (a second Begin in the form asks nothing again).
void Anchor::EntityNoHit(CoopPuppet::Guest& guest, const std::vector<std::uint64_t>& bodies,
                         const std::vector<Slot>& slots) {
    std::size_t asked = 0;
    for (const Slot& slot : slots) {
        std::uint32_t was = 0;
        if (!slot.entity) {
            continue;
        }
        // (a body we set directly that the game has made a key since: from now on through the map)
        entity_direct_.erase(std::remove(entity_direct_.begin(), entity_direct_.end(), slot.body), entity_direct_.end());
        if (guest.Fetch32(slot.value_at, ef::NoHit::kOurBit, 0, &was) && entity_no_hit_.Marked(slot.body, was)) {
            CoopPuppet::Call c;
            c.function = main_ + addr::kNoHitSetter;
            c.x[0] = slot.body;
            c.x[1] = 1;
            calls_.push_back(c);
            ++asked;
        }
    }
    for (const std::uint64_t body : bodies) {
        const bool key = std::any_of(slots.begin(), slots.end(),
                                     [&](const Slot& s) { return s.entity && s.body == body; });
        if (key || entity_no_hit_.Ours(body) ||
            std::find(entity_direct_.begin(), entity_direct_.end(), body) != entity_direct_.end()) {
            continue;
        }
        // review-fix-hv-link-never-shown-0143: a body whose no-hit flag is already on (the game's, or the other anchor's:
        // a Villain's spirit keeps Link hidden through a whole possession) is never ours, as a gear piece the game hid
        // (HideGear): else this anchor's leave (EntityHitAgain) cleared it under the spirit, which never asks again.
        if (std::uint64_t flags = 0;
            guest.Read(body + addr::kBodyFlags, &flags, sizeof flags) && (flags & addr::kBodyNoHitBit) != 0) {
            continue;
        }
        entity_direct_.push_back(body);
        CoopPuppet::Call c;
        c.function = main_ + addr::kNoHitSetter;
        c.x[0] = body;
        c.x[1] = 1;
        calls_.push_back(c);
        ++asked;
    }
    if (asked != 0 && read_back_ == 0) {
        read_back_ = 1;  // (read back next frame)
    }
    if (!entity_said_ && EntityNoHitCount() != 0) {
        entity_said_ = true;
        say_("anchor: Link's " + std::to_string(EntityNoHitCount()) + " entity bodies no-hit while hidden (" +
             std::to_string(entity_no_hit_.Count()) + " by his no-hit map, " + std::to_string(entity_direct_.size()) +
             " set directly: no key in the map)");
    }
}

// design-fix-492 F1 (reviewer condition 2): the frame after the first entity no-hit call, each held body's flag read
// back (body+0x70 bit 11; still queued = [body+0x60] with +0x100 bit 19). Logged that frame; when not all landed, once
// more when they have or after kReadBackFrames frames.
void Anchor::EntityNoHitReadBack(CoopPuppet::Guest& guest) {
    if (read_back_ <= 0) {
        return;
    }
    std::vector<std::uint64_t> held = entity_no_hit_.Bodies();
    held.insert(held.end(), entity_direct_.begin(), entity_direct_.end());
    std::size_t set = 0, queued = 0;
    for (const std::uint64_t body : held) {
        std::uint64_t flags = 0, pending = 0, pending_flags = 0;
        if (guest.Read(body + addr::kBodyFlags, &flags, sizeof flags) && (flags & addr::kBodyNoHitBit) != 0) {
            ++set;
        } else if (guest.Read(body + addr::kBodyPendingB, &pending, sizeof pending) && pending != 0 &&
                   guest.Read(pending + addr::kBodyPendingFlags, &pending_flags, sizeof pending_flags) &&
                   (pending_flags & addr::kBodyPendingNoHitBit) != 0) {
            ++queued;
        }
    }
    const int frames = read_back_++;
    const bool all = set == held.size();
    if (frames == 1 || all || frames >= addr::kReadBackFrames) {
        say_("anchor: Link's entity bodies' no-hit read back after " + std::to_string(frames) + " frame" +
             (frames == 1 ? "" : "s") + ": " + std::to_string(set) + " of " + std::to_string(held.size()) +
             " set (body+0x70 bit 11), " + std::to_string(queued) + " still queued" +
             (all ? "" : frames >= addr::kReadBackFrames ? ": the flag did NOT land on all" : ": checked again"));
    }
    if (all || frames >= addr::kReadBackFrames) {
        read_back_ = -1;
    }
}

// design-fix-492 F1, leaving: the flag off on every entity body we hold that is still his, before his masks are given
// back (the caller pushes these calls first). A map key: our bit off, the setter only when ours was all that held it
// (a game requester's no-hit stays). A body set directly: the setter, unless the map now holds a game requester's bit
// for it. A body gone meanwhile is skipped.
void Anchor::EntityHitAgain(CoopPuppet::Guest& guest, const std::vector<std::uint64_t>& bodies,
                            const std::vector<Slot>& slots) {
    const std::size_t held = EntityNoHitCount();
    std::size_t off = 0, game_kept = 0;
    for (const Slot& slot : slots) {
        std::uint32_t before = 0;
        if (!slot.entity || !entity_no_hit_.Ours(slot.body) ||
            !guest.Fetch32(slot.value_at, 0, ef::NoHit::kOurBit, &before)) {
            continue;
        }
        if (ef::NoHit::Unmarked(before)) {
            CoopPuppet::Call c;
            c.function = main_ + addr::kNoHitSetter;
            c.x[0] = slot.body;
            c.x[1] = 0;
            calls_.push_back(c);
            ++off;
        } else {
            ++game_kept;
        }
    }
    for (const std::uint64_t body : entity_direct_) {
        if (entity_no_hit_.Ours(body) || std::find(bodies.begin(), bodies.end(), body) == bodies.end()) {
            continue;  // (handled by the map above, or gone)
        }
        const auto key = std::find_if(slots.begin(), slots.end(), [&](const Slot& s) { return s.body == body; });
        std::uint32_t value = 0;
        if (key != slots.end() && guest.Read(key->value_at, &value, sizeof value) &&
            (value & ~ef::NoHit::kOurBit) != 0) {
            ++game_kept;  // (the game asked no-hit for it meanwhile: its own)
            continue;
        }
        CoopPuppet::Call c;
        c.function = main_ + addr::kNoHitSetter;
        c.x[0] = body;
        c.x[1] = 0;
        calls_.push_back(c);
        ++off;
    }
    if (held != 0) {
        say_("anchor: Link's entity bodies hit again (" + std::to_string(off) + " of " + std::to_string(held) +
             (game_kept != 0 ? ", " + std::to_string(game_kept) + " kept no-hit by the game's own ask"
                             : std::string()) +
             ")");
    }
    entity_no_hit_.Reset();
    entity_direct_.clear();
    entity_said_ = false;
    read_back_ = 0;
}

// design-fix-492 F1b (only with form_presses_switches_): our form's first entity body on entity layer Character goes
// on entity layer Player (main+0x8d53c0), once a form; its settled layer ([[body+0x150]+8] & 0x3f) is read back each
// frame until it reads Player (logged) or kReadBackFrames pass (logged: F1a then, no floor switch as a form).
void Anchor::FormOnPlayerLayer(CoopPuppet::Guest& guest, const std::vector<EntityOff::Body>& form_bodies) {
    auto settled_layer = [&guest](std::uint64_t body) -> std::optional<std::uint32_t> {
        std::uint64_t info = 0;
        std::uint32_t layer = 0;
        if (!guest.Read(body + addr::kBodyLayerInfo, &info, sizeof info) || info == 0 ||
            !guest.Read(info + addr::kBodyLayerInfoLayer, &layer, sizeof layer)) {
            return std::nullopt;
        }
        return layer & addr::kBodyLayerBits;
    };
    if (form_ == 0 || switch_wait_ < 0) {
        return;
    }
    if (switch_body_ == 0) {
        // The first Character body whose mask has the switch's layer (SmallObject), else the first Character body.
        const EntityOff::Body* pick = nullptr;
        for (const auto& b : form_bodies) {
            const auto layer = settled_layer(b.body);
            if (layer && *layer == addr::kLayerCharacter) {
                const bool small = (b.mask & addr::kSmallObjectBit) != 0;
                if (pick == nullptr || ((pick->mask & addr::kSmallObjectBit) == 0 && small)) {
                    pick = &b;
                }
            }
        }
        if (pick != nullptr) {
            switch_body_ = pick->body;
            switch_was_ = addr::kLayerCharacter;
            switch_wait_ = 1;
            switch_small_ = (pick->mask & addr::kSmallObjectBit) != 0;
            CoopPuppet::Call c;
            c.function = main_ + addr::kBodyLayerSetter;
            c.x[0] = pick->body;
            c.x[1] = addr::kEntityLayerPlayer;
            calls_.push_back(c);
            return;
        }
        if (!form_bodies.empty()) {
            switch_wait_ = -1;
            say_("anchor: no form body on entity layer Character: the form presses no floor switch (F1a)");
        }
        return;
    }
    const auto now = settled_layer(switch_body_);
    if (now && *now == addr::kEntityLayerPlayer) {
        switch_wait_ = -1;
        say_("anchor: form body " + Hex(switch_body_) + " on entity layer Player (was " + std::to_string(switch_was_) +
             "): floor switches see the form" +
             (switch_small_ ? std::string()
                            : std::string(" (its mask has no SmallObject bit: a switch may not see it)")));
    } else if (switch_wait_++ >= addr::kReadBackFrames) {
        switch_wait_ = -1;
        say_("anchor: form body " + Hex(switch_body_) + " still on entity layer " +
             (now ? std::to_string(*now) : std::string("unread")) + " after " + std::to_string(addr::kReadBackFrames) +
             " frames: the layer change did not take, the form presses no floor switch (F1a)");
    }
}

void Anchor::Failed(std::uint32_t bit, const char* what) {
    if ((failed_ & bit) == 0) {
        failed_ |= bit;
        say_(std::string("anchor: could not read our Link's ") + what);
    }
}

void Anchor::Drop() {
    failed_ = 0;
    tgt_.Forget();  // (design-form-world-parity-0143 phase 3: another Link or game, nothing of ours on his bodies)
    form_no_hit_.Reset();  // (phase 4: never a call on an old form's bodies)
    form_direct_.clear();
    form_game_bit_.reset();
    no_hit_.Reset();
    entity_no_hit_.Reset();
    entity_direct_.clear();
    entity_said_ = false;
    read_back_ = 0;
    switch_body_ = 0;
    switch_wait_ = 0;
    entities_.Reset();
    form_entities_.Reset();
    form_entities_said_ = false;
    state_.Reset();
    calls_.clear();
    HoldEnd("drop");  // (design-forms-known-issues-0141: a game or Link change ends the hold)
    out_ = false;
    slope_from_.reset();
    slope_.reset();
    formed_ = 0;
}

// Link's sensor bodies as the game's Life invincibility walks them, each with its no-hit map value's address
// (ef::NoHit), and (design-fix-492 F1) those of `entity_bodies` that are keys of the same map. A part unread: that
// part is skipped (nothing done on it; an entity body that is no key is set directly, Anchor::EntityNoHit).
std::vector<Anchor::Slot> Anchor::NoHitSlots(CoopPuppet::Guest& guest,
                                             const std::vector<std::uint64_t>& entity_bodies) const {
    std::vector<Slot> out;
    std::uint64_t table = 0, map = 0, keys = 0, values = 0;
    std::int32_t slots = 0;
    if (link_ == 0 || !guest.Read(link_ + kActorComponents, &table, sizeof table) || table == 0 ||
        !guest.Read(table + bn::addr::kComponentNoHit, &map, sizeof map) || map == 0 ||
        !guest.Read(map + bn::addr::kNoHitKeys, &keys, sizeof keys) || keys == 0 ||
        !guest.Read(map + bn::addr::kNoHitValues, &values, sizeof values) || values == 0 ||
        !guest.Read(map + bn::addr::kNoHitSlots, &slots, sizeof slots) || slots <= 0 ||
        slots > bn::addr::kNoHitMaxSlots) {
        return out;
    }
    const std::vector<std::uint64_t> bodies = SensorBodiesOf(guest, link_);
    for (std::int32_t i = 0; i < slots; ++i) {
        std::uint64_t key = 0;
        if (guest.Read(keys + 8 * static_cast<std::uint64_t>(i), &key, sizeof key) && key != 0 &&
            std::find(bodies.begin(), bodies.end(), key) != bodies.end()) {
            out.push_back({key, values + 4 * static_cast<std::uint64_t>(i), false});
        } else if (key != 0 && std::find(entity_bodies.begin(), entity_bodies.end(), key) != entity_bodies.end()) {
            out.push_back({key, values + 4 * static_cast<std::uint64_t>(i), true});  // (design-fix-492 F1)
        }
    }
    return out;
}

// An actor's ENTITY bodies (only: Link's, or our form's for design-forms-0433 F4), each with its layer mask read as the
// layer-mask node's enter reads it.
std::vector<EntityOff::Body> Anchor::Entities(CoopPuppet::Guest& guest, std::uint64_t actor) {
    std::vector<EntityOff::Body> out;
    std::uint64_t table = 0, physics = 0, lists = 0, list = 0;
    std::int32_t n = 0;
    if (actor == 0 || !guest.Read(actor + kActorComponents, &table, sizeof table) || table == 0 ||
        !guest.Read(table + addr::kComponentPhysics, &physics, sizeof physics) || physics == 0 ||
        !guest.Read(physics + addr::kPhysicsBodies, &lists, sizeof lists) || lists == 0 ||
        !guest.Read(lists + addr::kEntityCount, &n, sizeof n) || n <= 0 || n > addr::kMaxBodyList ||
        !guest.Read(lists + addr::kEntityList, &list, sizeof list) || list == 0) {
        return out;
    }
    for (std::int32_t i = 0; i < n; ++i) {
        std::uint64_t entry = 0, group = 0, items = 0;
        std::int32_t m = 0;
        if (!guest.Read(list + 8 * static_cast<std::uint64_t>(i), &entry, sizeof entry) || entry == 0 ||
            !guest.Read(entry + 8, &group, sizeof group) || group == 0 ||
            !guest.Read(group + 0x10, &m, sizeof m) || m <= 0 || m > addr::kMaxBodyList ||
            !guest.Read(group + 0x18, &items, sizeof items) || items == 0) {
            continue;
        }
        for (std::int32_t j = 0; j < m; ++j) {
            EntityOff::Body b;
            std::uint64_t a = 0, pending = 0, flags = 0;
            if (!guest.Read(items + 0x18 * static_cast<std::uint64_t>(j) + 8, &b.body, sizeof b.body) ||
                b.body == 0 || !guest.Read(b.body + addr::kBodyMask, &b.mask, sizeof b.mask) ||
                !guest.Read(b.body + addr::kBodyPendingA, &a, sizeof a) ||
                !guest.Read(b.body + addr::kBodyPendingB, &pending, sizeof pending)) {
                continue;
            }
            if (pending != 0 && !guest.Read(pending + addr::kBodyPendingFlags, &flags, sizeof flags)) {
                continue;
            }
            b.settled = a == 0 && (flags & addr::kBodyPendingBit) == 0;
            out.push_back(b);
        }
    }
    return out;
}

std::vector<EntityOff::Body> Anchor::BodiesWithControllerOf(CoopPuppet::Guest& guest, std::uint64_t actor,
                                                            std::size_t* entities, bool* controller) {
    std::vector<EntityOff::Body> out = Entities(guest, actor);
    if (entities) *entities = out.size();
    if (controller) *controller = false;
    const std::uint64_t cb = ControllerBody(guest, actor);
    if (cb == 0 || std::any_of(out.begin(), out.end(), [cb](const EntityOff::Body& b) { return b.body == cb; })) {
        return out;
    }
    EntityOff::Body b;
    std::uint64_t a = 0, pending = 0, flags = 0;
    if (!guest.Read(cb + addr::kBodyMask, &b.mask, sizeof b.mask) || !guest.Read(cb + addr::kBodyPendingA, &a, sizeof a) ||
        !guest.Read(cb + addr::kBodyPendingB, &pending, sizeof pending) ||
        (pending != 0 && !guest.Read(pending + addr::kBodyPendingFlags, &flags, sizeof flags))) {
        return out;
    }
    b.body = cb;
    b.settled = a == 0 && (flags & addr::kBodyPendingBit) == 0;
    out.push_back(b);
    if (controller) *controller = true;
    return out;
}

std::uint64_t Anchor::ControllerBody(CoopPuppet::Guest& guest, std::uint64_t actor) {
    std::uint64_t table = 0, physics = 0, lists = 0, cct = 0, controller = 0, body = 0;
    if (actor == 0 || !guest.Read(actor + kActorComponents, &table, sizeof table) || table == 0 ||
        !guest.Read(table + addr::kComponentPhysics, &physics, sizeof physics) || physics == 0 ||
        !guest.Read(physics + addr::kPhysicsBodies, &lists, sizeof lists) || lists == 0 ||
        !guest.Read(lists + addr::kCct, &cct, sizeof cct) || cct == 0 ||
        !guest.Read(cct + addr::kCctController, &controller, sizeof controller) || controller == 0 ||
        !guest.Read(controller + addr::kControllerBody, &body, sizeof body)) {
        return 0;
    }
    return body;
}

// The controller's move state now, read as the Free node reads it (none: a part unread or no controller).
std::optional<std::int32_t> Anchor::StateNow(CoopPuppet::Guest& guest) const {
    std::uint64_t table = 0, physics = 0, lists = 0, cct = 0, controller = 0, machine = 0;
    std::int32_t now = 0;
    if (link_ == 0 || !guest.Read(link_ + kActorComponents, &table, sizeof table) || table == 0 ||
        !guest.Read(table + addr::kComponentPhysics, &physics, sizeof physics) || physics == 0 ||
        !guest.Read(physics + addr::kPhysicsBodies, &lists, sizeof lists) || lists == 0 ||
        !guest.Read(lists + addr::kCct, &cct, sizeof cct) || cct == 0 ||
        !guest.Read(cct + addr::kCctController, &controller, sizeof controller) || controller == 0 ||
        !guest.Read(controller + addr::kControllerStates, &machine, sizeof machine) || machine == 0 ||
        !guest.Read(machine + addr::kStateNow, &now, sizeof now)) {
        return std::nullopt;
    }
    return now;
}

// design-form-world-parity-0143 phase 3: a body's mask and settled flag as the layer-mask node reads them (the rule of
// Entities above); none when a read fails.
std::optional<EntityOff::Body> Anchor::BodyRead(CoopPuppet::Guest& guest, std::uint64_t body) {
    EntityOff::Body b;
    b.body = body;
    std::uint64_t a = 0, pending = 0, flags = 0;
    if (body == 0 || !guest.Read(body + addr::kBodyMask, &b.mask, sizeof b.mask) ||
        !guest.Read(body + addr::kBodyPendingA, &a, sizeof a) ||
        !guest.Read(body + addr::kBodyPendingB, &pending, sizeof pending)) {
        return std::nullopt;
    }
    if (pending != 0 && !guest.Read(pending + addr::kBodyPendingFlags, &flags, sizeof flags)) {
        return std::nullopt;
    }
    b.settled = a == 0 && (flags & addr::kBodyPendingBit) == 0;
    return b;
}

TgtOpen::Do Anchor::TgtStep(CoopPuppet::Guest& guest) {
    const std::vector<std::uint64_t> bodies = SensorBodiesOf(guest, link_);
    std::optional<EntityOff::Body> tgt;
    std::size_t at = 0;
    if (tgt_.Body() != 0) {
        if (std::find(bodies.begin(), bodies.end(), tgt_.Body()) != bodies.end()) tgt = BodyRead(guest, tgt_.Body());
    } else if (tgt_.State() == TgtOpen::St::none) {
        for (std::size_t i = 0; i < bodies.size(); ++i) {
            std::optional<std::uint32_t> layer;
            if (const auto l = SensorLayers(guest, {bodies[i]}); l && l->size() == 1) layer = l->front();
            const auto b = BodyRead(guest, bodies[i]);
            if (b && b->settled && IsTgtSensor(layer, b->mask)) {
                tgt = b;
                at = i + 1;
                break;
            }
        }
        if (!tgt && formed_ == addr::kReadBackFrames) {
            TgtSay("anchor: no Tgt sensor among Link's " + std::to_string(bodies.size()) +
                   " sensor bodies (none on layer Player with an attack layer in its mask, settled): pickups under the "
                   "form stay as before (world-parity phase 3 guess)");
        }
    }
    const TgtOpen::St was = tgt_.State();
    const int waited = tgt_.Waited();
    const TgtOpen::Do d = tgt_.Step(tgt);
    const TgtOpen::St now = tgt_.State();
    using St = TgtOpen::St;
    if (was == St::none && now == St::asked) {
        // (the guess's line, design N5: which body, its layer and mask; Object kept or not)
        TgtSay("anchor: Link's Tgt sensor (sensor body " + std::to_string(at) + " of " + std::to_string(bodies.size()) +
               ", layer Player, mask " + Hex(tgt_.Kept()) + ") kept for pickups: attack layers off -> " +
               Hex(tgt_.Want()) + ((tgt_.Want() & kSensorObjectBit) != 0 ? ", Object on" : ", Object NOT in its mask") +
               "; its no-hit comes off once the mask reads back (world-parity phase 3)");
    } else if (was == St::open && now == St::asked) {
        TgtSay("anchor: the game put an attack layer back on Link's Tgt sensor (mask " + Hex(tgt_.Kept()) +
               "): no-hit again until it reads " + Hex(tgt_.Want()) + " (" + std::to_string(tgt_.Reasks()) + " of " +
               std::to_string(TgtOpen::kMaxReasks) + ")");
    } else if (was == St::asked && now == St::open) {
        TgtSay("anchor: Link's Tgt sensor mask " + Hex(tgt_.Want()) + " read back after " + std::to_string(waited + 1) +
               " frames: its no-hit off, pickups under the form touch Link (world-parity phase 3)");
    } else if (was == St::asked && now == St::failed) {
        TgtSay("anchor: Link's Tgt sensor mask did not read back " + Hex(tgt_.Want()) + " in " +
               std::to_string(addr::kReadBackFrames) + " frames (now " +
               (tgt ? Hex(tgt->mask) + (tgt->settled ? "" : " pending") : std::string("unread")) +
               "): no-hit kept for the session, pickups under a form stay as before (phase 3 fallback)");
    } else if (was == St::open && now == St::failed) {
        TgtSay(tgt_.Reasks() > TgtOpen::kMaxReasks
                   ? "anchor: the game put an attack layer back on Link's Tgt sensor more than " +
                         std::to_string(TgtOpen::kMaxReasks) + " times: no-hit for the session (phase 3 fallback)"
                   : std::string("anchor: Link's Tgt sensor body is gone from his sensor list: no-hit for the session "
                                 "(phase 3 fallback)"));
    }
    return d;
}

bool Anchor::TgtLoss(std::int32_t lost) {
    if (!tgt_.Fail()) return false;
    TgtSay("anchor: hidden Link lost " + std::to_string(lost) +
           " while his Tgt sensor was open: no-hit again for the session (phase 3 fallback: an attack may have reached "
           "him)");
    return true;
}

// design-form-world-parity-0143 phase 4: our no-hit bit on the live form's hurt sensors (layer Player) while 'on'; off:
// ours taken off. Keys of the form's no-hit map ([[form+0x270]+0x240], ef::NoHit) go through the map's bookkeeping, as
// Link's sensors in Hide (the setter only when a value leaves 0 / comes back to 0: a game requester's bit is never
// cleared by us); a hurt sensor that is no key is set and cleared directly. Each pass notes whether a keyed hurt sensor
// held a bit other than ours (FormGameBit: the game's own spacing).
void Anchor::FormNoHit(CoopPuppet::Guest& guest, bool on) {
    const std::vector<std::uint64_t> bodies = SensorBodiesOf(guest, form_);
    std::vector<std::uint64_t> hurt;
    for (const std::uint64_t b : bodies) {
        if (const auto l = SensorLayers(guest, {b}); l && l->size() == 1 && l->front() == addr::kLayerPlayer) {
            hurt.push_back(b);
        }
    }
    std::vector<std::pair<std::uint64_t, std::uint64_t>> keyed;  // (body, its value's address)
    std::uint64_t table = 0, map = 0, keys = 0, values = 0;
    std::int32_t slots = 0;
    if (form_ != 0 && guest.Read(form_ + kActorComponents, &table, sizeof table) && table != 0 &&
        guest.Read(table + bn::addr::kComponentNoHit, &map, sizeof map) && map != 0 &&
        guest.Read(map + bn::addr::kNoHitKeys, &keys, sizeof keys) && keys != 0 &&
        guest.Read(map + bn::addr::kNoHitValues, &values, sizeof values) && values != 0 &&
        guest.Read(map + bn::addr::kNoHitSlots, &slots, sizeof slots) && slots > 0 &&
        slots <= bn::addr::kNoHitMaxSlots) {
        for (std::int32_t i = 0; i < slots; ++i) {
            std::uint64_t key = 0;
            if (guest.Read(keys + 8 * static_cast<std::uint64_t>(i), &key, sizeof key) && key != 0 &&
                std::find(hurt.begin(), hurt.end(), key) != hurt.end()) {
                keyed.emplace_back(key, values + 4 * static_cast<std::uint64_t>(i));
            }
        }
    }
    const auto call = [&](std::uint64_t body, std::uint64_t flag) {
        CoopPuppet::Call c;
        c.function = main_ + addr::kNoHitSetter;
        c.x[0] = body;
        c.x[1] = flag;
        calls_.push_back(c);
    };
    std::optional<bool> game;
    for (const auto& [body, value_at] : keyed) {
        std::uint32_t was = 0;
        if (on) {
            if (!guest.Fetch32(value_at, ef::NoHit::kOurBit, 0, &was)) continue;
            if (form_no_hit_.Marked(body, was)) call(body, 1);
        } else if (form_no_hit_.Ours(body)) {
            if (!guest.Fetch32(value_at, 0, ef::NoHit::kOurBit, &was)) continue;  // (still ours: tried next frame)
            form_no_hit_.Forget(body);
            if (ef::NoHit::Unmarked(was)) call(body, 0);
        } else if (!guest.Read(value_at, &was, sizeof was)) {
            continue;
        }
        game = game.value_or(false) || (was & ~ef::NoHit::kOurBit) != 0;
    }
    if (game) form_game_bit_ = game;
    if (!on) {
        // A body of ours that is no key now has no value of ours left to clear; a key whose clear failed stays ours,
        // so a missed read never leaves our bit on the form for good (review-build-form-world-p3-0143).
        const std::vector<std::uint64_t> ours = form_no_hit_.Bodies();
        for (const std::uint64_t body : ours) {
            if (std::none_of(keyed.begin(), keyed.end(), [&](const auto& k) { return k.first == body; })) {
                form_no_hit_.Forget(body);
            }
        }
    }
    for (const std::uint64_t body : hurt) {
        const bool is_key = std::any_of(keyed.begin(), keyed.end(), [&](const auto& k) { return k.first == body; });
        const bool direct = std::find(form_direct_.begin(), form_direct_.end(), body) != form_direct_.end();
        if (on && !is_key && !direct) {
            call(body, 1);
            form_direct_.push_back(body);
        }
    }
    if (!on) {
        for (const std::uint64_t body : form_direct_) {
            if (std::find(bodies.begin(), bodies.end(), body) != bodies.end()) call(body, 0);
        }
        form_direct_.clear();
    }
}

}  // namespace CoopFormAnchor
