// SPDX-License-Identifier: GPL-3.0-or-later
// A settings file written whole (a new file beside it, then moved over the old one), saying why when it could not be
// (fix-settings-write-fail-0143: players saw "A settings file could not be written." with no file and no reason in the
// log). The move is tried again for a short while when another program has the file open (a virus scanner, a synced
// folder, another game of this PC reading it): Windows refuses a move over a file open without delete sharing.
#pragma once

#include <filesystem>
#include <functional>
#include <string>

namespace CoopFileWrite {

// Why a write failed: the file's name (never its folder: logs leave the PC), the step and the system's error.
struct Failure {
    std::string file;     // "coop-options.ini"
    std::string step;     // "open", "write" or "move"
    int code = 0;         // the system's error number (Windows: GetLastError's; else errno)
    std::string message;  // its text (ASCII only)
    // "coop-options.ini (move: error 5, Access is denied.)"
    std::string Text() const;
};

// How long a refused move (or open of the new file) is tried again: kTries tries kWaitMs apart (~200 ms in all).
inline constexpr int kTries = 8;
inline constexpr int kWaitMs = 25;

// `text` written to `p`: `p` + ".new" (a leftover one replaced, a read-only one too), then moved over `p` (a read-only
// `p` made writable first: these are the game's own files). False with *why (when given) when it could not be.
bool WriteWhole(const std::filesystem::path& p, const std::string& text, Failure* why = nullptr);

// Tests: called instead of the kWaitMs sleep between two tries; {} = the sleep again. The game never sets it.
void SetWaitForTest(std::function<void()> wait);

}  // namespace CoopFileWrite
