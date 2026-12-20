// SPDX-License-Identifier: GPL-3.0-or-later
// See coop_enemy_sound.h.

#include "coop_enemy_sound.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <unordered_map>

#include "coop_link_sound.h"
#include "coop_puppet.h"
#include "coop_puppet_sound.h"

namespace CoopEnemySound {

static_assert(kTextSize >= CoopLinkSound::kNameMax + 1);
static_assert(coop::protocol::kMaxLinkSoundChars == CoopLinkSound::kNameMax);

namespace {

namespace proto = coop::protocol;

struct Wait {
    proto::ObjectId id;
    std::string name;
    std::uint64_t at_ms = 0;
};

struct UserName {
    std::uint64_t user = 0;
    std::string name;
    auto operator<=>(const UserName&) const = default;
};

struct State {
    std::mutex mutex;
    std::unordered_map<std::uint64_t, proto::ObjectId> ours;  // our enemies' sound users
    std::vector<Copy> copies;
    std::unordered_map<std::uint64_t, std::size_t> copy_users;  // a copy's user -> its index in copies
    std::vector<Out> caught;
    std::map<UserName, std::uint64_t> own_ms;      // a copy's own start of a name, when (its user's)
    std::map<UserName, std::uint64_t> replay_ms;   // our replay of a name on a copy, when
    std::deque<Wait> queue;
    std::deque<std::uint64_t> played_ms;
    Counts counts;
    std::set<std::string> missing_said;
    std::vector<std::string> notes;
    // The calc thread's call state.
    enum class Pending : std::uint8_t { none, malloc, search, emit, kill } pending = Pending::none;
    std::uint64_t block = 0;
    Wait playing;
    std::uint64_t playing_user = 0;
    std::size_t tried = 0;  // searches this frame
    // review-0144-af: the replay started on each handle cell (empty name: free), stopped by the game's kill.
    struct Started {
        std::uint64_t user = 0;
        std::string name;
        std::uint64_t at_ms = 0;
    };
    std::array<Started, kHandles> started{};
    std::size_t killing = 0;      // the handle of the kill call made
    bool emit_after_kill = false;  // the found asset is emitted on that handle once it is free
};

State& S() {
    static State s;
    return s;
}

std::atomic<bool> g_any{false};             // ours or copies listed: the wrap looks
std::atomic<std::uint64_t> g_block{0};      // our replays' asset cell is in it

void AnyAgain(State& s) {  // under the mutex
    g_any.store(!s.ours.empty() || !s.copies.empty(), std::memory_order_release);
}

void Forget(std::map<UserName, std::uint64_t>& m, std::uint64_t now_ms) {  // under the mutex: older than kSameMs
    if (m.size() < 64) return;
    std::erase_if(m, [now_ms](const auto& e) { return now_ms - std::min(now_ms, e.second) > kSameMs; });
}

bool Within(const std::map<UserName, std::uint64_t>& m, const UserName& key, std::uint64_t now_ms) {
    const auto it = m.find(key);
    return it != m.end() && now_ms - std::min(now_ms, it->second) <= kSameMs;
}

void Note(State& s, std::string text) {  // under the mutex
    if (s.notes.size() < 32) s.notes.push_back(std::move(text));
}

std::uint64_t Pointer(CoopPuppet::Guest& guest, std::uint64_t address) {
    std::uint64_t value = 0;
    return address != 0 && guest.Read(address, &value, sizeof value) ? value : 0;
}

// review-0144-af: where a replay of (user, name) starts: the handle still playing that name on that user, else a free
// one, else the oldest; `kill` when it must be stopped first.
std::size_t SlotFor(const State& s, std::uint64_t user, const std::string& name, bool& kill) {
    std::size_t free = s.started.size(), oldest = 0;
    for (std::size_t i = 0; i < s.started.size(); ++i) {
        const auto& st = s.started[i];
        if (!st.name.empty() && st.user == user && st.name == name) {
            kill = true;
            return i;
        }
        if (st.name.empty()) {
            free = std::min(free, i);
        } else if (s.started[oldest].name.empty() || st.at_ms < s.started[oldest].at_ms) {
            oldest = i;
        }
    }
    kill = free == s.started.size();
    return kill ? oldest : free;
}

CoopPuppet::Call Kill(State& s, std::size_t slot, std::uint64_t main_base, bool emit_after) {  // under the mutex
    s.killing = slot;
    s.emit_after_kill = emit_after;
    s.pending = State::Pending::kill;
    CoopPuppet::Call c;
    c.function = main_base + CoopPuppetSound::addr::kKill;
    c.x[0] = s.block + kHandlesAt + 8 * slot;
    return c;
}

CoopPuppet::Call Emit(State& s, std::size_t slot, std::uint64_t now_ms, std::uint64_t main_base) {  // under the mutex
    CoopPuppet::Call c;
    c.function = main_base + CoopLinkSound::addr::kEmit;
    c.x[0] = s.playing_user;
    c.x[1] = s.block + kAssetAt;
    c.x[2] = s.block + kHandlesAt + 8 * slot;
    s.started[slot] = State::Started{s.playing_user, s.playing.name, now_ms};
    s.pending = State::Pending::emit;
    Forget(s.replay_ms, now_ms);
    s.replay_ms[UserName{s.playing_user, s.playing.name}] = now_ms;
    s.played_ms.push_back(now_ms);
    ++s.counts.played;
    return c;
}

}  // namespace

void SetOurs(std::vector<Ours> ours) {
    State& s = S();
    std::lock_guard lock(s.mutex);
    s.ours.clear();
    for (const Ours& o : ours) {
        if (o.user != 0) s.ours.emplace(o.user, o.id);
    }
    AnyAgain(s);
}

void SetCopies(std::vector<Copy> copies) {
    State& s = S();
    std::lock_guard lock(s.mutex);
    std::erase_if(copies, [](const Copy& c) { return c.actor == 0 || c.user == 0; });
    s.copies = std::move(copies);
    s.copy_users.clear();
    for (std::size_t i = 0; i < s.copies.size(); ++i) s.copy_users.emplace(s.copies[i].user, i);
    AnyAgain(s);
}

bool OnEmit(std::uint64_t user, std::uint64_t asset_cell, const Read& read, std::uint64_t now_ms) {
    if (user == 0 || !g_any.load(std::memory_order_acquire)) {
        return false;  // nearly every call: nothing shared
    }
    const std::uint64_t block = g_block.load(std::memory_order_relaxed);
    if (block != 0 && asset_cell >= block && asset_cell < block + kBlockSize) {
        return false;  // our own replay on a copy: it plays
    }
    State& s = S();
    {
        std::lock_guard lock(s.mutex);
        if (!s.ours.contains(user) && !s.copy_users.contains(user)) {
            return false;
        }
    }
    std::string name = CoopLinkSound::NameAt(asset_cell, read);  // (outside the lock: guest reads)
    if (name.empty() || !proto::valid_link_sound_name(name)) {
        return false;
    }
    std::lock_guard lock(s.mutex);
    if (const auto o = s.ours.find(user); o != s.ours.end()) {
        if (s.caught.size() < kCaughtMax) {
            s.caught.push_back(Out{o->second, std::move(name)});
            ++s.counts.caught;
        }
        return false;
    }
    if (!s.copy_users.contains(user)) {
        return false;  // (the list changed meanwhile)
    }
    UserName key{user, std::move(name)};
    if (Within(s.replay_ms, key, now_ms)) {
        ++s.counts.answered;  // the owner's start of it already plays on this copy
        return true;
    }
    Forget(s.own_ms, now_ms);
    s.own_ms[std::move(key)] = now_ms;
    return false;
}

std::vector<Out> TakeCaught() {
    State& s = S();
    std::lock_guard lock(s.mutex);
    return std::exchange(s.caught, {});
}

bool Limiter::Allow(const Out& out, std::uint64_t now_ms) {
    while (!sent_ms_.empty() && now_ms - std::min(now_ms, sent_ms_.front()) >= 1000) sent_ms_.pop_front();
    if (sent_ms_.size() >= kSendPerSecond) return false;
    auto key = std::make_pair(out.id, out.name);
    if (const auto it = last_ms_.find(key); it != last_ms_.end() && now_ms - std::min(now_ms, it->second) < kRepeatMs) {
        return false;
    }
    if (last_ms_.size() >= 256) last_ms_.clear();
    last_ms_[std::move(key)] = now_ms;
    sent_ms_.push_back(now_ms);
    return true;
}

void Heard(const proto::EnemySound& m, std::uint64_t now_ms) {
    if (m.player_number == 0 || !proto::valid_link_sound_name(m.name)) return;
    State& s = S();
    std::lock_guard lock(s.mutex);
    if (s.queue.size() >= kQueueMax) {
        s.queue.pop_front();
        ++s.counts.stale;
    }
    s.queue.push_back(Wait{m.id, m.name, now_ms});
    ++s.counts.heard;
}

Counts CountsNow() {
    State& s = S();
    std::lock_guard lock(s.mutex);
    return s.counts;
}

void Reset(bool keep_playing) {
    State& s = S();
    std::lock_guard lock(s.mutex);
    if (!keep_playing) s.started = {};
    s.ours.clear();
    s.copies.clear();
    s.copy_users.clear();
    s.caught.clear();
    s.own_ms.clear();
    s.replay_ms.clear();
    s.queue.clear();
    s.played_ms.clear();
    s.counts = {};
    s.missing_said.clear();
    s.notes.clear();
    s.pending = State::Pending::none;
    AnyAgain(s);
}

std::vector<std::string> TakeNotes() {
    State& s = S();
    std::lock_guard lock(s.mutex);
    return std::exchange(s.notes, {});
}

std::optional<CoopPuppet::Call> Next(CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                     std::uint64_t now_ms, std::uint64_t main_base) {
    State& s = S();
    std::lock_guard lock(s.mutex);
    const State::Pending was = std::exchange(s.pending, State::Pending::none);
    if (!after_call) {
        s.tried = 0;
    } else if (was == State::Pending::malloc) {
        const std::array<std::uint8_t, kBlockSize> clean{};
        s.block = result != 0 && guest.Write(result, clean.data(), clean.size()) ? result : 0;
        g_block.store(s.block, std::memory_order_relaxed);
        if (s.block == 0) return std::nullopt;  // (no memory: next frame)
    } else if (was == State::Pending::kill) {
        s.started[s.killing] = {};
        ++s.counts.stopped;
        if (std::exchange(s.emit_after_kill, false) && main_base != 0) {
            return Emit(s, s.killing, now_ms, main_base);  // the asset found before the kill is still in the block
        }
    } else if (was == State::Pending::search) {
        const std::uint64_t asset = (result & 1) != 0 ? Pointer(guest, s.block + kAssetAt) : 0;
        if (asset != 0) {
            bool kill = false;
            const std::size_t slot = SlotFor(s, s.playing_user, s.playing.name, kill);
            return kill ? Kill(s, slot, main_base, true) : Emit(s, slot, now_ms, main_base);
        }
        ++s.counts.missing;
        if (s.missing_said.size() < kNotesMax && s.missing_said.insert(s.playing.name).second) {
            Note(s, "coop: enemy sound '" + s.playing.name + "' is not in the copy's sound user '" +
                        CoopPuppetSound::UserName(guest, s.playing_user) + "' (first time)");
        }
    }
    if (main_base != 0 && s.block != 0) {
        // review-0144-af: a replay older than kLongestMs is stopped (a looped asset never gets the owner's stop).
        for (std::size_t i = 0; i < s.started.size(); ++i) {
            const auto& st = s.started[i];
            if (!st.name.empty() && now_ms - std::min(now_ms, st.at_ms) >= kLongestMs) {
                return Kill(s, i, main_base, false);
            }
        }
    }
    if (main_base == 0 || s.queue.empty()) {
        return std::nullopt;  // nothing heard: no call, no memory
    }
    if (s.block == 0) {
        if (after_call) return std::nullopt;
        CoopPuppet::Call c;
        c.function = main_base + CoopPuppet::addr::kMalloc;
        c.x[0] = kBlockSize;
        s.pending = State::Pending::malloc;
        return c;
    }
    while (!s.queue.empty() && s.tried < kPlaysPerFrame) {
        while (!s.played_ms.empty() && now_ms - std::min(now_ms, s.played_ms.front()) >= 1000) s.played_ms.pop_front();
        if (s.played_ms.size() >= kPlayPerSecond) return std::nullopt;  // (waits; stale ones go later)
        Wait w = std::move(s.queue.front());
        s.queue.pop_front();
        if (now_ms - std::min(now_ms, w.at_ms) > kStaleMs) {
            ++s.counts.stale;
            continue;
        }
        const auto copy = std::find_if(s.copies.begin(), s.copies.end(), [&w](const Copy& c) { return c.id == w.id; });
        // The copy's user read again now (the list is the share step's): the same, and still a sound user.
        const std::uint64_t user = copy != s.copies.end() ? CoopPuppetSound::SoundUser(guest, copy->actor) : 0;
        if (user == 0 || user != copy->user || !CoopPuppetSound::LooksLikeUser(guest, user)) {
            ++s.counts.no_copy;  // not here (another place, gone, not shared yet)
            continue;
        }
        if (Within(s.own_ms, UserName{user, w.name}, now_ms)) {
            ++s.counts.same;  // the copy's own game started it already
            continue;
        }
        const std::uint64_t resource = Pointer(guest, user + CoopLinkSound::addr::kUserResource);
        const std::uint64_t accessor =
            Pointer(guest, resource != 0 ? resource + CoopLinkSound::addr::kResourceAccessor : 0);
        std::array<char, kTextSize> text{};
        std::memcpy(text.data(), w.name.data(), std::min<std::size_t>(w.name.size(), kTextSize - 1));
        const std::uint64_t zero = 0;
        if (accessor == 0 || !guest.Write(s.block + kTextAt, text.data(), text.size()) ||
            !guest.Write(s.block + kAssetAt, &zero, sizeof zero)) {
            ++s.counts.no_copy;
            continue;
        }
        ++s.tried;
        s.playing = std::move(w);
        s.playing_user = user;
        CoopPuppet::Call c;
        c.function = main_base + CoopLinkSound::addr::kSearchAsset;
        c.x[0] = accessor;
        c.x[1] = s.block + kAssetAt;
        c.x[2] = s.block + kTextAt;
        s.pending = State::Pending::search;
        return c;
    }
    return std::nullopt;
}

}  // namespace CoopEnemySound
