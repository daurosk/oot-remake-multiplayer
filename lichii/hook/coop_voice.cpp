// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_voice.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>

namespace CoopVoice {

namespace {

std::optional<long> Number(const std::string& text) {
    if (text.empty()) {
        return std::nullopt;
    }
    char* end = nullptr;
    const long v = std::strtol(text.c_str(), &end, 0);  // decimal or 0x hex
    if (end == nullptr || *end != '\0') {
        return std::nullopt;
    }
    return v;
}

std::string Lower(std::string s) {
    for (auto& c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

} // namespace

Settings SettingsFrom(const std::function<std::string(const char*)>& env,
                      std::vector<std::string>& errors) {
    Settings s;
    if (const std::string mode = Lower(env("LICHII_COOP_VOICE")); !mode.empty()) {
        if (mode == "off" || mode == "0" || mode == "no" || mode == "false") {
            s.mode = coop::voice::Mode::off;
        } else if (mode == "ptt" || mode == "push" || mode == "push-to-talk" || mode == "1" || mode == "on" ||
                   mode == "yes" || mode == "true") {  // (old files' on: push to talk, as it meant; no live mic unasked)
            s.mode = coop::voice::Mode::push_to_talk;
        } else if (mode == "open" || mode == "open-mic") {  // what the menu writes when voice is turned on
            s.mode = coop::voice::Mode::open_mic;
        } else {
            errors.push_back("LICHII_COOP_VOICE '" + mode + "' is not off, ptt or open");
        }
    }
    if (const std::string key = env("LICHII_COOP_VOICE_KEY"); !key.empty()) {
        if (key.size() == 1 && std::isalnum(static_cast<unsigned char>(key[0]))) {
            s.key = static_cast<std::uint32_t>(std::toupper(static_cast<unsigned char>(key[0])));
        } else if (const auto v = Number(key); v && *v > 0 && *v < 256) {
            s.key = static_cast<std::uint32_t>(*v);
        } else {
            errors.push_back("LICHII_COOP_VOICE_KEY '" + key + "' is not a letter, a digit or a key code");
        }
    }
    if (const std::string volume = env("LICHII_COOP_VOICE_VOLUME"); !volume.empty()) {
        if (const auto v = Number(volume); v && *v >= 0 && *v <= 200) {
            s.volume = static_cast<float>(*v) / 100.0f;
        } else {
            errors.push_back("LICHII_COOP_VOICE_VOLUME '" + volume + "' is not 0 to 200");
        }
    }
    if (const std::string range = env("LICHII_COOP_VOICE_RANGE"); !range.empty()) {
        if (const auto v = Number(range); v && *v >= 5 && *v <= 100) {
            s.range_m = static_cast<float>(*v);
        } else {
            errors.push_back("LICHII_COOP_VOICE_RANGE '" + range + "' is not 5 to 100 (metres)");
        }
    }
    if (const std::string pad = env("LICHII_COOP_VOICE_PAD"); !pad.empty()) {
        if (const auto bit = PadButtonOf(pad)) {
            s.pad = *bit;
        } else {
            errors.push_back("LICHII_COOP_VOICE_PAD '" + pad + "' is not none or one pad button (A, B, X, Y, L, R, ZL, ZR, "
                             "PLUS, MINUS, L3, R3, DUP, DDOWN, DLEFT, DRIGHT)");
        }
    }
    s.mic = MicName(env("LICHII_COOP_VOICE_MIC"));
    if (const std::string aec = Lower(env("LICHII_COOP_VOICE_AEC")); !aec.empty()) {
        if (aec == "on" || aec == "1" || aec == "yes" || aec == "true") {
            s.echo_cancel = true;
        } else if (aec == "off" || aec == "0" || aec == "no" || aec == "false") {
            s.echo_cancel = false;
        } else {
            errors.push_back("LICHII_COOP_VOICE_AEC '" + aec + "' is not on or off");
        }
    }
    if (const std::string test = Lower(env("LICHII_COOP_VOICE_TEST")); !test.empty()) {
        if (test == "tone") {
            s.test = Test::tone;
        } else if (test == "log" || test == "1") {
            s.test = Test::log;
        } else if (test != "0" && test != "off") {
            errors.push_back("LICHII_COOP_VOICE_TEST '" + test + "' is not log or tone");
        }
    }
    return s;
}

std::string MicName(std::string_view name) {
    std::string s(name);
    for (char& c : s) {   // (one line of coop-options.ini: no line breaks in it)
        if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f) {
            c = ' ';
        }
    }
    if (s.size() > kMicNameBytes) {
        std::size_t at = kMicNameBytes;
        while (at > 0 && (static_cast<unsigned char>(s[at]) & 0xc0) == 0x80) {   // (not inside a character)
            --at;
        }
        s.resize(at);
    }
    const auto first = s.find_first_not_of(' ');
    if (first == std::string::npos) {
        return {};
    }
    return s.substr(first, s.find_last_not_of(' ') - first + 1);
}

std::string MicMissingNote(const std::string& chosen, const std::vector<std::string>& listed) {
    if (chosen.empty() || std::any_of(listed.begin(), listed.end(),
                                      [&](const std::string& n) { return MicName(n) == chosen; })) {
        return {};
    }
    return "Microphone " + chosen + " is not connected: the others hear nothing until it is back (or choose another "
           "in Settings).";
}

MicStatus MicStatusFrom(const MicFacts& f) {
    if (!f.backend) return MicStatus::no_voice;
    if (f.chosen_missing) return MicStatus::not_connected;
    if (f.default_mic && f.game_mic == 0) return MicStatus::game_off;
    if (f.start_failed) return MicStatus::not_started;
    if (f.silent && !f.heard) return MicStatus::silent;
    if (f.heard) return MicStatus::ok;
    return MicStatus::unknown;
}

std::string MicStatusWords(MicStatus s) {
    switch (s) {
    case MicStatus::no_voice: return "(no microphone here)";
    case MicStatus::not_connected: return "(not connected)";
    case MicStatus::game_off: return "(Off in Longshot)";
    case MicStatus::not_started: return "(did not start)";
    case MicStatus::silent: return "(only silence)";
    default: return {};
    }
}

std::string MicStatusNote(MicStatus s) {
    switch (s) {
    case MicStatus::no_voice:
        return "Voice chat: this game hands co-op no microphone (an older Longshot): the others hear nothing.";
    case MicStatus::not_connected:
        return "Voice chat: the chosen microphone is not connected: the others hear nothing until it is back.";
    case MicStatus::game_off:
        return "Voice chat: the others hear nothing: Longshot's Insert menu has the Microphone Off or its gain at 0 "
               "(Audio: Microphone). Turn it on there, or choose a microphone here.";
    case MicStatus::not_started:
        return "Voice chat: the microphone did not start: the others hear nothing.";
    case MicStatus::silent:
        return "Voice chat: your microphone gives only silence: check Windows' microphone privacy setting (desktop "
               "apps), that the device is not muted, Longshot's Insert menu (Audio: Microphone and its gain), or "
               "choose a microphone here.";
    default: return {};
    }
}

void SilenceWatch::open(std::uint64_t now_us) {
    quiet_from_us = now_us == 0 ? 1 : now_us;
    heard = false;   // (each opening asks again: a microphone muted since shows; `silent` stays until a level comes)
}

void SilenceWatch::close() { quiet_from_us = 0; }

void SilenceWatch::feed(const std::int16_t* pcm, int n, std::uint64_t now_us) {
    if (quiet_from_us == 0 || heard) return;   // (once heard in an opening: a noise-cancelling headset's own zeros
                                               // between words are not "only silence")
    for (int i = 0; i < n; ++i) {
        if (pcm[i] > kQuiet || pcm[i] < -kQuiet) {
            heard = true, silent = false;
            return;
        }
    }
    if (now_us >= quiet_from_us && now_us - quiet_from_us >= kSilentAfterUs) {
        silent = true, heard = false;
    }
}

const char* ModeName(coop::voice::Mode mode) {
    switch (mode) {
    case coop::voice::Mode::push_to_talk:
        return "ptt";
    case coop::voice::Mode::open_mic:
        return "open";
    default:
        return "off";
    }
}

Settings WithEnabled(Settings s, bool on) {
    if (!on) {
        s.mode = coop::voice::Mode::off;
    } else if (s.mode == coop::voice::Mode::off) {
        s.mode = coop::voice::Mode::open_mic;
    }
    return s;
}

std::string KeyName(std::uint32_t vk) {
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) {
        return std::string(1, static_cast<char>(vk));
    }
    return "the push-to-talk key";
}

namespace {
// Switch NpadButton bits (nn::hid; lichii/hook/coop_testinput.h Button has the same), by the name the ini takes.
struct PadName {
    const char* name;
    std::uint64_t bit;
};
constexpr PadName kPadNames[] = {
    {"A", 1ull << 0},      {"B", 1ull << 1},      {"X", 1ull << 2},      {"Y", 1ull << 3},
    {"L3", 1ull << 4},     {"R3", 1ull << 5},     {"L", 1ull << 6},      {"R", 1ull << 7},
    {"ZL", 1ull << 8},     {"ZR", 1ull << 9},     {"PLUS", 1ull << 10},  {"MINUS", 1ull << 11},
    {"DLEFT", 1ull << 12}, {"DUP", 1ull << 13},   {"DRIGHT", 1ull << 14}, {"DDOWN", 1ull << 15},
    {"LCLICK", 1ull << 4}, {"RCLICK", 1ull << 5}, {"LSTICK", 1ull << 4}, {"RSTICK", 1ull << 5},   // (the same two)
};
}  // namespace

std::optional<std::uint64_t> PadButtonOf(std::string_view name) {
    std::string n;
    for (const char c : name) {
        if (c != ' ' && c != '\t') {
            n.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
        }
    }
    if (n.empty() || n == "NONE" || n == "OFF" || n == "0") {
        return std::uint64_t{0};
    }
    for (const auto& p : kPadNames) {
        if (n == p.name) {
            return p.bit;
        }
    }
    return std::nullopt;
}

std::string PadButtonName(std::uint64_t bit) {
    for (const auto& p : kPadNames) {   // (the first of a bit's names: L3 before LCLICK)
        if (bit != 0 && p.bit == bit) {
            return p.name;
        }
    }
    return {};
}

bool PushToTalkHeld(const Settings& s, bool key_held, std::optional<std::uint64_t> pad_now) {
    if (s.mode != coop::voice::Mode::push_to_talk) {
        return false;
    }
    return key_held || (s.pad != 0 && pad_now.has_value() && (*pad_now & s.pad) == s.pad);
}

std::string TurnedOnTip(const Settings& s) {
    switch (s.mode) {
    case coop::voice::Mode::open_mic:
        return "Voice chat on: open mic (change to push to talk in Settings)";
    case coop::voice::Mode::push_to_talk:
        return "Voice chat on: hold " + KeyName(s.key) + (s.pad != 0 ? " or " + PadButtonName(s.pad) : std::string()) +
               " to talk (change to open mic in Settings)";
    default:
        return {};
    }
}

Settings ForLocalSeat(Settings s, int player) {
    if (player >= 2) {
        s.mode = coop::voice::Mode::off;
    }
    return s;
}

std::string OffAtStartLine(int local_seat) {
    if (local_seat >= 2) {
        return "coop: voice: off: local seat, game 1 has voice (player " + std::to_string(local_seat) +
               " of this PC's local co-op: the settings rows do not turn it on in this game)";
    }
    return "coop: voice: off (LICHII_COOP_VOICE=off or no line, the default: no microphone, nothing heard) until it is "
           "turned on in the co-op settings";
}

Icon IconFor(bool voice_on, bool muted, bool active, bool self) {
    if (!voice_on) {
        return Icon::none;
    }
    if (muted) {
        return Icon::muted;
    }
    if (active) {
        return Icon::talking;
    }
    return self ? Icon::idle : Icon::none;
}

coop::voice::Settings EngineSettings(const Settings& s, bool camera_known) {
    coop::voice::Settings e;
    e.gate.mode = s.mode;
    e.muted = s.muted;
    e.deafened = s.deafened || s.mode == coop::voice::Mode::off;  // off: nothing heard either
    e.volume = std::clamp(s.volume, 0.0f, 2.0f);
    e.spatial.range_m = std::clamp(s.range_m, 5.0f, 100.0f);
    e.spatial.fade_m = std::min(6.0f, e.spatial.range_m / 3.0f);
    e.spatial.pan = camera_known;
    e.echo_cancel = s.echo_cancel;
    return e;
}

bool MicWanted(const Settings& s, bool can_send, bool key_held, bool talking, bool host_muted) {
    if (!can_send || s.muted || host_muted) {
        return false;
    }
    switch (s.mode) {
    case coop::voice::Mode::open_mic:
        return true;
    case coop::voice::Mode::push_to_talk:
        return key_held || talking;
    default:
        return false;
    }
}

coop::voice::Vec3 MouthOf(const std::array<float, 3>& feet, float head) {
    const float up = head > 0.3f ? head * 0.9f : 1.2f;
    return {feet[0], feet[1] + up, feet[2]};
}

void ToneSource::start(std::uint64_t now_us) {
    start_us_ = now_us;
    produced_ = 0;
}

int ToneSource::read(std::int16_t* out, int max, std::uint64_t now_us) {
    if (out == nullptr || max <= 0 || now_us < start_us_) {
        return 0;
    }
    const std::uint64_t total = (now_us - start_us_) * kRate / 1'000'000;
    std::uint64_t due = total > produced_ ? total - produced_ : 0;
    if (due > kMaxBehind) {  // the game stood still: do not play the gap late
        produced_ += due - kMaxBehind;
        due = kMaxBehind;
    }
    const int n = static_cast<int>(std::min<std::uint64_t>(due, static_cast<std::uint64_t>(max)));
    constexpr double kTurn = 2.0 * 3.14159265358979323846;
    constexpr double kStep = kTurn * kToneHz / kRate;
    for (int i = 0; i < n; ++i) {
        out[i] = static_cast<std::int16_t>(kToneLevel * std::sin(phase_));
        phase_ += kStep;
        if (phase_ > kTurn) {
            phase_ -= kTurn;
        }
    }
    produced_ += static_cast<std::uint64_t>(n);
    return n;
}

bool ToneSource::KeyHeld(std::uint64_t now_us) { return (now_us / kSpurtUs) % 2 == 0; }

void UseTestTone(Backend& backend, std::function<std::uint64_t()> clock_us) {
    auto tone = std::make_shared<ToneSource>();
    backend.mic_start = [tone, clock_us] {
        tone->start(clock_us());
        return true;
    };
    backend.mic_read = [tone, clock_us](std::int16_t* out, int max) { return tone->read(out, max, clock_us()); };
    backend.mic_stop = [] {};
    backend.key_down = [clock_us](std::uint32_t) { return ToneSource::KeyHeld(clock_us()); };
}

std::string HeardLine(std::uint8_t player, bool heard, std::optional<float> distance_m, float range_m) {
    char text[96];
    const unsigned p = player;
    if (heard) {
        std::snprintf(text, sizeof text, "P%u heard at %.1f m", p, static_cast<double>(distance_m.value_or(0.0f)));
    } else if (!distance_m) {
        std::snprintf(text, sizeof text, "P%u not heard (not shown here)", p);
    } else if (*distance_m >= range_m) {
        std::snprintf(text, sizeof text, "P%u not heard (out of range: %.1f m, range %.0f m)", p,
                      static_cast<double>(*distance_m), static_cast<double>(range_m));
    } else {
        std::snprintf(text, sizeof text, "P%u not heard (quiet, %.1f m)", p, static_cast<double>(*distance_m));
    }
    return text;
}

std::string EchoLine(std::uint64_t heard, std::uint64_t sent, std::uint64_t opens) {
    char text[112];
    std::snprintf(text, sizeof text, "heard %llu frames, sent %llu of them (%llu opens)",
                  static_cast<unsigned long long>(heard), static_cast<unsigned long long>(sent),
                  static_cast<unsigned long long>(opens));
    return text;
}

std::string EchoCancelLine(double cancel_db, std::uint64_t relocks, std::uint32_t us_max, double drift_ppm) {
    char text[128];
    std::snprintf(text, sizeof text, ", cancel %.1f dB avg, %llu relocks, %u us/frame max, drift %.0f ppm", cancel_db,
                  static_cast<unsigned long long>(relocks), static_cast<unsigned>(us_max), drift_ppm);
    return text;
}

std::string EchoLockLine(int delay_ms) { return "locked delay=" + std::to_string(delay_ms) + " ms"; }

std::string EchoSearchLine(coop::voice::EchoBreak why) {
    return std::string("searching (") + coop::voice::EchoBreakName(why) + ")";
}

} // namespace CoopVoice

#ifdef LICHII_COOP

#include <atomic>
#include <chrono>
#include <mutex>
#include <span>
#include <utility>

#include "common/logging.h"
#include "coop/host/session.hpp"
#include "coop/net/client.hpp"
#include "coop/overlay/overlay.hpp"
#include "coop/protocol/messages/player.hpp"
#include "coop/voice/spatial.hpp"
#include "coop_camera.h"
#include "coop_enemy_forms.h"  // design-form-buttons-0143 R5b: the forms button and switch
#include "coop_pad_claims.h"

namespace CoopVoice {

namespace {

constexpr std::size_t kMaxSpeakers = coop::voice::kMaxSpeakers;

std::mutex g_mutex;  // g_backend, g_settings, the mic state
Backend g_backend;
std::atomic<coop::voice::Engine*> g_engine{nullptr};  // made once, never freed (the mixer may be in it)
Settings g_settings;
bool g_settings_read = false;
bool g_camera_known = false;
bool g_mic_on = false;
std::atomic<bool> g_mic_open{false};   // g_mic_on for any thread (MicOpen: our own HUD line's "mic on")
std::atomic<bool> g_host_muted{false};   // the host muted our voice (SetHostMuted)
bool g_tip_given = false;   // the turned-on tip: once a run
bool g_pad_said = false;    // LICHII_COOP_VOICE_PAD with no pad word from the game: said once
bool g_pad_forms_said = false;  // LICHII_COOP_VOICE_PAD is the forms button (design-form-buttons-0143 R5b): said once
int g_local_seat = 0;       // SetLocalSeat: 2 to 9, this PC's local co-op player whose voice is off for the run
std::string g_notice;       // for the chat (TakeNotice)
std::string g_mic_notice;   // the chosen microphone not connected at the start (TakeNotice, after g_notice)
bool g_mic_checked = false; // (whether it is there: looked once, when voice is first on with one chosen)
std::atomic<std::uint64_t> g_mic_said{0};
std::atomic<bool> g_mic_opened{false};
std::atomic<int> g_render_channels{0};   // the final mix's speakers (Render), for the device line
bool g_talk_logged = false;              // the gate as last logged (talk on / off), under g_mutex
int g_talk_lines = 0;                    // talk on / off lines this run (at most kTalkLines: open mic talks all run)
constexpr int kTalkLines = 200;
SilenceWatch g_watch;            // (row 229) the open microphone's level, under g_mutex
bool g_start_failed = false;     // mic_start said no (since the last start that worked)
bool g_chosen_missing = false;   // the chosen microphone not listed when last looked
std::atomic<int> g_game_mic{-1}; // SetGameMic
std::uint32_t g_status_said = 0; // the statuses already noted in the chat (a bit each)
// The echo count's summary when the microphone closes (design-voice-echo-cancel-0143 phase 0):
// the counts as last said, and the lines this run (at most kEchoLines). The game thread only.
coop::voice::Engine::Stats g_echo_said;
int g_echo_lines = 0;
coop::voice::Engine::Stats g_echo_events;   // the echo cancel's counts as last logged (LogEchoEvents)
int g_echo_event_lines = 0;
constexpr int kEchoLines = 20;

std::uint64_t SteadyUs() {
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch())
            .count());
}

// LICHII_COOP_VOICE_TEST (the game thread only): who is heard here, said
// when it changes, and the engine's counts every 2 s while they move, so a
// two-game test run can be read from the logs alone.
struct TestLog {
    std::array<bool, kMaxSpeakers + 1> heard{};
    std::uint64_t counts_at_us = 0;
    coop::voice::Engine::Stats counts;
};
TestLog g_test_log;

std::string EnvOf(const char* name) {
    const char* v = std::getenv(name);
    return v != nullptr ? std::string(v) : std::string();
}

void ReadSettingsOnce() {  // under g_mutex
    if (g_settings_read) {
        return;
    }
    g_settings_read = true;
    std::vector<std::string> errors;
    g_settings = SettingsFrom(EnvOf, errors);
    for (const auto& e : errors) {
        LOG_WARNING(Core, "coop: voice: {}", e);
    }
}

void TipOnce() {  // under g_mutex: voice is on now
    if (!g_tip_given && g_settings.mode != coop::voice::Mode::off && g_backend.codecs.encoder) {
        g_tip_given = true;
        g_notice = TurnedOnTip(g_settings);
    }
}

// g_backend is set once, before g_engine (SetBackend): once the engine is
// there, its clock may be read without the lock.
std::uint64_t Now() {
    return g_engine.load() != nullptr && g_backend.now_us ? g_backend.now_us() : 0;
}

// With the microphone's close: what the gate sent while the others' voices
// played here, since the last summary (none when nothing was heard), and
// what the echo cancel took off when it ran.
void LogEchoSummary(coop::voice::Engine& e) {
    const auto s = e.stats();
    const std::uint64_t heard = s.echo_frames - g_echo_said.echo_frames;
    const std::uint64_t sent = s.echo_sent - g_echo_said.echo_sent;
    const std::uint64_t opens = s.echo_opens - g_echo_said.echo_opens;
    const std::uint64_t cancelled = s.echo_cancel_frames - g_echo_said.echo_cancel_frames;
    const double cancel_db = cancelled > 0 ? (s.echo_cancel_db_sum - g_echo_said.echo_cancel_db_sum) /
                                                 static_cast<double>(cancelled)
                                           : 0.0;
    const std::uint64_t relocks = s.echo_drops - g_echo_said.echo_drops;
    const bool ran = cancelled > 0 || s.echo_locks != g_echo_said.echo_locks;
    g_echo_said = s;
    if (heard == 0 || g_echo_lines >= kEchoLines) {
        return;
    }
    ++g_echo_lines;
    LOG_INFO(Core, "coop: voice: echo: {}{}", EchoLine(heard, sent, opens),
             ran ? EchoCancelLine(cancel_db, relocks, s.echo_us_max, s.echo_drift_ppm) : std::string());
}

// The echo cancel's locks and falls back to searching, as they happen (the
// game thread, after capture), at most kEchoLines a run.
void LogEchoEvents(coop::voice::Engine& e) {
    const auto s = e.stats();
    if (s.echo_locks == g_echo_events.echo_locks && s.echo_drops == g_echo_events.echo_drops) {
        return;
    }
    if (g_echo_event_lines < kEchoLines && s.echo_drops != g_echo_events.echo_drops) {
        ++g_echo_event_lines;
        LOG_INFO(Core, "coop: voice: echo: {}", EchoSearchLine(s.echo_last_drop));
    }
    if (g_echo_event_lines < kEchoLines && s.echo_locks != g_echo_events.echo_locks && s.echo_locked) {
        ++g_echo_event_lines;
        LOG_INFO(Core, "coop: voice: echo: {}", EchoLockLine(s.echo_delay_ms));
    }
    g_echo_events = s;
}

void LogTest(coop::voice::Engine& e, const std::array<std::optional<float>, kMaxSpeakers + 1>& distance,
             float range_m, const char* mode) {
    const std::uint64_t now = Now();
    for (std::uint8_t p = 1; p <= kMaxSpeakers; ++p) {
        const bool heard = e.speaking(p, now);
        if (heard != g_test_log.heard[p]) {
            g_test_log.heard[p] = heard;
            LOG_INFO(Core, "coop: voice: test: {}", HeardLine(p, heard, distance[p], range_m));
        }
    }
    const std::uint64_t steady = SteadyUs();
    if (steady - g_test_log.counts_at_us < 2'000'000) {
        return;
    }
    g_test_log.counts_at_us = steady;
    const auto s = e.stats();
    if (s.sent != g_test_log.counts.sent || s.received != g_test_log.counts.received ||
        s.unplaced != g_test_log.counts.unplaced) {
        LOG_INFO(Core, "coop: voice: test: {}: sent {} received {} decoded {} concealed {} unplaced {}", mode,
                 s.sent, s.received, s.decoded, s.concealed, s.unplaced);
    }
    if (s.echo_frames != g_test_log.counts.echo_frames) {
        LOG_INFO(Core, "coop: voice: test: echo: {}{}", EchoLine(s.echo_frames, s.echo_sent, s.echo_opens),
                 s.echo_locks > 0 ? EchoCancelLine(s.echo_cancel_frames > 0 ? s.echo_cancel_db_sum /
                                                                              static_cast<double>(s.echo_cancel_frames)
                                                                        : 0.0,
                                                   s.echo_drops, s.echo_us_max, s.echo_drift_ppm)
                                  : std::string());
    }
    g_test_log.counts = s;
}

} // namespace

void SetBackend(Backend backend) {
    std::lock_guard lock(g_mutex);
    ReadSettingsOnce();
    if (g_engine.load() != nullptr) {
        LOG_WARNING(Core, "coop: voice: a second backend ignored");
        return;
    }
    g_backend = std::move(backend);
    if (g_settings.test == Test::tone) {
        UseTestTone(g_backend, SteadyUs);
        LOG_INFO(Core, "coop: voice: test: a tone instead of the microphone, 2 s on and 2 s off "
                       "(LICHII_COOP_VOICE_TEST=tone); the microphone is never opened");
    }
    g_engine.store(new coop::voice::Engine(g_backend.codecs, EngineSettings(g_settings, false)));
    if (!g_settings.mic.empty() && g_backend.mic_choose) {   // (opens nothing: the stream is not started)
        g_backend.mic_choose(g_settings.mic);
    } else if (!g_settings.mic.empty()) {
        LOG_WARNING(Core, "coop: voice: LICHII_COOP_VOICE_MIC needs a newer game (patch 0009); the Insert menu's "
                          "microphone is used");
    }
    if (g_settings.mode == coop::voice::Mode::off) {
        LOG_INFO(Core, "{}", OffAtStartLine(g_local_seat));   // (a seat: SetLocalSeat ran first, coop_voice_hookshot.cpp)
    } else {
        LOG_INFO(Core, "coop: voice: on ({}, key {:#x}{}, range {} m, volume {}%)", ModeName(g_settings.mode),
                 g_settings.key, g_settings.pad != 0 ? ", pad " + PadButtonName(g_settings.pad) : std::string(),
                 g_settings.range_m, static_cast<int>(g_settings.volume * 100.0f));
        // (the tip waits for a session: Frame, the first time we can send; on by default, a solo game never says it)
    }
}

bool Available() { return g_engine.load() != nullptr; }

Settings Get() {
    std::lock_guard lock(g_mutex);
    ReadSettingsOnce();
    return g_settings;
}

namespace {

// Under g_mutex, after ReadSettingsOnce.
void SetLocked(const Settings& settings) {
    Settings next = ForLocalSeat(settings, g_local_seat);   // (a local seat's settings rows write the kit's file only)
    next.test = g_settings.test;  // the test switch is the start's, never the menu's
    next.echo_cancel = g_settings.echo_cancel;  // (as the echo cancel's: LICHII_COOP_VOICE_AEC)
    if (next == g_settings) {
        return;
    }
    const bool mode_changed = next.mode != g_settings.mode;
    const bool mic_changed = next.mic != g_settings.mic;
    g_settings = next;
    if (mic_changed && g_backend.mic_choose) {
        g_backend.mic_choose(g_settings.mic);
        if (auto* e = g_engine.load()) {
            e->mic_restarted();   // (the echo cancel looks for the new microphone's delay)
        }
        g_mic_checked = true;   // (chosen in the menu, which shows whether it is there)
        g_chosen_missing = false;   // (the row says "(not connected)" itself)
        g_start_failed = false, g_watch.silent = false;   // (another microphone: asked again at its opening)
        LOG_INFO(Core, "coop: voice: microphone now {}",
                 g_settings.mic.empty() ? std::string("the game's (the Insert menu's)") : g_settings.mic);
    }
    if (auto* e = g_engine.load()) {
        e->configure(EngineSettings(g_settings, g_camera_known));
    }
    if (mode_changed) {
        LOG_INFO(Core, "coop: voice: now {}", ModeName(g_settings.mode));
        TipOnce();
    }
}

} // namespace

void Set(const Settings& settings) {
    std::lock_guard lock(g_mutex);
    ReadSettingsOnce();
    SetLocked(settings);
}

bool Enabled() { return Get().mode != coop::voice::Mode::off; }

void SetEnabled(bool on) {
    std::lock_guard lock(g_mutex);   // one step: a Set from another thread cannot slip in between
    ReadSettingsOnce();
    SetLocked(WithEnabled(g_settings, on));
}

void SetMode(coop::voice::Mode mode) {
    std::lock_guard lock(g_mutex);
    ReadSettingsOnce();
    Settings next = g_settings;
    next.mode = mode;
    SetLocked(next);
}

void SetLocalSeat(int player) {
    std::lock_guard lock(g_mutex);
    ReadSettingsOnce();
    if (player < 2 || g_local_seat >= 2) {
        return;
    }
    g_local_seat = player;
    const Settings next = ForLocalSeat(g_settings, player);
    if (next != g_settings) {
        g_settings = next;
        if (auto* e = g_engine.load()) {
            e->configure(EngineSettings(g_settings, g_camera_known));
        }
    }
    LOG_INFO(Core, "coop: voice: off in this game: player {} of this PC's local co-op (game 1 has the microphone and "
                   "plays the voices, so nobody is heard twice)", player);
}

void SetMicrophone(const std::string& name) {
    std::lock_guard lock(g_mutex);
    ReadSettingsOnce();
    Settings next = g_settings;
    next.mic = MicName(name);
    SetLocked(next);
}

void SetHostMuted(bool muted) { g_host_muted.store(muted); }

std::string TakeNotice() {
    std::lock_guard lock(g_mutex);
    return std::exchange(!g_notice.empty() ? g_notice : g_mic_notice, {});
}

namespace {

MicStatus StatusLocked() {   // under g_mutex
    MicFacts f;
    f.backend = g_engine.load() != nullptr;
    f.chosen_missing = g_chosen_missing && !g_settings.mic.empty();
    f.game_mic = g_game_mic.load();
    f.default_mic = g_settings.mic.empty();
    f.start_failed = g_start_failed;
    f.silent = g_watch.silent;
    f.heard = g_watch.heard;
    return MicStatusFrom(f);
}

// Each status that reaches nobody, once a run in the chat and the log, while voice is on (the game thread).
void NoteStatus() {
    std::lock_guard lock(g_mutex);
    if (g_settings.mode == coop::voice::Mode::off || g_settings.test == Test::tone) {
        return;
    }
    const MicStatus s = StatusLocked();
    const std::uint32_t bit = 1u << static_cast<unsigned>(s);
    std::string note = MicStatusNote(s);
    if (note.empty() || (g_status_said & bit) != 0 || !g_mic_notice.empty()) {
        return;
    }
    g_status_said |= bit;
    LOG_WARNING(Core, "coop: voice: microphone {}: the others hear nothing", MicStatusWords(s));
    g_mic_notice = std::move(note);
}

} // namespace

void SetGameMic(int state) {
    const int was = g_game_mic.exchange(state);
    if (was != state) {
        LOG_INFO(Core, "coop: voice: Longshot's Insert-menu microphone {}",
                 state < 0 ? "not known" : state == 0 ? "Off (or its gain 0)" : "on");
    }
}

MicStatus Status() {
    std::lock_guard lock(g_mutex);
    ReadSettingsOnce();
    return StatusLocked();
}

std::optional<std::vector<std::string>> Microphones() {
    {
        std::lock_guard lock(g_mutex);
        if (g_engine.load() == nullptr || !g_backend.mic_list || !g_backend.mic_choose) {
            return std::nullopt;
        }
    }
    std::vector<std::string> out;   // (g_backend is set once, before g_engine: listed without the lock)
    for (const std::string& n : g_backend.mic_list()) {
        if (std::string m = MicName(n); !m.empty()) {
            out.push_back(std::move(m));
        }
    }
    return out;
}

void OnEvent(const coop::net::Event& event) {
    auto* e = g_engine.load();
    if (e == nullptr) {
        return;
    }
    if (event.kind == coop::net::EventKind::message) {
        if (const auto* v = std::get_if<coop::protocol::VoiceFrame>(&event.message)) {
            e->receive(*v, Now());
        }
    } else if (event.kind == coop::net::EventKind::player_left) {
        e->forget(event.player);
    }
}

void Frame(const std::optional<std::array<float, 3>>& our_feet,
           const std::vector<coop::overlay::Shown>& others, const std::vector<std::uint8_t>& hidden,
           coop::host::Session* session) {
    auto* e = g_engine.load();
    if (e == nullptr) {
        return;
    }
    // Who we hear and from where: presence's place of each Link heard (voice_heard: the scene alone).
    std::array<bool, kMaxSpeakers + 1> placed{};
    std::array<std::optional<float>, kMaxSpeakers + 1> distance{};  // ours to each, for the test log
    if (our_feet) {
        for (const auto& s : others) {
            if (s.number == 0 || s.number > kMaxSpeakers || s.fade <= 0.0f || !s.scene ||
                std::find(hidden.begin(), hidden.end(), s.number) != hidden.end()) {
                continue;
            }
            const auto mouth = MouthOf(s.position, s.head);
            e->set_speaker(s.number, mouth);
            placed[s.number] = true;
            const auto ears = MouthOf(*our_feet, 0.0f);
            distance[s.number] = std::hypot(mouth[0] - ears[0], mouth[1] - ears[1], mouth[2] - ears[2]);
        }
    }
    for (std::uint8_t p = 1; p <= kMaxSpeakers; ++p) {
        if (!placed[p]) {
            e->set_speaker(p, std::nullopt);
        }
    }
    // The listener: at our Link's head, facing as the camera does.
    const auto camera = CoopCamera::Latest();
    std::optional<coop::voice::Listener> view;
    if (camera && std::chrono::steady_clock::now() - camera->at < std::chrono::milliseconds(500)) {
        view = coop::voice::listener_from_clip(camera->clip_from_world);
    }
    if (our_feet) {
        coop::voice::Listener l = view.value_or(coop::voice::Listener{});
        l.position = MouthOf(*our_feet, 0.0f);
        e->set_listener(l);
    }
    // Our microphone, sent while connected and in the game.
    std::vector<coop::protocol::VoiceFrame> out;
    Settings now_set;
    bool check_mic = false;
    {
        std::lock_guard lock(g_mutex);
        ReadSettingsOnce();
        now_set = g_settings;
        // (the chosen microphone there? Looked once, when voice is first on with one: listing opens none)
        check_mic = !g_mic_checked && g_settings.mode != coop::voice::Mode::off && !g_settings.mic.empty() &&
                    g_backend.mic_list;
        g_mic_checked = g_mic_checked || check_mic;
        if (view.has_value() != g_camera_known) {
            g_camera_known = view.has_value();
            e->configure(EngineSettings(g_settings, g_camera_known));
        }
        const bool can_send = session != nullptr && our_feet.has_value() && g_backend.mic_start &&
                              g_backend.mic_read;
        if (can_send) {
            TipOnce();   // in a session, voice on: the chat says once that the microphone is on and how to change it
        }
        const bool ptt = g_settings.mode == coop::voice::Mode::push_to_talk;
        const bool key_held = ptt && g_backend.key_down && g_backend.key_down(g_settings.key);
        // (design-voice-linux P3: LICHII_COOP_VOICE_PAD, read only in push to talk with a session to send on)
        std::optional<std::uint64_t> pad_now;
        // design-form-buttons-0143 R5b (coop_pad_claims.h VoicePadBit): the pad button is never the forms button
        // while the forms are on: push to talk is the key only then (one line).
        Settings ptt_set = g_settings;
        ptt_set.pad = CoopPadClaims::VoicePadBit(
            g_settings.pad, CoopEnemyForms::OpenerBit(CoopEnemyForms::OpenerNow()),
            CoopEnemyForms::SwitchOn(std::getenv("LICHII_COOP_ENEMY_FORMS"), CoopEnemyForms::TabSwitch()));
        if (ptt && g_settings.pad != 0 && ptt_set.pad == 0 && !g_pad_forms_said) {
            g_pad_forms_said = true;
            LOG_WARNING(Core, "coop: voice: LICHII_COOP_VOICE_PAD {} is the forms button: push to talk on the key only",
                        PadButtonName(g_settings.pad));
        }
        if (ptt && can_send && ptt_set.pad != 0) {
            pad_now = g_backend.pad_buttons ? g_backend.pad_buttons() : std::nullopt;
            if (!pad_now && !g_pad_said) {
                g_pad_said = true;
                LOG_WARNING(Core, "coop: voice: LICHII_COOP_VOICE_PAD {} needs a game that hands the module its pad "
                                  "buttons; push to talk is the key only", PadButtonName(g_settings.pad));
            }
        }
        const bool key = PushToTalkHeld(ptt_set, key_held, pad_now);
        const bool want = MicWanted(g_settings, can_send, key, e->talking(), g_host_muted.load());
        if (want && !g_mic_on) {
            g_mic_on = g_backend.mic_start();
            g_mic_open.store(g_mic_on);
            g_start_failed = !g_mic_on;
            if (g_mic_on) {
                g_watch.open(Now());
                e->mic_restarted();   // (a new stream: the echo cancel anchors and looks for the delay anew)
            }
            if (!g_mic_on && g_mic_said.exchange(1) == 0) {
                LOG_WARNING(Core, "coop: voice: the microphone did not start; the others hear nothing");
            } else if (g_mic_on && g_settings.test != Test::tone && g_mic_opened.exchange(true) == false) {
                LOG_INFO(Core, "coop: voice: microphone opened ({}); closed again when not talking",
                         g_settings.mode == coop::voice::Mode::open_mic ? "open mic" : "push to talk held");
                // (design-voice-linux probe: which microphone, into which mix; the same line on every platform)
                LOG_INFO(Core, "coop: voice: device in={} out=game-mix({}ch) rate=48000",
                         g_settings.mic.empty() ? std::string("Default") : g_settings.mic, g_render_channels.load());
            }
        } else if (!want && g_mic_on) {
            // Close the spurt if we were talking, then let the microphone go.
            e->stop_talking(out);
            if (g_backend.mic_stop) {
                g_backend.mic_stop();
            }
            g_mic_on = false;
            g_mic_open.store(false);
            g_watch.close();
            LogEchoSummary(*e);
        }
        if (g_mic_on) {
            std::array<std::int16_t, 4800> buffer{};
            g_watch.feed(nullptr, 0, Now());   // (no samples at all for its time: silence too)
            for (int round = 0; round < 4; ++round) {  // at most 400 ms a frame
                const int n = g_backend.mic_read(buffer.data(), static_cast<int>(buffer.size()));
                if (n <= 0) {
                    break;
                }
                if (g_settings.test != Test::tone) {
                    g_watch.feed(buffer.data(), n, Now());
                }
                e->capture(std::span<const std::int16_t>(buffer.data(), static_cast<std::size_t>(n)), key,
                           out);
                if (n < static_cast<int>(buffer.size())) {
                    break;
                }
            }
        }
        LogEchoEvents(*e);
        // (design-voice-linux probe) each change of our talking gate, the first kTalkLines of a run
        if (const bool talking = e->talking(); talking != g_talk_logged && g_talk_lines < kTalkLines) {
            g_talk_logged = talking;
            LOG_INFO(Core, "coop: voice: talk {}{}", talking ? "on" : "off",
                     ++g_talk_lines == kTalkLines ? " (no more talk lines this run)" : "");
        }
    }
    if (check_mic) {   // (outside the lock: the system's list may take a moment)
        if (std::string note = MicMissingNote(now_set.mic, g_backend.mic_list()); !note.empty()) {
            LOG_WARNING(Core, "coop: voice: microphone {} is not connected; silence until it is back", now_set.mic);
            std::lock_guard lock(g_mutex);
            g_mic_notice = std::move(note);
            g_chosen_missing = true;
            g_status_said |= 1u << static_cast<unsigned>(MicStatus::not_connected);   // (that note said it)
        }
    }
    NoteStatus();
    if (!out.empty() && session != nullptr) {
        session->with_client([&](coop::net::Client& c) {
            for (const auto& v : out) {
                c.send(v);
            }
        });
    }
    if (now_set.test != Test::none) {
        LogTest(*e, distance, std::clamp(now_set.range_m, 5.0f, 100.0f), ModeName(now_set.mode));
    }
}

void Render(float* const* out, int channels, int frames) {
    auto* e = g_engine.load();
    if (e == nullptr) {
        return;
    }
    g_render_channels.store(channels, std::memory_order_relaxed);
    e->render(out, channels, frames, Now());
}

bool Speaking(std::uint8_t player) {
    auto* e = g_engine.load();
    return e != nullptr && e->speaking(player, Now());
}

bool Talking() {
    auto* e = g_engine.load();
    return e != nullptr && e->talking();
}

bool MicOpen() { return g_mic_open.load(); }

} // namespace CoopVoice

#endif // LICHII_COOP
