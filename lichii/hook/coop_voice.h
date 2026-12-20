// SPDX-License-Identifier: GPL-3.0-or-later
//
// Proximity voice chat in the game (docs/voice.md). The voice itself is
// coop/voice (game-free); this ties it to the hook: our microphone out as
// VOICE_FRAME, the others' frames in, each voice placed at that player's
// Link as presence shows it, heard from the game's camera. The microphone,
// Opus and the game's mixer come from a Backend the host game hands in
// (Hookshot's module: hookshot/src/coop_voice_hookshot.cpp). Without one
// (the emulator) voice is off and nothing here does anything.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "coop/voice/engine.hpp"

namespace coop::host {
class Session;
}
namespace coop::net {
struct Event;
}
namespace coop::overlay {
struct Shown;
}

namespace CoopVoice {

struct Backend {
    std::function<bool()> mic_start;
    std::function<int(std::int16_t* out, int max)> mic_read;
    std::function<void()> mic_stop;
    coop::voice::CodecFactory codecs;
    std::function<std::uint64_t()> now_us;          // the mixer's clock
    std::function<bool(std::uint32_t vk)> key_down;  // a key held in the game's window
    // Player 1's pad buttons as the game gets them now (Switch NpadButton bits; Hookshot: HosCoopApi::pad_buttons);
    // nullopt (or empty) when this game hands the module none: LICHII_COOP_VOICE_PAD is then not read (key only).
    std::function<std::optional<std::uint64_t>()> pad_buttons;
    // The voice's own microphone (a game whose patch 0009 has them; empty
    // when not): the microphones there now by their names (none opened),
    // and the one the voice records from ("": the game's, Longshot's Insert
    // menu's). Choosing opens nothing; an open one moves to it at once.
    std::function<std::vector<std::string>()> mic_list;
    std::function<void(const std::string& name)> mic_choose;
};

// LICHII_COOP_VOICE_TEST, for test runs with nobody at the microphone
// (docs/voice.md, "Testing"): `log` says in the log who is heard here, `tone`
// also sends a tone instead of the microphone.
enum class Test : std::uint8_t { none, log, tone };

// What the player chooses: LICHII_COOP_VOICE* at start (coop-options.ini),
// then the game's own co-op settings (Set, SetEnabled).
struct Settings {
    // Off by default (row 401, OWNER 2026-12-02 "mic should stay off for default"; it was open mic since
    // defaults-sweep-0121): no microphone and nobody heard until the player turns it on (the co-op settings' On row
    // writes LICHII_COOP_VOICE=open, Voice mode ptt). On, the microphone opens only in a co-op session (coop_voice.cpp
    // Frame: can_send needs the session), never solo or co-op idle; the host's mute still holds.
    coop::voice::Mode mode = coop::voice::Mode::off;
    std::uint32_t key = 0x56;   // push to talk: a Windows virtual-key code ('V')
    std::uint64_t pad = 0;      // push to talk on a pad button too (LICHII_COOP_VOICE_PAD; NpadButton bit): 0 none, the default
    float volume = 1.0f;        // the others' voices, 0 to 2
    float range_m = 30.0f;      // heard up to here (the server sends a little further)
    bool muted = false;         // our microphone
    bool deafened = false;      // the others' voices
    std::string mic;            // the microphone by its name ("": the game's, Longshot's Insert menu's)
    Test test = Test::none;     // the start's only: Set keeps it
    // Open mic's echo cancel (design-voice-echo-cancel-0143): on, the default; LICHII_COOP_VOICE_AEC=off turns it off
    // (troubleshooting, or an A/B check). The start's only, as test: Set keeps it.
    bool echo_cancel = true;
    bool operator==(const Settings&) const = default;
};

// LICHII_COOP_VOICE (off, the default; open: open mic, what the menu writes
// when voice is turned on; ptt, or an older file's on, 1, yes: push to talk), LICHII_COOP_VOICE_KEY (a virtual-key code, decimal or 0x hex, or one
// letter or digit), LICHII_COOP_VOICE_VOLUME (0 to 200, percent),
// LICHII_COOP_VOICE_RANGE (metres, 5 to 100), LICHII_COOP_VOICE_MIC (a
// microphone's name, MicName), LICHII_COOP_VOICE_PAD (none, the default, or one pad button: PadButtonOf),
// LICHII_COOP_VOICE_TEST (log, tone), LICHII_COOP_VOICE_AEC (on, the default, or off). `env` gives a variable's
// value, empty when unset. Anything it
// cannot read stays at the default and is named in `errors`.
Settings SettingsFrom(const std::function<std::string(const char*)>& env,
                      std::vector<std::string>& errors);
// The engine's settings for these. Off also plays nobody's voice.
coop::voice::Settings EngineSettings(const Settings& s, bool camera_known);
// The mode as LICHII_COOP_VOICE takes it: "off", "ptt" or "open" (what a
// settings screen writes to coop-options.ini).
const char* ModeName(coop::voice::Mode mode);
// The settings screen's On/Off row. On: open mic, or push to talk when that
// was already chosen; off: off. The rest stays.
Settings WithEnabled(Settings s, bool on);
// A microphone's name as it is kept (LICHII_COOP_VOICE_MIC, one ini line):
// control characters made spaces, no spaces at either end, at most
// kMicNameBytes bytes (cut at a character's start).
constexpr std::size_t kMicNameBytes = 127;
std::string MicName(std::string_view name);
// The chat's note when the chosen microphone is not among those listed:
// "Microphone <name> is not connected: the others hear nothing until it is
// back (or choose another in Settings)."; "" when none is chosen or it is
// there. (No other microphone stands in: only the one chosen is opened.)
std::string MicMissingNote(const std::string& chosen, const std::vector<std::string>& listed);

// Row 229: whether what the voice records reaches the others, for the
// settings' Voice rows and one chat note, so a silent microphone is never
// silent about it. In order (the first that holds): no_voice (this game hands
// the voice no microphone: no backend), not_connected (the chosen microphone
// is not plugged in), game_off (Default, and Longshot's Insert menu has its
// Microphone Off or its gain at 0: the game's microphone hears silence),
// not_started (the stream did not start), silent (open SilenceWatch's time
// and nothing but silence came: Windows' microphone privacy, a muted or dead
// device), ok (a voice-like level came), unknown (not opened yet).
enum class MicStatus : std::uint8_t { unknown, ok, no_voice, not_connected, game_off, not_started, silent };
struct MicFacts {
    bool backend = true;          // SetBackend came
    bool chosen_missing = false;  // a chosen microphone not listed (MicMissingNote)
    int game_mic = -1;            // the Insert menu's microphone: -1 not known, 0 Off (or gain 0), 1 on
    bool default_mic = true;      // the voice records from the game's (Default)
    bool start_failed = false;    // mic_start said no
    bool silent = false;          // SilenceWatch: only silence
    bool heard = false;           // SilenceWatch: a level came
};
MicStatus MicStatusFrom(const MicFacts& f);
// The Microphone row's words after its name: "" (ok, unknown), else a short
// "(...)" of at most 22 characters.
std::string MicStatusWords(MicStatus s);
// One sentence for the Voice row's help and the chat; "" for ok and unknown.
std::string MicStatusNote(MicStatus s);
// Silence on an open microphone: samples at most kQuiet (a real microphone's
// own hiss is above it; a source that is Off, blocked or muted gives zeros)
// for kSilentAfterUs of reading, or no samples at all that long. Any louder
// sample: heard until the next opening (a noise-cancelling headset's zeros
// between words are not silence).
struct SilenceWatch {
    static constexpr int kQuiet = 3;
    static constexpr std::uint64_t kSilentAfterUs = 4'000'000;
    std::uint64_t quiet_from_us = 0;   // 0: closed
    bool silent = false, heard = false;
    void open(std::uint64_t now_us);
    void close();
    void feed(const std::int16_t* pcm, int n, std::uint64_t now_us);
};
// The push-to-talk key as the player reads it: "V", "7", else "the
// push-to-talk key".
std::string KeyName(std::uint32_t vk);
// LICHII_COOP_VOICE_PAD's buttons (design-voice-linux P3; any case): A B X Y L R ZL ZR PLUS MINUS L3 R3 (LCLICK,
// RCLICK, LSTICK, RSTICK) DUP DDOWN DLEFT DRIGHT, as their Switch NpadButton bit; "none", "off", "0" or "": 0;
// anything else: nullopt. Every pad button is also the game's: none is the default (owner question 1).
std::optional<std::uint64_t> PadButtonOf(std::string_view name);
// A pad bit's name as PadButtonOf takes it ("ZL", "L3"); "" for 0 or more than one bit.
std::string PadButtonName(std::uint64_t bit);
// Push to talk held now: push-to-talk mode, and the key held (key_held) or s.pad set and held in `pad_now` (the
// pad's buttons now; nullopt: not read). Any other mode: false.
bool PushToTalkHeld(const Settings& s, bool key_held, std::optional<std::uint64_t> pad_now);
// The chat's tip when voice chat is turned on (once a run): "Voice chat on:
// open mic (change to push to talk in Settings)" (no headphones advice: open
// mic has its echo cancel); "" when off.
std::string TurnedOnTip(const Settings& s);
// Local co-op with one game per player on this PC (design-voice-linux P2, owner question 3: voice only in game 1):
// player 2 to 9's game has voice off for the run, whatever the kit's coop-options.ini or the settings rows say, so
// this PC's one microphone is opened by game 1 alone and a remote voice is heard once, not once per game. player 0
// or 1: s as it is.
Settings ForLocalSeat(Settings s, int player);
// The start's line while voice is off (SetBackend): a local seat (player 2 to 9, ForLocalSeat) says game 1 has voice,
// since turning it on in the co-op settings changes nothing in that game; else the generic off line.
std::string OffAtStartLine(int local_seat);

// The voice icon by a name in the player HUD (docs/voice.md, "Who is
// talking"). Voice off here: none for anyone (nothing is heard or sent).
// Muted (ours: our microphone; another's: muted by us or the host): the
// muted icon. Talking (ours: we send; another's: their voice plays here, held
// 300 ms after the last frame): lit. Else ours is dim (voice on, quiet) and
// another's none (whether their voice is on is not known here).
enum class Icon : std::uint8_t { none, idle, talking, muted };
Icon IconFor(bool voice_on, bool muted, bool active, bool self);

// Whether our microphone is open at all (privacy: no live microphone the
// player did not ask for). Never when we cannot send (not connected, not in
// the game), voice is off or we are muted. Push to talk: only while the key
// is held, and while the spurt it started is still ending (`talking`: the
// gate's 100 ms tail and its end frame); a player who never presses the key
// never has the microphone opened. Open mic: always, as asked. Never while
// the host has muted our voice (the server would drop it anyway).
bool MicWanted(const Settings& s, bool can_send, bool key_held, bool talking, bool host_muted = false);

// Where a voice comes from: a little under the top of the head (`head`
// above the feet, as presence has it), or 1.2 m up when that is not known.
coop::voice::Vec3 MouthOf(const std::array<float, 3>& feet, float head);

// The test tone (LICHII_COOP_VOICE_TEST=tone): what a microphone would give,
// 48 kHz mono, as time passes on the caller's clock; a 440 Hz sine at a
// quarter of full scale. A game that stood still gets at most the last
// 200 ms, not the whole gap.
class ToneSource {
public:
    static constexpr std::uint64_t kRate = 48000;
    static constexpr double kToneHz = 440.0;
    static constexpr double kToneLevel = 8192.0;
    static constexpr std::uint64_t kMaxBehind = 9600;       // samples
    static constexpr std::uint64_t kSpurtUs = 2'000'000;    // talks this long, then is quiet as long

    void start(std::uint64_t now_us);
    int read(std::int16_t* out, int max, std::uint64_t now_us);
    // The tone's push-to-talk key: held for kSpurtUs, let go for kSpurtUs.
    static bool KeyHeld(std::uint64_t now_us);

private:
    std::uint64_t start_us_ = 0;
    std::uint64_t produced_ = 0;
    double phase_ = 0.0;
};
// Puts the tone in the microphone's place and its key in the push-to-talk
// key's: the backend's own microphone is then never opened, and the key does
// not need the game's window in front (two test games on one PC).
void UseTestTone(Backend& backend, std::function<std::uint64_t()> clock_us);
// The test log's line when a player starts or stops being heard here:
// "P1 heard at 2.4 m", "P1 not heard (out of range: 24.5 m, range 10 m)",
// "P1 not heard (quiet, 2.4 m)", "P1 not heard (not shown here)".
std::string HeardLine(std::uint8_t player, bool heard, std::optional<float> distance_m, float range_m);
// The echo count's log text (open mic, design-voice-echo-cancel-0143): our
// microphone frames while the others' voices played here, how many the gate
// sent, how many times it opened: "heard 250 frames, sent 12 of them (2 opens)".
std::string EchoLine(std::uint64_t heard, std::uint64_t sent, std::uint64_t opens);
// What the echo cancel did, appended to that line when it ran: the dB it took off on average per frame with the
// others' voices in it, how many times it lost its lock, its slowest frame, the clock drift it follows (the
// microphone's against the speakers'): ", cancel 24.5 dB avg, 0 relocks, 412 us/frame max, drift 31 ppm".
std::string EchoCancelLine(double cancel_db, std::uint64_t relocks, std::uint32_t us_max, double drift_ppm);
// The echo cancel's lines when it locks and when it falls back to searching: "locked delay=120 ms",
// "searching (no gain)".
std::string EchoLockLine(int delay_ms);
std::string EchoSearchLine(coop::voice::EchoBreak why);

// --- the game ---
// The host game's backend, once (any thread; a second is ignored). Voice
// works from then on.
void SetBackend(Backend backend);
bool Available();
Settings Get();
// Takes effect at once (the microphone closes within a frame when voice is
// turned off). The caller keeps the choice (coop-options.ini).
void Set(const Settings& settings);
// The settings screen's On/Off row: Get().mode != off, Set(WithEnabled).
bool Enabled();
void SetEnabled(bool on);
// The Voice mode row (and On/Off together): off, open mic or push to talk.
void SetMode(coop::voice::Mode mode);
// This game is player `player` (2 to 9) of this PC's local co-op (CoopLocalStart::LocalSeat): voice off for the
// run (ForLocalSeat), said once in the log; every later Set/SetEnabled/SetMode keeps it off. 0 or 1: nothing.
void SetLocalSeat(int player);
// The settings screen's Microphone row: the microphones there now by their
// names (MicName; none opened), or none at all when this game cannot choose
// one for the voice (an older patch 0009: Longshot's Insert menu chooses).
std::optional<std::vector<std::string>> Microphones();
// The Microphone row: the voice records from this one (MicName; "": the
// game's) at once and for the rest of the run. Opens nothing.
void SetMicrophone(const std::string& name);
// The game thread: whether the host has muted our voice (CoopLobby); the
// microphone closes while it has.
void SetHostMuted(bool muted);
// The turned-on tip once, for the chat as a notice; "" when there is none.
std::string TakeNotice();
// Row 229: Longshot's Insert-menu microphone (MicFacts::game_mic: -1 not
// known, 0 Off or gain 0, 1 on), any thread; the host game reads it with no
// lock of ours held.
void SetGameMic(int state);
// Any thread: what the voice's microphone gives now (MicStatusFrom). While
// voice is on, each status that reaches nobody also goes to the chat once a
// run (TakeNotice, MicStatusNote).
MicStatus Status();

// The network thread: VOICE_FRAME in, a player gone.
void OnEvent(const coop::net::Event& event);
// The game thread, every frame: our Link (none: not in the game), the
// others as presence shows them and the ones not heard (another or an
// unknown scene: coop::host::voice_heard; our own talk or cutscene does not
// count), and the session to send on (none: not connected).
void Frame(const std::optional<std::array<float, 3>>& our_feet,
           const std::vector<coop::overlay::Shown>& others, const std::vector<std::uint8_t>& hidden,
           coop::host::Session* session);
// The game's mixer thread (hos_coop_voice.h): the voices into its buffers.
void Render(float* const* out, int channels, int frames);
// Any thread: a player's voice plays here now; we are talking now.
bool Speaking(std::uint8_t player);
bool Talking();
// Any thread: our microphone is open now (MicWanted held and it started): our own HUD line says "mic on" while quiet.
bool MicOpen();

} // namespace CoopVoice
