// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_ocarina_sound.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <span>

#include "coop/host/game_memory.hpp"
#include "coop/protocol/messages.hpp"
#include "coop_event_owner.h"

namespace CoopOcarinaSound {

namespace {

// OcarinaMgr's table, read from its constructor (main + 0xe7c5d0 on).
constexpr std::array<const char*, kNoteCount> kNotes{
    "LowB", "LowC", "LowCsharp", "D", "Dsharp", "E",  "F",     "Fsharp",     "G",     "Gsharp",
    "A",    "Asharp", "B",       "C", "Csharp", "HighD", "HighDsharp", "HighE", "HighF"};

} // namespace

const char* NoteName(std::uint8_t note) {
    return note >= 1 && note <= kNoteCount ? kNotes[note - 1] : "";
}

std::string AssetName(std::uint8_t note) {
    const char* name = NoteName(note);
    return *name != '\0' ? std::string("Ocarina_") + name : std::string();
}

bool Playing(std::string_view command) {
    return command.starts_with("DemoOcarina") && command.find("MelodyGet") == std::string_view::npos;
}

namespace {

// The twelve playbacks, ids kSongFirst on (the SLink "Ocarina" user's assets; Sound/Resource/Stream/*.bwav).
constexpr std::array<const char*, kSongCount> kSongs{
    "ZeldaLullaby", "EponaSong",     "SariaSong",    "SunSong",        "TimeSong",       "StormSong",
    "ForestMinuet", "FireBolero",    "WaterSerenade", "ShadowNocturne", "SpiritRequiem", "LightPrelude"};

std::string Hex(std::uint64_t v) {
    char out[24];
    std::snprintf(out, sizeof out, "%#llx", static_cast<unsigned long long>(v));
    return out;
}

} // namespace

std::uint8_t SoundId(std::string_view name) {
    constexpr std::string_view kPrefix = "Ocarina_";
    if (!name.starts_with(kPrefix)) {
        return 0;
    }
    const std::string_view rest = name.substr(kPrefix.size());
    for (std::size_t i = 0; i < kNotes.size(); ++i) {
        if (rest == kNotes[i]) return static_cast<std::uint8_t>(i + 1);
    }
    for (std::size_t i = 0; i < kSongs.size(); ++i) {
        if (rest == kSongs[i]) return static_cast<std::uint8_t>(kSongFirst + i);
    }
    return 0;
}

bool SongPlayback(std::string_view name) {
    for (const std::string_view prefix : {std::string_view("Ocarina_"), std::string_view("Melody_")}) {
        if (name.starts_with(prefix)) {
            const std::string_view rest = name.substr(prefix.size());
            return std::find(kSongs.begin(), kSongs.end(), rest) != kSongs.end();
        }
    }
    return false;
}

std::string SoundName(std::uint8_t id) {
    if (IsNote(id)) return AssetName(id);
    if (id >= kSongFirst && id < kSongFirst + kSongCount) return std::string("Ocarina_") + kSongs[id - kSongFirst];
    return {};
}

bool OpensSession(std::string_view command) {
    return Playing(command) || command.starts_with("Ocarina");
}

SessionRule::Step SessionRule::Update(const std::optional<std::string>& command, const std::string& scene,
                                      bool blocked, std::uint64_t now_ms) {
    const bool was = open_;
    bool cut = false;
    if (scene != scene_) {
        scene_ = scene;
        cut = open_;
        open_ = false;
    }
    if (blocked) {
        open_ = false;
    } else if (command && OpensSession(*command)) {
        open_ = true;
        last_ms_ = now_ms;
    } else if (open_ && now_ms >= last_ms_ && now_ms - last_ms_ >= kTailMs) {
        open_ = false;
    }
    return Step{open_, was && (cut || !open_)};
}

bool SongTracker::Catch(std::uint8_t id, std::uint64_t user, std::uint64_t now_ms) {
    if (id < kSongFirst || id > coop::protocol::kOcarinaSoundLast) {
        return false;
    }
    if (const auto it = last_.find(id); it != last_.end() && now_ms >= it->second && now_ms - it->second < kRepeatMs) {
        return false;
    }
    while (!starts_.empty() && now_ms >= starts_.front() && now_ms - starts_.front() >= 1000) {
        starts_.pop_front();
    }
    if (starts_.size() >= kStartsPerSecond || tracked_.size() >= kTrackedMax) {
        return false;
    }
    last_[id] = now_ms;
    starts_.push_back(now_ms);
    tracked_.push_back(Tracked{id, user, now_ms, 0});
    return true;
}

std::vector<std::uint8_t> SongTracker::Watch(std::uint64_t user, const Events& events, std::uint64_t now_ms) {
    std::vector<std::uint8_t> ended;
    auto& known = known_[user];
    std::set<std::uint64_t> bound;
    for (const auto& t : tracked_) {
        if (t.user == user && t.event != 0) bound.insert(t.event);
    }
    for (auto it = tracked_.begin(); it != tracked_.end();) {
        if (it->user != user) {
            ++it;
            continue;
        }
        const std::uint64_t age = now_ms >= it->caught_ms ? now_ms - it->caught_ms : 0;
        bool done = age >= kTrackLongestMs;
        if (!done && it->event == 0) {
            const std::string name = SoundName(it->id);
            std::uint64_t fresh = 0;
            std::uint64_t any = 0;
            for (const auto& [event, n] : events) {
                if (n != name || bound.contains(event)) continue;
                if (fresh == 0 && !known.contains(event)) fresh = event;
                if (any == 0) any = event;
            }
            if (fresh != 0) {
                it->event = fresh;
            } else if (age >= kBindMs) {
                it->event = any;
                done = any == 0;  // never seen in the list: it ended (or never played)
            }
            if (it->event != 0) bound.insert(it->event);
        } else if (!done) {
            done = std::none_of(events.begin(), events.end(), [&](const auto& e) { return e.first == it->event; });
        }
        if (done) {
            ended.push_back(it->id);
            it = tracked_.erase(it);
        } else {
            ++it;
        }
    }
    known.clear();
    for (const auto& e : events) known.insert(e.first);
    return ended;
}

std::vector<std::uint64_t> SongTracker::Users() const {
    std::vector<std::uint64_t> out;
    for (const auto& t : tracked_) {
        if (std::find(out.begin(), out.end(), t.user) == out.end()) out.push_back(t.user);
    }
    return out;
}

void SongTracker::Clear() {
    tracked_.clear();
    known_.clear();
}

bool NoteSender::Catch(std::uint8_t note, std::uint64_t user, bool playing, std::uint64_t now_ms) {
    if (!playing || !IsNote(note)) {
        return false;
    }
    // The newest wins: the one sounding is let go by the watcher's game when this one starts there.
    sounding_ = note;
    user_ = user;
    caught_ms_ = now_ms;
    event_ = 0;
    unseen_ = false;
    return true;
}

bool NoteSender::Watch(std::uint64_t user, const Events& events, std::uint64_t now_ms) {
    auto& known = known_[user];
    bool ended = false;
    if (sounding_ != 0 && user == user_) {
        const std::string name = AssetName(sounding_);
        if (event_ == 0) {
            // Ours is the first entry of its name new since the last read (a replay of the same note already
            // sounding there is known, so never bound).
            for (const auto& [event, n] : events) {
                if (n == name && !known.contains(event)) {
                    event_ = event;
                    break;
                }
            }
            if (event_ == 0 && now_ms >= caught_ms_ && now_ms - caught_ms_ >= kNoteBindMs) {
                ended = true;  // never seen in the list: ended (or never played)
                unseen_ = true;
            }
        } else {
            ended = std::none_of(events.begin(), events.end(), [&](const auto& e) { return e.first == event_; });
        }
        if (ended) {
            sounding_ = 0;
            event_ = 0;
        }
    }
    known.clear();
    for (const auto& e : events) known.insert(e.first);
    return ended;
}

bool NoteSender::Stop() {
    const bool was = sounding_ != 0;
    sounding_ = 0;
    event_ = 0;
    return was;
}

void NoteSender::Clear() {
    Stop();
    unseen_ = false;
    known_.clear();
}

// --- phase 4: bends --------------------------------------------------------------------------------------------

Bend BendOf(std::uint8_t bend_byte, std::uint8_t depth_byte, std::uint32_t state, std::uint8_t replay) {
    if ((state < 32 && ((bend::kReplayStates >> state) & 1u) != 0) || (replay & 1u) != 0) {
        return Bend{};  // the game forces 0x80/0x80 on a replayed note
    }
    Bend b;
    b.pitch = static_cast<std::int8_t>(static_cast<int>(bend_byte) - 128);
    b.vibrato = static_cast<std::uint8_t>(depth_byte > bend::kRestByte ? depth_byte - bend::kRestByte : 0);
    return b;
}

float BendRatio(const Bend& b, float phase) {
    // main+0x335add8: exp2f(bend / 6); main+0x335b110: * exp2f(depth / 96 * sinf(phase)), only for depth > 0.
    const float bend_v = static_cast<float>(b.pitch) / 128.0f;
    float ratio = std::exp2(bend_v * (1.0f / 6.0f));
    if (b.vibrato != 0) {
        const float depth = static_cast<float>(b.vibrato) / 128.0f;
        ratio *= std::exp2(depth * (1.0f / 96.0f) * std::sin(phase));
    }
    return ratio;
}

float VibratoStep(float phase, float dt_s) {
    constexpr float kTwoPi = 6.28318530718f;
    float p = phase + dt_s * bend::kVibratoRadPerSecond;
    p -= kTwoPi * std::floor(p / kTwoPi);
    return p >= kTwoPi || p < 0.0f ? 0.0f : p;
}

namespace {
template <typename T>
bool ReadAt(coop::host::GameMemory& m, std::uint64_t at, T& out) {
    if (at == 0) return false;
    std::array<std::uint8_t, sizeof(T)> raw{};
    if (!m.read(at, std::span<std::uint8_t>(raw.data(), raw.size()))) return false;
    std::memcpy(&out, raw.data(), sizeof(T));
    return true;
}
} // namespace

std::optional<Bend> ReadBend(coop::host::GameMemory& memory) {
    const std::uint64_t base = memory.main_base();
    std::uint64_t root_cell = 0, root = 0, parts = 0, data = 0, mgr = 0, vtable = 0;
    std::int32_t count = 0;
    if (base == 0 || !ReadAt(memory, base + bend::kMgrRootGot, root_cell) || !ReadAt(memory, root_cell, root) ||
        !ReadAt(memory, root + bend::kRootParts, parts) || !ReadAt(memory, parts + bend::kPartsCount, count) ||
        count < bend::kPartsMin || !ReadAt(memory, parts + bend::kPartsData, data) ||
        !ReadAt(memory, data + bend::kMgrSlot, mgr) || !ReadAt(memory, mgr, vtable) ||
        vtable != base + bend::kMgrVtable) {
        return std::nullopt;
    }
    std::uint32_t state = 0;
    std::array<std::uint8_t, 2> bytes{};
    std::uint8_t replay = 0;
    if (!ReadAt(memory, mgr + bend::kMgrState, state) || !ReadAt(memory, mgr + bend::kMgrBend, bytes) ||
        !ReadAt(memory, mgr + bend::kMgrReplay, replay)) {
        return std::nullopt;
    }
    return BendOf(bytes[0], bytes[1], state, replay);
}

std::optional<Bend> BendSender::Frame(bool sounding, const std::optional<Bend>& now, std::uint64_t now_ms) {
    const Bend want = sounding ? now.value_or(Bend{}) : Bend{};
    if (want == sent_) {
        return std::nullopt;
    }
    // The note's end puts the others at rest at once; a change while it sounds waits for the rate.
    if (sounding && sent_ms_ != 0 && now_ms < sent_ms_ + kBendEveryMs) {
        return std::nullopt;  // sent on a later frame (the newest value then)
    }
    sent_ = want;
    sent_ms_ = now_ms == 0 ? 1 : now_ms;
    return want;
}

namespace {

std::atomic<bool> g_open{false};
std::atomic<std::uint64_t> g_own_user{0};

struct Sender {
    std::mutex m;
    SessionRule rule;
    SongTracker tracker;
    NoteSender notes;                  // phase 2: the note our game started
    BendSender bends;                  // phase 4: its bend and vibrato
    bool bend_said = false;            // the first bend sent this session, logged
    std::vector<std::uint8_t> notes_out;
    bool unseen_said = false;          // the "never seen in the list" line, once per session
    std::string command;               // our command this frame (for the lines)
    std::set<std::string, std::less<>> said;  // names logged this session
    std::vector<Send> sends;
    std::vector<std::string> lines;
};
Sender& TheSender() {
    static Sender s;
    return s;
}

} // namespace

bool SessionOpen() {
    return g_open.load(std::memory_order_relaxed);
}

std::uint64_t OwnOcarinaUser() {
    return g_own_user.load(std::memory_order_relaxed);
}

void Caught(const std::string& name, std::uint64_t user, bool replay, std::uint64_t now_ms) {
    const std::uint8_t id = SoundId(name);
    if (!replay && IsNote(id)) {
        g_own_user.store(user, std::memory_order_relaxed);
    }
    if (!replay && SongPlayback(name)) {
        // Issue 621: a song our own game recognised; its close-up is a cutscene of ours (coop_event_owner.h).
        CoopEventOwner::SongPlayed();
    }
    auto& s = TheSender();
    std::lock_guard lock(s.m);
    if (!g_open.load(std::memory_order_relaxed)) {
        return;  // closed meanwhile
    }
    std::string what;
    if (replay) {
        what = "a replay (its cell is in a puppet block): not sent";
    } else if (id == 0) {
        what = "not on the list";
    } else if (IsNote(id)) {
        if (s.notes.Catch(id, user, Playing(s.command), now_ms)) {
            s.notes_out.push_back(id);
            what = "note, sent";
        } else {
            what = "note, not sent (our command is not playing the Ocarina)";
        }
    } else if (s.tracker.Catch(id, user, now_ms)) {
        s.sends.push_back(Send{id, coop::protocol::ocarina_sound::start});
        what = "sent id " + std::to_string(id);
    } else {
        what = "id " + std::to_string(id) + " not sent (limiter)";
    }
    if (s.said.size() < kHeardLinesMax && s.said.insert(name).second) {
        s.lines.push_back("ocarina heard: our game started '" + name + "' on user " + Hex(user) + " (cmd '" +
                          s.command + "'): " + what);
    }
}

std::vector<std::uint64_t> WatchedUsers() {
    if (!g_open.load(std::memory_order_relaxed)) {
        return {};  // the tracker is empty outside a session (Step clears it)
    }
    auto& s = TheSender();
    std::lock_guard lock(s.m);
    // The game's Ocarina user our notes went to is read every walk while the session is open, tracked or not: its
    // entries are then known before a song is caught, so a replay already playing there is never bound as ours.
    std::vector<std::uint64_t> users = s.tracker.Users();
    if (const std::uint64_t own = g_own_user.load(std::memory_order_relaxed);
        own != 0 && std::find(users.begin(), users.end(), own) == users.end()) {
        users.push_back(own);
    }
    return users;
}

void Watch(std::uint64_t user, const Events& events, std::uint64_t now_ms) {
    auto& s = TheSender();
    std::lock_guard lock(s.m);
    for (const std::uint8_t id : s.tracker.Watch(user, events, now_ms)) {
        s.sends.push_back(Send{id, coop::protocol::ocarina_sound::stop});
    }
    const std::uint8_t note = s.notes.sounding();
    if (s.notes.Watch(user, events, now_ms)) {
        s.notes_out.push_back(0);
        if (s.notes.unseen() && !s.unseen_said) {
            // The risk named in the design: a note whose sound never shows in the list is cut after kNoteBindMs.
            s.unseen_said = true;
            s.lines.push_back("ocarina heard: note '" + AssetName(note) + "' never seen in user " + Hex(user) +
                              "'s running list: note 0 sent after " + std::to_string(kNoteBindMs) +
                              " ms (said once a session)");
        }
    }
}

FrameOut Step(const std::optional<std::string>& command, const std::string& scene, bool blocked,
              std::uint64_t now_ms, const std::function<std::optional<Bend>()>& read_bend) {
    auto& s = TheSender();
    std::lock_guard lock(s.m);
    const bool was = s.rule.open();
    const auto step = s.rule.Update(command, scene, blocked, now_ms);
    s.command = command.value_or(std::string());
    // The note ends with playing (put away, the song's cutscene) and with the session.
    if ((step.closed_now || !Playing(s.command)) && s.notes.Stop()) {
        s.notes_out.push_back(0);
    }
    if (step.closed_now) {
        s.tracker.Clear();
        s.notes.Clear();
        s.unseen_said = false;
        s.sends.push_back(Send{0, coop::protocol::ocarina_sound::stop_all});
        s.lines.push_back("ocarina heard: session closed (" + std::to_string(s.said.size()) + " names seen)");
        s.said.clear();
    }
    if (step.open && (!was || step.closed_now)) {
        s.lines.push_back("ocarina heard: session open (cmd '" + s.command + "')");
    }
    // Phase 4: a note sent puts the others at rest; our bend is read only while our note sounds.
    for (const std::uint8_t note : s.notes_out) {
        if (note != 0) s.bends.NoteSent();
    }
    std::vector<Bend> bends;
    const bool sounding = step.open && s.notes.sounding() != 0;
    const std::optional<Bend> now = sounding && read_bend ? read_bend() : std::nullopt;
    if (const auto b = s.bends.Frame(sounding && read_bend, now, now_ms)) {
        bends.push_back(*b);
        if (!b->rest() && !s.bend_said) {
            s.bend_said = true;
            s.lines.push_back("ocarina: bend first sent (bend " + std::to_string(b->pitch) + " depth " +
                              std::to_string(b->vibrato) + ")");
        }
    }
    if (step.closed_now) s.bend_said = false;
    g_open.store(step.open, std::memory_order_relaxed);
    return FrameOut{std::exchange(s.sends, {}), std::exchange(s.notes_out, {}), std::move(bends),
                    std::exchange(s.lines, {})};
}

void ResetSender() {
    auto& s = TheSender();
    std::lock_guard lock(s.m);
    s.rule = SessionRule{};
    s.tracker = SongTracker{};
    s.notes = NoteSender{};
    s.bends.Clear();
    s.bend_said = false;
    s.notes_out.clear();
    s.unseen_said = false;
    s.command.clear();
    s.said.clear();
    s.sends.clear();
    s.lines.clear();
    g_open.store(false, std::memory_order_relaxed);
    g_own_user.store(0, std::memory_order_relaxed);
}

} // namespace CoopOcarinaSound

#ifdef LICHII_COOP

#include <chrono>

#include "common/logging.h"
#include "coop/host/session.hpp"
#include "coop/net/client.hpp"
#include "coop/protocol/messages.hpp"
#include "core/core.h"
#ifdef COOP_HOOKSHOT
#include "coop_runtime.h"
#else
#include "hid_core/frontend/emulated_controller.h"
#include "hid_core/hid_core.h"
#include "hid_core/hid_types.h"
#endif

namespace CoopOcarinaSound {

namespace {

std::uint64_t Buttons(Core::System& system) {
#ifdef COOP_HOOKSHOT
    // Hookshot: the word its nn::hid gave the game (our patch's
    // HosCoopApi::pad_buttons), the same bits as the emulated pad's.
    (void)system;
    std::uint64_t buttons = 0;
    return CoopRuntime::PadButtons(buttons) ? buttons : 0;
#else
    auto& hid = system.HIDCore();
    for (const auto id : {Core::HID::NpadIdType::Player1, Core::HID::NpadIdType::Handheld}) {
        auto* c = hid.GetEmulatedController(id);
        if (c != nullptr && c->IsConnected()) {
            return static_cast<std::uint64_t>(c->GetNpadButtons().raw);
        }
    }
    return 0;
#endif
}

} // namespace

std::uint64_t OwnPadButtons(Core::System& system) {
    return Buttons(system);
}

void Frame(Core::System& system, const std::optional<std::string>& command,
           coop::host::Session* session, const std::string& scene, bool blocked, coop::host::GameMemory* memory) {
    // design-ocarina-songs-heard: the songs' session (co-op idle = no session: closed, nothing read in the wrap).
    const auto now_ms = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                                       std::chrono::steady_clock::now().time_since_epoch())
                                                       .count());
    // Phase 4: our note's bend, read from our game only while that note sounds (Step asks).
    const std::function<std::optional<Bend>()> read_bend =
        memory != nullptr ? std::function<std::optional<Bend>()>([memory] { return ReadBend(*memory); })
                          : std::function<std::optional<Bend>()>();
    auto out = Step(command, scene, blocked || session == nullptr, now_ms, read_bend);
    for (const auto& line : out.lines) {
        LOG_INFO(Core, "coop: {}", line);
    }
    if (session != nullptr && !out.sends.empty()) {
        static std::uint8_t seq = 0;  // the present thread only
        session->with_client([&](coop::net::Client& c) {
            for (const auto& s : out.sends) {
                c.send(coop::protocol::OcarinaSound{coop::protocol::kPlayerSelf, s.id, s.what, seq++});
            }
        });
    }
    (void)system;  // phase 2: no pad bit is read for the notes
    if (session == nullptr) {
        return;
    }
    for (const std::uint8_t note : out.notes) {
        session->with_client([&](coop::net::Client& c) {
            c.send(coop::protocol::OcarinaNote{coop::protocol::kPlayerSelf, note});
        });
        LOG_INFO(Core, "coop: ocarina note {} ({}) sent", note, note != 0 ? AssetName(note) : std::string("ended"));
    }
    for (const Bend& b : out.bends) {
        session->with_client([&](coop::net::Client& c) {
            c.send(coop::protocol::OcarinaBend{coop::protocol::kPlayerSelf, b.pitch, b.vibrato});
        });
    }
}

} // namespace CoopOcarinaSound

#endif // LICHII_COOP
