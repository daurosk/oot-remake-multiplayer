// SPDX-License-Identifier: GPL-3.0-or-later
// The Scrub Brothers' hits shared (coop_scrubs.h, issue 149).
#include "coop_scrubs.h"

#include <algorithm>
#include <array>
#include <cstdio>

namespace CoopScrubs {

namespace {

namespace proto = coop::protocol;

// Read from the Banc files (romfs, build e0f3ccfaf50065ae). The managers'
// ScrubDekuLink lists these three brothers each.
constexpr std::uint64_t kDekuTreeManager = 0xeb15dea71838d33dULL;
constexpr std::uint64_t kKokiriChildManager = 0xb6df77f3871bf915ULL;
constexpr std::uint64_t kKokiriAdultManager = 0xdb89f80f885aa368ULL;

constexpr std::array<Brother, 9> kBrothers{{
    {0x927ab536d2e86500ULL, kDekuTreeManager, 1, "Two"},
    {0x079a5f22c7ad91c1ULL, kDekuTreeManager, 2, "Three"},
    {0x9b04ae25f50c7fcaULL, kDekuTreeManager, 3, "One"},
    {0x1ecd1043f21dc0b2ULL, kKokiriChildManager, 1, "Two"},
    {0x8af1fb9d49d1185cULL, kKokiriChildManager, 2, "Three"},
    {0xa46d124b198abdc1ULL, kKokiriChildManager, 3, "One"},
    {0xf5f713563d5db41fULL, kKokiriAdultManager, 1, "Two"},
    {0x783b8992ce40cc03ULL, kKokiriAdultManager, 2, "Three"},
    {0x7e432fa8180b1382ULL, kKokiriAdultManager, 3, "One"},
}};

std::string Hex(std::uint64_t v) {
    char text[24];
    std::snprintf(text, sizeof text, "%016llx", static_cast<unsigned long long>(v));
    return text;
}

constexpr std::uint32_t kLastOrder = 3;  // One: the last of 2, 3, 1

// Issue 243: the Deku Tree brothers' solve, as coop_scrub_talk.h's kTalkFlags names them.
constexpr std::array<std::uint32_t, 2> kDekuTreeSolve{
    0xd2f46f66,  // InsideTheDekuTree_RoomK_Cleared
    0x60c22ed7,  // InsideTheDekuTree_Dungeon_EnemyScrubDekuDestroy_003
};

std::string Label(const Brother& b) {
    return "brother " + std::string(b.name) + " " + Hex(b.hash);
}

std::string HitBy(std::uint8_t player) {  // (0: our Link's, on another player's copy)
    return player == 0 ? std::string("our own hit") : "P" + std::to_string(player) + "'s hit";
}

} // namespace

std::span<const Brother> Brothers() {
    return kBrothers;
}

const Brother* FindBrother(std::uint64_t hash) {
    for (const Brother& b : kBrothers) {
        if (b.hash == hash) {
            return &b;
        }
    }
    return nullptr;
}

std::span<const std::uint32_t> Puzzle::SolveFlags(std::uint64_t manager) {
    if (manager == kDekuTreeManager) {
        return kDekuTreeSolve;
    }
    return {};  // the Kokiri Forest grotto's: no saved solve flag (its chest opens from the manager)
}

bool IsManager(std::uint64_t hash) {
    return hash == kDekuTreeManager || hash == kKokiriChildManager || hash == kKokiriAdultManager;
}

bool IsHitAnimation(std::string_view anim, const std::set<std::string>& names) {
    if (anim.empty()) {
        return false;
    }
    for (const std::string& n : names) {
        if (!n.empty() && anim.find(n) != std::string_view::npos) {
            return true;
        }
    }
    return false;
}

std::set<std::string> DefaultHitAnimations() {
    // Run 2026-11-11 (autotest deku-scrubs-solo): a seed on a brother before the last plays
    // Paralysis_Start; the last right hit plays SmallHit, then Escape, Damage, Stop.
    return {"Paralysis_Start", "SmallHit"};
}

bool IsIdleAnimation(std::string_view anim) {
    // The brothers' own cycle, logged only when LICHII_COOP_DEBUG_OBJECTS asks (the cap).
    constexpr std::string_view kIdle[] = {"Dig", "Sleep", "GetUpBrothers", "WaitBrothers",
                                          "Turn", "Attack", "Wait", "Loading_Ed"};
    for (const std::string_view i : kIdle) {
        if (anim == i) {
            return true;
        }
    }
    return false;
}

std::set<std::string> ParseAnimations(std::string_view text) {
    std::set<std::string> out;
    while (!text.empty()) {
        const std::size_t comma = text.find(',');
        std::string_view part = text.substr(0, comma);
        while (!part.empty() && part.front() == ' ') part.remove_prefix(1);
        while (!part.empty() && part.back() == ' ') part.remove_suffix(1);
        if (!part.empty()) {
            out.emplace(part);
        }
        if (comma == std::string_view::npos) {
            break;
        }
        text.remove_prefix(comma + 1);
    }
    return out;
}

bool Ready::Update(std::optional<bool> battle, std::uint64_t now_us) {
    if (!battle || *battle) {
        ready_ = true;
        false_since_ = 0;
        return ready_;
    }
    if (false_since_ == 0) {
        false_since_ = std::max<std::uint64_t>(now_us, 1);
    }
    if (now_us >= false_since_ && now_us - false_since_ >= kHoldUs) {
        ready_ = false;
    }
    return ready_;
}

void Puzzle::Look(const std::string& scene, const std::vector<Seen>& seen,
                  const std::optional<proto::Vec3>& player, std::uint64_t now_us, Out& out) {
    if (scene != scene_) {
        scene_ = scene;
        first_seen_us_ = 0;
        animation_.clear();
        echo_until_.clear();
        given_.clear();
        solved_.clear();
        solve_due_.clear();
        if (!pending_.empty()) {
            out.notes.push_back("scrubs: " + std::to_string(pending_.size()) +
                                " hits from other games dropped: we left the scene");
            pending_.clear();
        }
    }
    here_.clear();
    bool brothers = false;
    std::map<std::uint64_t, std::string> animation;
    for (const Seen& s : seen) {
        here_[s.hash] = Here{s.address, s.id};
        const Brother* b = FindBrother(s.hash);
        if (b == nullptr) {
            continue;
        }
        brothers = true;
        const auto it = animation_.find(s.address);
        const std::string before = it != animation_.end() ? it->second : std::string();
        const auto send_hit = [&] {
            given_[b->hash] = now_us;  // our own hit: our manager took it itself (a copy's: given below)
            proto::WorldHit h;
            h.scene = scene;
            h.hash = b->hash;
            h.at = s.position;
            h.from = player.value_or(s.position);
            out.send.push_back(std::move(h));
            out.notes.push_back("scrubs: " + Label(*b) + " hit here (order " + std::to_string(b->order) +
                                "): sending");
        };
        // fix-shield-nut-r2-0152: our Link's hit on a copy goes out at the hit (Seen::our_hit), once per try.
        if (s.copy && s.our_hit && it != animation_.end() && !IsHitAnimation(before, hit_animations_) &&
            !given_.contains(b->hash) && !solved_.contains(b->manager)) {
            send_hit();
            // Our manager too, as another player's hit: a copy's own hit move is refused (enemy-sync phase 6), and that
            // move's AI is what tells the manager. Untold, our order is wrong if the brothers become ours, and a
            // Kokiri Forest grotto's chest does not open here.
            pending_.push_back(Want{b->hash, 0, now_us});
        }
        if (!s.animation.empty() && s.animation != before) {
            // Issue 144: the last right hit (here or given) on the last brother in
            // order: the manager is solved. A SmallHit on another brother (a wrong
            // order, not seen yet) does not count. A given last hit has no SmallHit (that is the hit body's own
            // reaction): he goes straight to his run, 'Escape' (fix-brothers-guest-hit-lost-0152).
            if (it != animation_.end() && b->order == kLastOrder &&
                (s.animation.find("SmallHit") != std::string::npos ||
                 s.animation.find("Escape") != std::string::npos) &&
                solved_.insert(b->manager).second) {
                out.notes.push_back("scrubs: " + Label(*b) + " took the last hit: its manager is solved here");
                if (!SolveFlags(b->manager).empty()) {
                    solve_due_.insert(b->manager);  // issue 243: the fight ends at the hit
                }
            }
            if (anim_lines_ < kMaxAnimLines && !IsIdleAnimation(s.animation)) {
                ++anim_lines_;
                char at[64];
                std::snprintf(at, sizeof at, " at %.2f %.2f %.2f", s.position[0], s.position[1], s.position[2]);
                out.notes.push_back("scrubs: " + Label(*b) + " (order " + std::to_string(b->order) + ", id " +
                                    std::to_string(s.id) + ") anim '" + s.animation + "'" + at);
            }
            // The first look at a brother is its baseline, never a hit.
            if (it != animation_.end() && IsHitAnimation(s.animation, hit_animations_) &&
                !IsHitAnimation(before, hit_animations_)) {
                const auto echo = echo_until_.find(b->hash);
                if (echo != echo_until_.end() && now_us < echo->second) {
                    out.notes.push_back("scrubs: " + Label(*b) +
                                        " hit by another game's hit given here: not sent back");
                } else if (s.copy && given_.contains(b->hash)) {
                    out.notes.push_back("scrubs: " + Label(*b) + " stunned by our own hit: sent already");
                } else if (s.copy && !s.own_hit) {
                    // design-deku-scrubs-231-0144: its owner's stun shown on our copy; the owner's game sends it.
                    out.notes.push_back("scrubs: " + Label(*b) + " stunned in its owner P" + std::to_string(s.owner) +
                                        "'s game: shown here, not sent");
                } else {
                    send_hit();
                }
            }
        }
        animation[s.address] = s.animation.empty() ? before : s.animation;
    }
    animation_ = std::move(animation);
    CatchUp(seen, now_us, out);
    // Issue 243: the solve flags of a manager solved here, once our Link is in no event.
    if (!solve_due_.empty() && !in_event_) {
        for (const std::uint64_t m : solve_due_) {
            const auto flags = SolveFlags(m);
            out.solve.insert(out.solve.end(), flags.begin(), flags.end());
            out.notes.push_back("scrubs: manager " + Hex(m) + " solved at the hit: its " +
                                std::to_string(flags.size()) + " solve flags are set here (issue 243)");
        }
        solve_due_.clear();
    } else if (!solve_due_.empty() && in_event_ && !solve_waited_) {
        out.notes.push_back("scrubs: the solve flags wait: our Link is in an event");
    }
    solve_waited_ = !solve_due_.empty();
    if (!brothers) {
        first_seen_us_ = 0;  // out of their room: a later visit settles again
    } else if (first_seen_us_ == 0) {
        first_seen_us_ = now_us;
    }
    look_us_ = now_us;
}

void Puzzle::CatchUp(const std::vector<Seen>& seen, std::uint64_t now_us, Out& out) {
    if (first_seen_us_ == 0 || now_us < first_seen_us_ + kSettleUs) {
        return;  // (a kept hit of an earlier try is no catch-up either)
    }
    std::set<std::uint64_t> stunned;  // managers with a brother stunned now
    std::vector<std::pair<const Brother*, std::uint8_t>> due;
    for (const Seen& s : seen) {
        const Brother* b = FindBrother(s.hash);
        if (b == nullptr || !IsStunned(s.animation)) {
            continue;
        }
        stunned.insert(b->manager);
        if (s.copy && !given_.contains(b->hash) && !solved_.contains(b->manager)) {
            due.emplace_back(b, s.owner);
        }
    }
    for (auto it = given_.begin(); it != given_.end();) {
        const Brother* b = FindBrother(it->first);
        const bool over = b == nullptr || (!stunned.contains(b->manager) && now_us >= it->second + kEchoUs);
        it = over ? given_.erase(it) : std::next(it);
    }
    if (due.empty()) {
        return;
    }
    std::sort(due.begin(), due.end(), [](const auto& a, const auto& b) { return a.first->order < b.first->order; });
    std::string which;
    for (const auto& [b, owner] : due) {
        pending_.push_back(Want{b->hash, owner, now_us});
        given_[b->hash] = now_us;
        echo_until_[b->hash] = now_us + kEchoUs;
        which += (which.empty() ? "" : ", ") + std::string(b->name);
    }
    out.notes.push_back("scrubs: caught up with " + std::to_string(due.size()) + " hits (" + which +
                        "): stunned in their owner's game, never given to our manager");
}

bool Puzzle::Receive(const proto::WorldHit& h, std::uint64_t now_us) {
    const Brother* b = FindBrother(h.hash);
    if (b == nullptr) {
        return false;
    }
    const std::string from = "P" + std::to_string(h.player_number) + "'s hit on " + Label(*b);
    if (h.scene != scene_) {
        notes_.push_back("scrubs: " + from + " in " + h.scene + " dropped: not our scene");
    } else if (solved_.contains(b->manager)) {
        notes_.push_back("scrubs: " + from + " dropped: solved here already (issue 144)");
    } else if (first_seen_us_ == 0) {
        notes_.push_back("scrubs: " + from + " dropped: our brothers are not loaded");
    } else if (now_us < first_seen_us_ + kSettleUs) {
        notes_.push_back("scrubs: " + from + " dropped: we just came (a kept hit of an earlier try)");
    } else if (given_.contains(b->hash)) {
        notes_.push_back("scrubs: " + from + " dropped: given to our manager this try already (caught up)");
    } else {
        given_[b->hash] = now_us;
        pending_.push_back(Want{b->hash, h.player_number, now_us});
        echo_until_[b->hash] = now_us + kEchoUs;
        notes_.push_back("scrubs: " + from + " (order " + std::to_string(b->order) + ") to give here");
    }
    return true;
}

std::optional<CoopPuppet::Call> Puzzle::Step(CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                             std::uint64_t main, std::uint64_t now_us) {
    if (after_call) {
        const Next done = next_;
        next_ = Next::none;
        if (done == Next::malloc) {
            if (result == 0) {
                malloc_failed_ = true;
                notes_.push_back("scrubs: the game's malloc gave nothing; hits from other games off");
                pending_.clear();
                return std::nullopt;
            }
            block_ = result;
        } else if (done == Next::send) {
            given_actors_.push_back(current_actor_);
            if (const Brother* b = FindBrother(current_.hash)) {
                notes_.push_back("scrubs: " + HitBy(current_.player) + " on " + Label(*b) +
                                 " given to our manager (order " + std::to_string(b->order) + ", send gave " +
                                 std::to_string(static_cast<std::int32_t>(result)) + ")");
            }
        }
    }
    if (in_event_ && !pending_.empty()) {
        return std::nullopt;  // issue 144: given after our Link's event
    }
    while (!pending_.empty()) {
        if (malloc_failed_) {
            pending_.clear();
            return std::nullopt;
        }
        if (block_ == 0) {
            CoopPuppet::Call c;
            c.function = main + addr::kMalloc;
            c.x[0] = addr::kBlockSize;
            next_ = Next::malloc;
            return c;
        }
        const Want w = pending_.front();
        pending_.pop_front();
        const Brother* b = FindBrother(w.hash);
        if (b == nullptr) {
            continue;
        }
        const std::string what = "scrubs: " + HitBy(w.player) + " on " + Label(*b);
        if (solved_.contains(b->manager)) {
            notes_.push_back(what + " dropped: solved here already (issue 144)");
            continue;
        }
        if (now_us > w.got_us + kWaitUs) {
            notes_.push_back(what + " dropped: waited too long");
            continue;
        }
        const auto brother = here_.find(b->hash);
        const auto manager = here_.find(b->manager);
        if (brother == here_.end() || manager == here_.end() || now_us > look_us_ + kFreshUs) {
            notes_.push_back(what + " dropped: our brother or manager is gone");
            continue;
        }
        std::uint32_t brother_id = 0;
        std::uint32_t manager_id = 0;
        if (!guest.Read(brother->second.address + addr::kTransceiverId, &brother_id, 4) ||
            !guest.Read(manager->second.address + addr::kTransceiverId, &manager_id, 4) || brother_id == 0 ||
            manager_id == 0 || brother_id != brother->second.id || manager_id != manager->second.id) {
            notes_.push_back(what + " dropped: our brother or manager changed since the walk");
            continue;
        }
        std::array<std::uint8_t, addr::kPayload + addr::kPayloadSize> block{};
        const std::uint32_t type = addr::kDefeatedOrderMessage;
        std::copy_n(reinterpret_cast<const std::uint8_t*>(&manager_id), 4, block.data() + addr::kHeader);
        std::copy_n(reinterpret_cast<const std::uint8_t*>(&type), 4, block.data() + addr::kHeader + 4);
        std::copy_n(reinterpret_cast<const std::uint8_t*>(&b->order), 4, block.data() + addr::kPayload);
        if (!guest.Write(block_, block.data(), block.size())) {
            notes_.push_back(what + " dropped: the block was not written");
            continue;
        }
        CoopPuppet::Call c;
        c.function = main + addr::kSend;
        c.x[0] = brother->second.address + addr::kTransceiver;
        c.x[1] = 0;
        c.x[2] = block_ + addr::kHeader;
        c.x[3] = block_ + addr::kPayload;
        next_ = Next::send;
        current_ = w;
        current_actor_ = brother->second.address;
        return c;
    }
    return std::nullopt;
}

void Puzzle::SetEvent(bool in_event_now, std::uint64_t now_us) {
    if (in_event_now) {
        last_event_us_ = now_us;
    }
    const bool in_event = in_event_now || (last_event_us_ != 0 && now_us < last_event_us_ + kEventTailUs);
    if (in_event == in_event_) {
        return;
    }
    in_event_ = in_event;
    if (!pending_.empty()) {
        notes_.push_back("scrubs: " + std::to_string(pending_.size()) + " hits from other games " +
                         (in_event ? "wait: our Link is in an event" : "given now: our Link's event ended"));
    }
    if (!in_event) {
        for (Want& w : pending_) {
            w.got_us = now_us;  // the wait for the cave starts again
        }
    }
}

std::vector<std::string> Puzzle::TakeNotes() {
    std::vector<std::string> out;
    out.swap(notes_);
    return out;
}

void Puzzle::Reset() {
    scene_.clear();
    first_seen_us_ = 0;
    look_us_ = 0;
    here_.clear();
    animation_.clear();
    echo_until_.clear();
    given_.clear();
    solved_.clear();
    solve_due_.clear();
    solve_waited_ = false;
    in_event_ = false;
    last_event_us_ = 0;
    pending_.clear();
    // block_ is the game's memory, kept for the run (a new game run: Reset
    // by the caller with a new Puzzle).
}

} // namespace CoopScrubs
