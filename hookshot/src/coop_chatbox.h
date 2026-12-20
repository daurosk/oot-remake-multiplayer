// SPDX-License-Identifier: GPL-3.0-or-later
// The chat box on Hookshot (docs/hookshot.md): T opens it, Enter sends, Esc
// closes, Backspace removes the last character. Hookshot's window offers its
// key presses and characters to the module first (hos_coop_api.h, typing);
// while the box is open, and until Enter or Esc is let go after it closes,
// the game reads no keys (hos_coop_keys_taken). The emulator's co-op window
// opens its box with Enter, but on Hookshot Enter (and Tab) is the game's
// Plus. Not thread-safe: the module guards it with a mutex.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace CoopChatBox {

// coop::protocol::kMaxChatChars, as the co-op window's box.
inline constexpr std::size_t kMaxChars = 200;

// Windows virtual-key codes the box uses.
inline constexpr std::uint32_t kKeyOpen = 'T';
inline constexpr std::uint32_t kKeyReturn = 0x0D;
inline constexpr std::uint32_t kKeyEscape = 0x1B;
inline constexpr std::uint32_t kKeyBack = 0x08;
// design-chat-global-private-0143 P3 (only with the chat log on: SetChannels): Tab picks who the line goes to, Up /
// Down move the open box's reading place (phase 4 shows it). All lanes hand these keys over (design 2, N3).
inline constexpr std::uint32_t kKeyTab = 0x09;
inline constexpr std::uint32_t kKeyUp = 0x26;
inline constexpr std::uint32_t kKeyDown = 0x28;
// fix-chat-scroll-0144 (only with the chat log on, as Up / Down): PageUp / PageDown move the place a page (the box's rows
// but one: CoopChatLog::kRows - 1, asserted where both headers meet, coop_hookshot.cpp), a wheel notch kWheelRows rows.
inline constexpr std::uint32_t kKeyPageUp = 0x21;
inline constexpr std::uint32_t kKeyPageDown = 0x22;
inline constexpr int kScrollPage = 7;
inline constexpr int kWheelRows = 3;

// The key that opens the box, from LICHII_COOP_CHAT_KEY (for a player who
// bound T to a game button in Hookshot's controls): a letter or a digit,
// F1 to F12, or "off" (0: no key opens it). Any case. Nothing for anything
// else (the caller keeps T and says so).
std::optional<std::uint32_t> ParseOpenKey(std::string_view text);

// The character a press of `vk` types with no Shift (a letter in lower case, a digit, Space), as Windows'
// TranslateMessage makes it from the press; 0 for a key that types none. The play-test bridge's `key` sends it after
// the press, as a real key does (row 356: the opening T's character never came, and the box dropped the first 't'
// typed instead).
inline std::uint32_t KeyChar(std::uint32_t vk) {
    if (vk >= 'A' && vk <= 'Z') return vk + ('a' - 'A');
    if ((vk >= '0' && vk <= '9') || vk == 0x20) return vk;
    return 0;
}

// `cp` as UTF-8 ("" for a surrogate or a value past U+10FFFF).
std::string Utf8(std::uint32_t cp);

class Box {
public:
    bool open() const { return open_; }
    bool failed() const { return failed_; }
    const std::string& text() const { return text_; }

    // A key press: true when the box takes it (T to open it; every key while
    // it is open). Enter with text leaves it in TakeSend.
    bool Key(std::uint32_t vk, bool repeat);
    // A character (Unicode): true while the box is open. Control characters
    // are taken and dropped; the T that opened the box is not typed.
    bool Char(std::uint32_t cp);
    // The text Enter sent, once: the caller sends it, then calls Sent.
    std::optional<std::string> TakeSend();
    // The send went (the box closes) or was refused (it stays open, marked,
    // until the text changes).
    void Sent(bool ok);
    // The game must read no keys: the box is open, or Enter or Esc that
    // closed it is still held (else the game would see Plus, or Hookshot's
    // menu Esc, as the box closes).
    bool KeysTaken(bool return_or_escape_down);
    // The key that opens the box (kKeyOpen unless set; 0: none).
    void SetOpenKey(std::uint32_t vk) { open_key_ = vk; }
    std::uint32_t open_key() const { return open_key_; }
    // ui-known-0130: the box's line cannot show now (the game's menu is in front of the game's windows that show it,
    // or the title is up). Meanwhile the open key is the game's (not taken), and a box open when it comes closes as
    // Esc closes it: a box nobody sees would take every key behind the menu. True when this call closed the box.
    bool SetHidden(bool hidden);
    bool hidden() const { return hidden_; }

    // design-chat-global-private-0143 P3. The FLAG RULE: off (the default), Tab / Up / Down do nothing (taken while
    // the box is open, as every key, but nothing changes: 0.14.2's box). On (the chat log shows): Tab steps the
    // recipient through All, then each of SetTargets' players by number, round; Up / Down move scroll() (rows back
    // from the newest, never below 0; again on each key repeat). The box opens on All at the newest; a send jumps to
    // the newest.
    void SetChannels(bool on) { channels_ = on; }
    // Who may get a private line now (CoopHook::WhisperTargets: by number, our own game's seats left out).
    void SetTargets(std::vector<std::uint8_t> targets) { targets_ = std::move(targets); }
    // 0: everyone (All); else the player the line goes to as a private line.
    std::uint8_t peer() const { return peer_; }
    bool whisper() const { return peer_ != 0; }
    int scroll() const { return scroll_; }
    // fix-chat-scroll-0144: the mouse wheel over the open box with the chat log on: scroll() kWheelRows rows a notch
    // (+ older, - newer; never below 0). False (not taken) when the box is closed or the log is off.
    bool Wheel(int notches);
    // The glue's write-back: the view clamped the place it read (from) to the history's top or the newest (to); the
    // box moves by that much, so a key or a notch since the read keeps its own step on top of the clamped place.
    void HoldScroll(int from, int to) {
        if (open_) scroll_ = std::max(0, scroll_ + (to - from));
    }
    // The recipient left: back to All. True when there was one.
    bool DropPeer() { return std::exchange(peer_, std::uint8_t{0}) != 0; }
    // Whether the others may show our typing mark: the box open with text, to everyone (never for a private line).
    bool TypingToAll() const { return open_ && !text_.empty() && peer_ == 0; }

private:
    void Close();

    bool open_ = false;
    bool hidden_ = false;
    bool failed_ = false;
    std::uint32_t open_key_ = kKeyOpen;
    bool skip_open_char_ = false;  // the opening key's own character, right after it opened the box
    bool wait_release_ = false;
    std::optional<std::string> pending_;
    std::string text_;
    bool channels_ = false;
    std::vector<std::uint8_t> targets_;
    std::uint8_t peer_ = 0;
    int scroll_ = 0;
};

}  // namespace CoopChatBox
