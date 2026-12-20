// SPDX-License-Identifier: GPL-3.0-or-later
//
// Emotes and pings: /emote <name>, or the name alone (/wave, /yes, /no, /look,
// /here, /wow) in chat. No emulator code here; coop_emote_game.cpp sends the
// message, coop_puppet.cpp plays it. Tested in tests/lichii/emote_test.cpp.
//
// What happens (docs/protocol.md "Emotes", EMOTE 615):
// 1. The sender types the command. Alone in the game, or too soon after the
//    last emote (kCooldownMs), it is refused with a chat notice and nothing
//    is sent. Otherwise EMOTE (the emote's id) goes to the server, which
//    relays it to everyone else like LINK_SOUND. It is never kept: a player
//    who joins later gets nothing.
// 2. A game that shows the sender's puppet holds the puppet on the emote's
//    AS command (the game's own animation, slot 0) for the
//    emote's hold time (Holds). The hold ends early when the sender's own
//    animation changes to another than the emote's (they moved or did
//    something), and at once when the sender leaves. The sender's own Link
//    plays the gesture too (4.), so their samples show it: the hold is kept
//    as long as they do.
// 3. A call (Def::heard: /here) also reaches every other game's chat, and
//    flies the caller's Navi up over their head for a few seconds where she
//    is shown (coop_emote_game.h TakeCalls, CoopFairy::Follower::Call), and
//    she says it (Def::navi, coop_emote_body.h).
// 4. On the sender's own screen: a chat notice, their own Link's gesture (if
//    he stands idle) and their own Navi's call (coop_emote_body.h). Alone:
//    nothing is sent or played.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "coop/protocol/messages/base.hpp"

namespace CoopEmote {

// One emote. The id is the number on the wire (never reused or renumbered).
struct Def {
    std::uint8_t id = 0;
    const char* name = "";      // the command: "wave" for /wave
    const char* alias = "";     // a second name, or ""
    const char* command = "";   // the game's AS command the puppet plays (slot 0)
    const char* navi = "";      // the game's sound the sender's Navi says (her own sound user), or "" for none
    std::uint32_t hold_ms = 0;  // how long the puppet is held on `command`
    const char* notice = "";    // our chat notice: "you wave"
    // What the other players read in the chat, after the sender's name ("calls: over here"), or "" for none. Only
    // a call has one: a gesture is seen on the puppet, a call must also reach a player who does not see it
    // (another room or place, or looking away).
    const char* heard = "";
};

std::span<const Def> Table();
const Def* ById(std::uint8_t id);
// Whole name or alias, any case; nothing for a name not in the table.
const Def* ByName(std::string_view name);

inline constexpr std::uint64_t kCooldownMs = 1500;  // one emote per player this often
inline constexpr std::uint32_t kMaxHoldMs = 6000;   // the longest hold, whatever the table says

// A chat line that is a command, not chat.
struct Command {
    enum class Kind : std::uint8_t { list, play, unknown };
    Kind kind = Kind::list;
    const Def* def = nullptr;  // play
    std::string name;          // unknown: what the player typed
};

// Nothing for text that is chat. "/emote" alone lists the names, "/emote wave" and "/wave" play one, "/emote x"
// is `unknown`. Any case, spaces around. Other commands' words ("/help", "/pvp", "/tp") are not taken.
std::optional<Command> Parse(std::string_view text);

// "emotes: /wave, /yes, /no, /look, /here, /wow"
std::string ListLine();

// The chat notice the other players get for `def` from the player called `name`: "Saria calls: over here". ""
// for an emote with nothing to read (Def::heard), and "Player <number>" stands in for an empty name.
std::string HeardLine(const Def& def, std::string_view name, std::uint8_t number);

// The sender's rule: one emote per kCooldownMs.
class Limiter {
public:
    bool Allow(std::uint64_t now_ms);

private:
    std::optional<std::uint64_t> last_ms_;
};

// The receiver's holds, one per player number (1 to kMaxPlayers). Under the caller's lock.
class Holds {
public:
    // EMOTE from `number`. False for an id the table lacks or a number out of range (ignored).
    bool Start(std::uint8_t number, std::uint8_t id, std::uint64_t now_ms);
    // Each frame, for a shown puppet: `sampled` is the animation command the sender's samples show now. The emote
    // to play instead, or nothing (no hold, run out, or the sender's animation changed). The first call of a hold
    // takes `sampled` as the sender's animation at the start.
    const Def* Apply(std::uint8_t number, std::string_view sampled, std::uint64_t now_ms);
    void Clear(std::uint8_t number);
    void ClearAll();

private:
    struct Hold {
        const Def* def = nullptr;
        std::uint64_t until_ms = 0;
        std::uint64_t cap_ms = 0;  // the longest it lasts while the samples show the emote's own command
        bool shown = false;        // the samples show it (the sender's own Link plays it)
        bool base_known = false;
        std::string base;
    };
    std::array<Hold, std::size_t{coop::protocol::kMaxPlayers} + 1> holds_{};
};

} // namespace CoopEmote
