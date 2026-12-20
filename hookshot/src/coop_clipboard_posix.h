// SPDX-License-Identifier: GPL-3.0-or-later
// The desktop's clipboard on Linux (the invite and answer codes in the Multiplayer tab and the title menu),
// through the desktop's own tools: wl-copy / wl-paste on Wayland, xclip or xsel on X11; and, on the game window's own
// thread (a Ctrl+V, a key, a click: hos_coop_key / hos_coop_char / hos_coop_mouse), through the game's SDL, which needs
// none of them: a paste there and a copy asked there, or a copy no tool took (row 610: no tool installed, Steam Deck
// Game Mode has none) at the window's next event. Without either the codes are typed by hand. This is the module's
// one Linux clipboard: CoopFiles::ReadClipboard / SetClipboardText (coop_pause_files.cpp) call it; Windows has
// its own there, and this file is not built on Windows.
//
// The clipboard's text never reaches a shell: the shell runs fixed command strings, the copied text goes to
// the tool's standard input from a file, and what the tool prints is only read back from a pipe.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>

#include "coop_clipboard_jobs.h"   // (Done; the clipboard's thread, CopyLater / PasteLater)

namespace CoopClipboard {

// Puts `text` on the clipboard: on SDL's thread (OnSdlThread) through SDL's clipboard first, else (or when SDL
// could not) through the tools. False when neither did it. Waits for the tool (up to 2 s): never on the game's
// thread, which then stops drawing (Steam Deck Game Mode hosting fell to a few frames a second): CopyLater there.
bool Copy(const std::string& text);

// The same, without waiting: on SDL's thread SDL's clipboard takes it at once (no tool is run when it did); else, or
// when SDL could not, the tool runs on the clipboard's own thread (one job at a time, in the order given). Off SDL's
// thread, when no tool took it (none installed, Steam Deck Game Mode, a tool that failed) and the game has SDL, the
// text is kept for SDL's thread: SdlTurn copies it there at the window's next key, typed character or mouse event,
// within kSdlWaitMs (a newer copy drops it: an old code never goes over a new one). The result is taken later with
// Take(ticket) (Done::way says which way took it). `keep` false: nobody asks, the result is not kept.
std::uint64_t CopyLater(std::string text, bool keep = true);
// How long a copy no tool took waits for SDL's thread (a player who only uses the pad gives it no event).
inline constexpr int kSdlWaitMs = 60000;
// SDL's thread's turn (hos_coop_key / hos_coop_char / hos_coop_mouse, with an OnSdlThread alive): the copies kept for
// it (CopyLater) are put on SDL's clipboard now. Nothing elsewhere. Takes no co-op lock.
void SdlTurn();
// The same turn from hos_coop_keys_taken, when the caller is the process's main thread: Longshot's window loop
// (Linux: main() -> hos_display_loop, the game on a thread of its own) asks hos_coop_keys_taken once each loop turn,
// after its events, at most 4 ms apart (patches-v4 0041, host/posix/display_sdl.c), so a kept copy gets SDL's clipboard
// within a frame without a key: the Multiplayer tab is in Longshot's menu, which gets every key and the mouse, and a pad
// player gives the window no event the module sees (auto-642ed57c: the code never copied, through no way). Cheap when no
// copy is kept (one atomic read); other threads never turn.
void MainThreadTurn();
// The tools' paste (as Paste, without SDL's clipboard: that one is read now with PasteNow), off the calling thread.
std::uint64_t PasteLater();
// SDL's clipboard when this is SDL's thread (OnSdlThread) and it has text (trimmed as Paste); else nothing, at once.
std::optional<std::string> PasteNow();
// A job's result once it is done (and then forgotten); nothing while it runs. Copy: `ok`. Paste: `text`, as Paste.
std::optional<Done> Take(std::uint64_t ticket);

// What Paste gives back, at most: above the longest setting a paste goes into (coop_pause_files.h
// kMaxClipboardChars, row 447; 4096 before).
inline constexpr std::size_t kMaxPasteBytes = 128 * 1024;

// The clipboard's text: at most kMaxPasteBytes (at most 160 KiB is read from the tool, what was read stands),
// trailing line ends dropped. The tool is Wayland's (with $WAYLAND_DISPLAY), else xclip, else xsel (with
// $DISPLAY), each at most 2 s (`timeout`, when there is one). A tool that is there is believed even when it
// fails or is stopped: an empty clipboard makes wl-paste and xclip exit 1, and that is "" (empty). Nothing
// (std::nullopt) only when this desktop has none of the tools (or the tool could not be started).
std::optional<std::string> Paste();

// (on SDL's thread, OnSdlThread: SDL's clipboard first, PickPaste)

// A function of the game's SDL by name (SDL3's library, else SDL2's, as the game loaded it: Longshot loads it
// RTLD_LOCAL, so dlsym(RTLD_DEFAULT) never finds it); nullptr without SDL or without that function.
void* GameSdl(const char* name);
// Which SDL the game loaded (GameSdl's): 3, 2, or 0 (none).
int GameSdlMajor();

// Tests: SDL's clipboard copy in place of the game's SDL (nullptr: the game's again). The function gives std::nullopt
// for "no SDL", else whether SDL took the text.
using SdlCopyFn = std::optional<bool> (*)(const std::string& text);
void SetSdlCopyForTest(SdlCopyFn fn);

// While one lives, the calling thread is SDL's own: the game window's event loop, where Longshot hands the module
// its keys (hos_coop_key / hos_coop_char) on Linux. SDL's clipboard is read only there (SDL wants the window's
// thread): there Paste tries SDL first. Nested ones are fine.
class OnSdlThread {
public:
    OnSdlThread();
    ~OnSdlThread();
    OnSdlThread(const OnSdlThread&) = delete;
    OnSdlThread& operator=(const OnSdlThread&) = delete;

private:
    bool was_;
};

// What a paste gives: SDL's text when it has some (std::nullopt: SDL not read or not there); else the tools'
// (`tools`, asked only then); else SDL's "" (SDL answers "" for an empty clipboard and for one it cannot read,
// so a tool's answer wins over it). Nothing only when neither could read a clipboard.
std::optional<std::string> PickPaste(const std::optional<std::string>& sdl,
                                     const std::function<std::optional<std::string>()>& tools);

}  // namespace CoopClipboard
