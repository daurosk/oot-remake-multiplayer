#include <doctest/doctest.h>

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <string>
#include <vector>

#include "coop_puppet_sound.h"
#include "coop_voice.h"
#include "coop_pad_claims.h"

using namespace CoopVoice;

namespace {

Settings From(const std::map<std::string, std::string>& vars, std::vector<std::string>& errors) {
    return SettingsFrom(
        [&](const char* name) {
            const auto it = vars.find(name);
            return it == vars.end() ? std::string() : it->second;
        },
        errors);
}

} // namespace

TEST_CASE("voice settings: defaults, then LICHII_COOP_VOICE*") {
    std::vector<std::string> errors;
    const Settings d = From({}, errors);
    CHECK(errors.empty());
    CHECK(d.mode == coop::voice::Mode::off);  // off by default (row 401, owner 2026-12-02): no line, no microphone
    CHECK(d.test == Test::none);
    CHECK(d.key == 0x56u);
    CHECK(d.range_m == doctest::Approx(30.0f));
    const Settings s = From({{"LICHII_COOP_VOICE", "Open"},
                             {"LICHII_COOP_VOICE_KEY", "t"},
                             {"LICHII_COOP_VOICE_VOLUME", "150"},
                             {"LICHII_COOP_VOICE_RANGE", "20"}},
                            errors);
    CHECK(errors.empty());
    CHECK(s.mode == coop::voice::Mode::open_mic);
    CHECK(s.key == static_cast<std::uint32_t>('T'));
    CHECK(s.volume == doctest::Approx(1.5f));
    CHECK(s.range_m == doctest::Approx(20.0f));
    CHECK(From({{"LICHII_COOP_VOICE", "off"}}, errors).mode == coop::voice::Mode::off);
    CHECK(From({{"LICHII_COOP_VOICE", "ptt"}}, errors).mode == coop::voice::Mode::push_to_talk);
    // an older file's on, 1, yes: push to talk as they meant, never a live open mic unasked
    CHECK(From({{"LICHII_COOP_VOICE", "on"}}, errors).mode == coop::voice::Mode::push_to_talk);
    CHECK(From({{"LICHII_COOP_VOICE", "1"}}, errors).mode == coop::voice::Mode::push_to_talk);
    CHECK(From({{"LICHII_COOP_VOICE", "yes"}}, errors).mode == coop::voice::Mode::push_to_talk);
    CHECK(From({{"LICHII_COOP_VOICE", "open"}}, errors).mode == coop::voice::Mode::open_mic);
    CHECK(From({{"LICHII_COOP_VOICE", "PTT"}}, errors).mode == coop::voice::Mode::push_to_talk);
    CHECK(From({{"LICHII_COOP_VOICE_TEST", "tone"}}, errors).test == Test::tone);
    CHECK(From({{"LICHII_COOP_VOICE_TEST", "log"}}, errors).test == Test::log);
    CHECK(From({{"LICHII_COOP_VOICE_TEST", "0"}}, errors).test == Test::none);
    CHECK(From({{"LICHII_COOP_VOICE_KEY", "0x14"}}, errors).key == 0x14u);  // Caps Lock
    // the echo cancel: on unless the ini says off
    CHECK(From({}, errors).echo_cancel);
    CHECK_FALSE(From({{"LICHII_COOP_VOICE_AEC", "off"}}, errors).echo_cancel);
    CHECK_FALSE(From({{"LICHII_COOP_VOICE_AEC", "0"}}, errors).echo_cancel);
    CHECK(From({{"LICHII_COOP_VOICE_AEC", "ON"}}, errors).echo_cancel);
    CHECK(errors.empty());
}

TEST_CASE("voice settings: what cannot be read stays at the default and is named") {
    std::vector<std::string> errors;
    const Settings s = From({{"LICHII_COOP_VOICE", "loud"},
                             {"LICHII_COOP_VOICE_KEY", "F13x"},
                             {"LICHII_COOP_VOICE_VOLUME", "300"},
                             {"LICHII_COOP_VOICE_RANGE", "2"},
                             {"LICHII_COOP_VOICE_TEST", "loud"},
                             {"LICHII_COOP_VOICE_AEC", "maybe"}},
                            errors);
    CHECK(errors.size() == 6);
    CHECK(s == Settings{});
}

TEST_CASE("voice settings: the engine's, and where a voice comes from") {
    Settings s;
    s.mode = coop::voice::Mode::open_mic;
    s.range_m = 12.0f;
    s.muted = true;
    const auto e = EngineSettings(s, false);
    CHECK(e.gate.mode == coop::voice::Mode::open_mic);
    CHECK(e.muted);
    CHECK(e.spatial.range_m == doctest::Approx(12.0f));
    CHECK(e.spatial.fade_m == doctest::Approx(4.0f));
    CHECK_FALSE(e.spatial.pan);  // no camera: no panning
    CHECK(EngineSettings(s, true).spatial.pan);
    const auto mouth = MouthOf({1, 2, 3}, 1.6f);
    CHECK(mouth[1] == doctest::Approx(2.0f + 1.44f));
    CHECK(MouthOf({1, 2, 3}, 0.0f)[1] == doctest::Approx(3.2f));
}

TEST_CASE("voice off: no microphone and nobody heard, and the settings row turns it on and off") {
    CHECK(Settings{}.mode == coop::voice::Mode::off);   // the default since row 401: off
    CHECK_FALSE(MicWanted(Settings{}, true, true, true));   // a fresh player in a session: no microphone (row 401)
    CHECK(EngineSettings(Settings{}, true).deafened);       // and nobody heard
    CHECK(WithEnabled(Settings{}, true).mode == coop::voice::Mode::open_mic);   // the row's On: open mic, as chosen
    const Settings off = WithEnabled(WithEnabled(Settings{}, true), false);    // the settings row's Off
    CHECK_FALSE(MicWanted(off, true, true, true));
    CHECK_FALSE(MicWanted(WithEnabled(Settings{}, true), false, false, false));   // on, but no session: no microphone
    CHECK(EngineSettings(off, true).deafened);
    CHECK(EngineSettings(off, true).gate.mode == coop::voice::Mode::off);
    const Settings on = WithEnabled(off, true);
    CHECK(on.mode == coop::voice::Mode::open_mic);   // turned on: open mic
    CHECK_FALSE(EngineSettings(on, true).deafened);
    CHECK(WithEnabled(on, false) == off);
    CHECK(WithEnabled(off, true) == WithEnabled(Settings{}, true));   // only the mode changed
    Settings ptt = on;
    ptt.mode = coop::voice::Mode::push_to_talk;
    ptt.volume = 0.5f;
    CHECK(WithEnabled(ptt, true) == ptt);  // on already: the chosen way of talking stays
    CHECK(WithEnabled(ptt, false).volume == doctest::Approx(0.5f));
    CHECK(MicWanted(on, true, false, false));        // open mic: the microphone is open
    CHECK_FALSE(MicWanted(ptt, true, false, false)); // push to talk: only while held
    CHECK(MicWanted(ptt, true, true, false));
    // the host muted our voice: the microphone closes, in either mode
    CHECK_FALSE(MicWanted(on, true, false, false, true));
    CHECK_FALSE(MicWanted(ptt, true, true, true, true));
    // What a settings screen writes is what the start reads.
    std::vector<std::string> errors;
    for (const auto mode : {coop::voice::Mode::off, coop::voice::Mode::push_to_talk, coop::voice::Mode::open_mic}) {
        CHECK(From({{"LICHII_COOP_VOICE", ModeName(mode)}}, errors).mode == mode);
    }
    CHECK(errors.empty());
}

TEST_CASE("voice test tone: a 440 Hz tone at the clock's pace, in the microphone's place") {
    ToneSource tone;
    std::vector<std::int16_t> pcm(48000);
    tone.start(1'000'000);
    CHECK(tone.read(pcm.data(), 4800, 1'000'000) == 0);       // no time passed
    CHECK(tone.read(pcm.data(), 4800, 1'020'000) == 960);     // 20 ms
    CHECK(tone.read(pcm.data() + 960, 4800, 1'020'000) == 0);
    CHECK(tone.read(pcm.data() + 960, 480, 1'040'000) == 480);  // no more than asked
    CHECK(tone.read(pcm.data() + 1440, 4800, 1'040'000) == 480);  // the rest, nothing lost
    // One wave: loud enough for any gate, never clipped, 440 Hz with no jump between reads.
    int peak = 0;
    int crossings = 0;
    for (std::size_t i = 1; i < 1920; ++i) {
        peak = std::max(peak, std::abs(static_cast<int>(pcm[i])));
        crossings += pcm[i - 1] < 0 && pcm[i] >= 0 ? 1 : 0;
        CHECK(std::abs(pcm[i] - pcm[i - 1]) < 500);
    }
    CHECK(peak > 8000);
    CHECK(peak <= 8192);
    CHECK(crossings == 17);  // 40 ms of 440 Hz: 17.6 waves
    // The game stood still for 3 s: only the last 200 ms come, then the clock's pace again.
    CHECK(tone.read(pcm.data(), 48000, 4'040'000) == 9600);
    CHECK(tone.read(pcm.data(), 48000, 4'040'000) == 0);
    CHECK(tone.read(pcm.data(), 48000, 4'050'000) == 480);
    CHECK(tone.read(nullptr, 48000, 5'000'000) == 0);
    tone.start(9'000'000);
    CHECK(tone.read(pcm.data(), 48000, 8'000'000) == 0);  // a clock before the start
    CHECK(ToneSource::KeyHeld(0));
    CHECK(ToneSource::KeyHeld(1'999'999));
    CHECK_FALSE(ToneSource::KeyHeld(2'000'000));
    CHECK(ToneSource::KeyHeld(4'000'000));
}

TEST_CASE("voice test tone: the backend's own microphone and key are never asked") {
    int mic_calls = 0;
    Backend b;
    b.mic_start = [&] { return ++mic_calls > 0; };
    b.mic_read = [&](std::int16_t*, int) { return ++mic_calls; };
    b.mic_stop = [&] { ++mic_calls; };
    b.key_down = [&](std::uint32_t) { return ++mic_calls > 0; };
    std::uint64_t now = 0;
    UseTestTone(b, [&] { return now; });
    CHECK(b.key_down(0x56));
    CHECK(b.mic_start());
    now = 100'000;
    std::vector<std::int16_t> pcm(4800);
    CHECK(b.mic_read(pcm.data(), 4800) == 4800);
    b.mic_stop();
    now = 2'500'000;
    CHECK_FALSE(b.key_down(0x56));
    CHECK(b.mic_start());  // a new spurt starts from now
    CHECK(b.mic_read(pcm.data(), 4800) == 0);
    CHECK(mic_calls == 0);
}

TEST_CASE("voice test log: who is heard, and why not") {
    CHECK(HeardLine(1, true, 2.44f, 30.0f) == "P1 heard at 2.4 m");
    CHECK(HeardLine(16, false, 24.5f, 10.0f) == "P16 not heard (out of range: 24.5 m, range 10 m)");
    CHECK(HeardLine(2, false, 2.44f, 30.0f) == "P2 not heard (quiet, 2.4 m)");
    CHECK(HeardLine(2, false, std::nullopt, 30.0f) == "P2 not heard (not shown here)");
}

TEST_CASE("voice echo count: the summary line's words") {
    CHECK(EchoLine(250, 12, 2) == "heard 250 frames, sent 12 of them (2 opens)");
    CHECK(EchoLine(0, 0, 0) == "heard 0 frames, sent 0 of them (0 opens)");
    CHECK(EchoCancelLine(24.54, 1, 412, 31.2) == ", cancel 24.5 dB avg, 1 relocks, 412 us/frame max, drift 31 ppm");
    CHECK(EchoCancelLine(0, 0, 0, -0.2) == ", cancel 0.0 dB avg, 0 relocks, 0 us/frame max, drift -0 ppm");
    CHECK(EchoLockLine(120) == "locked delay=120 ms");
    CHECK(EchoSearchLine(coop::voice::EchoBreak::no_gain) == "searching (no gain)");
    CHECK(EchoSearchLine(coop::voice::EchoBreak::mic_overflow) == "searching (mic overflow)");
}

TEST_CASE("voice echo cancel: the ini line reaches the engine") {
    Settings s;
    s.mode = coop::voice::Mode::open_mic;
    CHECK(EngineSettings(s, true).echo_cancel);
    s.echo_cancel = false;
    CHECK_FALSE(EngineSettings(s, true).echo_cancel);
}

TEST_CASE("voice microphone: push to talk opens it only while the key is held or the spurt ends") {
    Settings ptt;
    ptt.mode = coop::voice::Mode::push_to_talk;
    CHECK_FALSE(MicWanted(ptt, true, false, false));  // connected, never pressed: no microphone
    CHECK(MicWanted(ptt, true, true, false));          // key held
    CHECK(MicWanted(ptt, true, false, true));          // let go: the tail and the end frame
    CHECK_FALSE(MicWanted(ptt, false, true, false));   // not connected or not in the game
    Settings muted = ptt;
    muted.muted = true;
    CHECK_FALSE(MicWanted(muted, true, true, true));
    Settings off;
    off.mode = coop::voice::Mode::off;
    CHECK_FALSE(MicWanted(off, true, true, true));
    Settings open;
    open.mode = coop::voice::Mode::open_mic;
    CHECK(MicWanted(open, true, false, false));
    CHECK_FALSE(MicWanted(open, false, false, false));
    open.muted = true;
    CHECK_FALSE(MicWanted(open, true, false, false));
}

TEST_CASE("voice: the tip when voice chat is turned on names the mode and where to change it") {
    Settings s;
    s.mode = coop::voice::Mode::off;
    CHECK(TurnedOnTip(s).empty());   // off: no tip
    s.mode = coop::voice::Mode::open_mic;
    // (open mic has its echo cancel: no headphones advice, design-voice-echo-cancel-0143 phase 2)
    CHECK(TurnedOnTip(s) == "Voice chat on: open mic (change to push to talk in Settings)");
    s.mode = coop::voice::Mode::push_to_talk;
    CHECK(TurnedOnTip(s) == "Voice chat on: hold V to talk (change to open mic in Settings)");
    s.key = 0x14;   // Caps Lock: no letter to name
    CHECK(TurnedOnTip(s).find("hold the push-to-talk key") != std::string::npos);
    CHECK(KeyName('7') == "7");
}

TEST_CASE("voice: push to talk on a pad button too (design-voice-linux P3)") {
    std::vector<std::string> errors;
    CHECK(From({}, errors).pad == 0);   // the default: none (every pad button is also the game's)
    CHECK(From({{"LICHII_COOP_VOICE_PAD", "none"}}, errors).pad == 0);
    CHECK(From({{"LICHII_COOP_VOICE_PAD", "zl"}}, errors).pad == (1ull << 8));
    CHECK(From({{"LICHII_COOP_VOICE_PAD", "R3"}}, errors).pad == (1ull << 5));
    CHECK(From({{"LICHII_COOP_VOICE_PAD", "rstick"}}, errors).pad == (1ull << 5));
    CHECK(From({{"LICHII_COOP_VOICE_PAD", "DDown"}}, errors).pad == (1ull << 15));
    CHECK(errors.empty());
    CHECK(From({{"LICHII_COOP_VOICE_PAD", "L4"}}, errors).pad == 0);   // the Deck's back grips: Steam Input's, not the game's
    REQUIRE(errors.size() == 1);
    CHECK(errors[0].find("LICHII_COOP_VOICE_PAD 'L4'") == 0);
    CHECK(PadButtonName(1ull << 5) == "R3");
    CHECK(PadButtonName(0).empty());

    Settings ptt;
    ptt.mode = coop::voice::Mode::push_to_talk;
    // none set: the pad never counts, the key as before
    CHECK_FALSE(PushToTalkHeld(ptt, false, ~std::uint64_t{0}));
    CHECK(PushToTalkHeld(ptt, true, std::nullopt));
    ptt.pad = 1ull << 8;   // ZL
    CHECK(PushToTalkHeld(ptt, false, std::uint64_t{(1ull << 8) | 1ull}));   // the pad bit held: talking
    CHECK_FALSE(PushToTalkHeld(ptt, false, std::uint64_t{1ull}));          // another button: not
    CHECK_FALSE(PushToTalkHeld(ptt, false, std::nullopt));                 // no pad word from the game: key only
    CHECK(PushToTalkHeld(ptt, true, std::nullopt));
    CHECK(PushToTalkHeld(ptt, true, std::uint64_t{1ull << 8}));            // key and pad both
    Settings open = ptt;
    open.mode = coop::voice::Mode::open_mic;
    CHECK_FALSE(PushToTalkHeld(open, true, std::uint64_t{1ull << 8}));     // open mic: the gate decides, no key
    Settings off = ptt;
    off.mode = coop::voice::Mode::off;
    CHECK_FALSE(PushToTalkHeld(off, true, std::uint64_t{1ull << 8}));      // voice off: never
    CHECK(TurnedOnTip(ptt) == "Voice chat on: hold V or ZL to talk (change to open mic in Settings)");
}

TEST_CASE("voice: a push to talk pad button that is the forms button is not read while forms are on (R5b)") {
    using CoopPadClaims::VoicePadBit;
    constexpr std::uint64_t l3 = 1ull << 4, r3 = 1ull << 5, zl = 1ull << 8;
    CHECK(VoicePadBit(l3, l3, true) == 0);    // (the default forms button)
    CHECK(VoicePadBit(r3, r3, true) == 0);    // (Right stick chosen)
    CHECK(VoicePadBit(r3, l3, true) == r3);   // (another button: the voice's)
    CHECK(VoicePadBit(zl, r3, true) == zl);
    CHECK(VoicePadBit(l3, l3, false) == l3);  // (forms off: as before)
    CHECK(VoicePadBit(0, l3, true) == 0);     // (no pad button set)
    // The pad button so cleared: push to talk on the key only.
    Settings s;
    s.mode = coop::voice::Mode::push_to_talk;
    s.pad = VoicePadBit(l3, l3, true);
    CHECK_FALSE(PushToTalkHeld(s, false, l3));
    CHECK(PushToTalkHeld(s, true, l3));
}

TEST_CASE("voice: local co-op on one PC: voice only in game 1 (design-voice-linux P2)") {
    Settings open;
    open.mode = coop::voice::Mode::open_mic;
    CHECK(ForLocalSeat(open, 0).mode == coop::voice::Mode::open_mic);   // not a local seat: as set
    CHECK(ForLocalSeat(open, 1).mode == coop::voice::Mode::open_mic);   // game 1: as set
    for (int player = 2; player <= 9; ++player) {
        const Settings seat = ForLocalSeat(open, player);
        CHECK(seat.mode == coop::voice::Mode::off);           // games 2..N: off, whatever the file says
        CHECK_FALSE(MicWanted(seat, true, true, true));       // never a microphone
        CHECK(EngineSettings(seat, true).deafened);           // nobody heard (game 1 plays the voices)
        CHECK(TurnedOnTip(seat).empty());                     // and no tip
    }
    Settings ptt = open;
    ptt.mode = coop::voice::Mode::push_to_talk;
    ptt.key = 'B';
    const Settings seat = ForLocalSeat(ptt, 3);
    CHECK(seat.key == 'B');                                   // only the mode changes
    CHECK(seat.mode == coop::voice::Mode::off);
}

TEST_CASE("voice: the start's off line: a local seat says game 1 has voice, never the settings rows (review note 1a)") {
    for (const int player : {0, 1}) {
        const std::string line = OffAtStartLine(player);
        CHECK(line.find("LICHII_COOP_VOICE=off or no line") != std::string::npos);
        CHECK(line.find("turned on in the co-op settings") != std::string::npos);
    }
    for (int player = 2; player <= 9; ++player) {
        const std::string line = OffAtStartLine(player);
        CHECK(line.rfind("coop: voice: off: local seat, game 1 has voice", 0) == 0);
        CHECK(line.find("player " + std::to_string(player)) != std::string::npos);
        CHECK(line.find("until it is turned on") == std::string::npos);   // (turning it on there does nothing)
    }
}

TEST_CASE("voice: the HUD icon: none while voice is off, muted wins, lit while talking, ours dim when quiet") {
    for (const bool self : {false, true}) {
        CHECK(IconFor(false, true, true, self) == Icon::none);   // voice off here: nothing for anyone
        CHECK(IconFor(true, true, true, self) == Icon::muted);
        CHECK(IconFor(true, true, false, self) == Icon::muted);
        CHECK(IconFor(true, false, true, self) == Icon::talking);
    }
    CHECK(IconFor(true, false, false, true) == Icon::idle);    // ours: on, quiet
    CHECK(IconFor(true, false, false, false) == Icon::none);   // theirs: not known whether their voice is on
}

TEST_CASE("voice microphone: chosen by its name, kept on one line, a missing one noted") {
    std::vector<std::string> errors;
    CHECK(From({}, errors).mic.empty());   // the game's, Longshot's Insert menu's
    CHECK(From({{"LICHII_COOP_VOICE_MIC", "  Headset Microphone (USB)  "}}, errors).mic == "Headset Microphone (USB)");
    CHECK(errors.empty());
    CHECK(MicName("A\r\nB\t") == "A  B");   // no line breaks into coop-options.ini
    CHECK(MicName("   ").empty());
    const std::string longer(200, 'x');
    CHECK(MicName(longer).size() == kMicNameBytes);
    std::string wide(kMicNameBytes - 1, 'x');
    wide += "\xC3\xA4\xC3\xA4";   // a character across the cut: dropped whole
    CHECK(MicName(wide) == std::string(kMicNameBytes - 1, 'x'));
    const std::vector<std::string> listed{"Headset Microphone (USB)", "Webcam"};
    CHECK(MicMissingNote("", listed).empty());
    CHECK(MicMissingNote("Webcam", listed).empty());
    CHECK(MicMissingNote("Desk mic", listed) ==
          "Microphone Desk mic is not connected: the others hear nothing until it is back (or choose another in "
          "Settings).");
    CHECK(MicMissingNote("Desk mic", {}) != "");
    Settings a, b;
    b.mic = "Webcam";
    CHECK_FALSE(a == b);   // a change of microphone is a change of settings
}

TEST_CASE("voice: row 229: the microphone's state, the first that holds") {
    MicFacts f;
    CHECK(MicStatusFrom(f) == MicStatus::unknown);   // not opened yet
    f.heard = true;
    CHECK(MicStatusFrom(f) == MicStatus::ok);
    f.heard = false, f.silent = true;
    CHECK(MicStatusFrom(f) == MicStatus::silent);
    f.start_failed = true;
    CHECK(MicStatusFrom(f) == MicStatus::not_started);
    f.game_mic = 0;   // Default and the Insert menu's Microphone Off: that is why
    CHECK(MicStatusFrom(f) == MicStatus::game_off);
    f.default_mic = false;   // a microphone of its own: the Insert menu does not count
    CHECK(MicStatusFrom(f) == MicStatus::not_started);
    f.chosen_missing = true;
    CHECK(MicStatusFrom(f) == MicStatus::not_connected);
    f.backend = false;
    CHECK(MicStatusFrom(f) == MicStatus::no_voice);
    MicFacts on;
    on.game_mic = 1, on.heard = true;
    CHECK(MicStatusFrom(on) == MicStatus::ok);
    // Every state that reaches nobody says so in both places; ok and unknown say nothing.
    for (MicStatus s : {MicStatus::no_voice, MicStatus::not_connected, MicStatus::game_off, MicStatus::not_started,
                        MicStatus::silent}) {
        CHECK_FALSE(MicStatusNote(s).empty());
        CHECK_FALSE(MicStatusWords(s).empty());
        CHECK(MicStatusWords(s).size() <= 22);
    }
    CHECK(MicStatusWords(MicStatus::ok).empty());
    CHECK(MicStatusNote(MicStatus::unknown).empty());
    CHECK(MicStatusNote(MicStatus::game_off).find("Audio: Microphone") != std::string::npos);
}

TEST_CASE("voice: row 229: silence on an open microphone") {
    SilenceWatch w;
    const std::int16_t zeros[960] = {};
    w.feed(zeros, 960, 10'000'000);
    CHECK_FALSE(w.silent);   // closed: nothing counts
    w.open(1'000'000);
    w.feed(zeros, 960, 3'000'000);
    CHECK_FALSE(w.silent);   // not its time yet
    w.feed(nullptr, 0, 5'000'000);   // no samples at all for 4 s: silence too
    CHECK(w.silent);
    std::int16_t hiss[960] = {};
    hiss[500] = -40;   // a real microphone's own noise
    w.feed(hiss, 960, 5'100'000);
    CHECK(w.heard);
    CHECK_FALSE(w.silent);
    w.feed(zeros, 960, 20'000'000);   // a noise-cancelling headset's zeros between words: still heard
    CHECK(w.heard);
    CHECK_FALSE(w.silent);
    w.close();
    w.open(30'000'000);   // muted since: each opening asks again
    CHECK_FALSE(w.heard);
    const std::int16_t quiet[4] = {3, -3, 2, 0};   // at most kQuiet: nothing
    w.feed(quiet, 4, 34'000'000);
    CHECK(w.silent);
}

TEST_CASE("puppet sound: row 510 F3: a walking real Player copy's steps line, once per copy after 3 s of Move") {
    CoopPuppetSound::StepsWatch w;
    CHECK_FALSE(w.Frame(0x100, true, 1000));
    CHECK_FALSE(w.Frame(0x100, true, 3999));
    CHECK_FALSE(w.Frame(0x100, false, 4000));  // stopped: the 3 s start again
    CHECK_FALSE(w.Frame(0x100, true, 5000));
    CHECK_FALSE(w.Frame(0x100, true, 7999));
    CHECK(w.Frame(0x100, true, 8000));
    CHECK_FALSE(w.Frame(0x100, true, 20000));  // once per copy
    CHECK_FALSE(w.Frame(0x200, true, 20000));  // a new copy: watched again
    CHECK(w.Frame(0x200, true, 23000));
    const std::string silent = CoopPuppetSound::StepsLine(2, 0xabc, "Player_Child", "");
    CHECK(silent == "P2 native copy steps: user 0xabc 'Player_Child' plays '' (nothing while it moves: its steps are "
                    "silent here)");
    CHECK(CoopPuppetSound::StepsLine(3, 0x1, "Player_Adult", "FootStep_Grass") ==
          "P3 native copy steps: user 0x1 'Player_Adult' plays 'FootStep_Grass'");
    // Row 510: the names started from their game, to tell the copy's own steps apart.
    CHECK(CoopPuppetSound::StepsLine(3, 0x1, "Player_Adult", "FootStep_Grass,Pl_Voice", "Pl_Voice") ==
          "P3 native copy steps: user 0x1 'Player_Adult' plays 'FootStep_Grass,Pl_Voice' (started from their game: "
          "'Pl_Voice')");
}
