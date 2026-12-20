// SPDX-License-Identifier: GPL-3.0-or-later
// Each player's look of several parts (PLAYER_LOOK, docs/protocol.md "Looks";
// the parts: hookshot/src/coop_look.h). Our own goes out when the player
// changes it and again whenever someone joins or we connect again, so a late
// joiner has it; the others' are kept by player number for the puppets
// (docs/puppet.md, "The Link customizer").
#pragma once

#include <array>
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <vector>

#include "coop/protocol/messages/player.hpp"

namespace coop::host {
class Session;
}
namespace coop::net {
class Client;
struct Event;
}  // namespace coop::net

namespace CoopLookShare {

using Parts = std::vector<coop::protocol::LookPart>;

// Puppets in their own gear colours (docs/puppet.md, "Gear colours on the
// puppets"): the puppet pack has a pool of copies of every coloured item (its
// manifest's "copies", kMaxCopies at most: one per other player of a full
// game), each with texture files of its own, and one more, the neutral copy.
// Every player whose look arrives gets a copy of the pool, the lowest free one,
// gear colours or not (a look with none paints the copy in the game's own
// colours): a puppet in the game's own sword shares that model's blade switch
// with our own Link's and hid its blade whenever ours was put away
// (held-sword). With all taken (an older pack's smaller pool), the neutral copy
// until one is freed. Kept while the player stays; freed on leaving.
//
// The module paints a copy (it writes that copy's texture files in the
// player's look: a Job), says it is Done, and only then does the puppet wear
// it (CopyOf): the game loads the new files through its own file system when it
// makes the copy's pieces. A player's first look is painted into the copy they
// were given. A new look is painted into a second, free copy while the puppet
// keeps wearing its painted one; when that is Done the puppet moves to it and
// the old copy is freed (double buffered: never the game's colours in a small
// game). Only when every copy of the pool is worn (as many players as copies)
// does a new look go through the neutral copy: the puppet wears the neutral
// copy, its own is repainted after kCopyDwellMs and worn again.
inline constexpr std::size_t kMaxCopies = coop::protocol::kMaxPlayers - 1;
// After a copy is worn last, it is not painted again for this long: the puppet
// has time to move off it (the equip call makes new pieces, the game lets the
// old ones and their textures go).
inline constexpr std::uint64_t kCopyDwellMs = 5000;
// True when the look colours a part other than the tunic (part 0).
bool HasGear(const Parts& parts);
// Character Select (github.com/snaildev99/OoT-Character-Select): the character a player picked in that mod
// goes out with the look, as one more part. Its part number is one the colours do not use; its "colour" is
// kCharacterMark | the stored character number (the mod's saved Int CharacterMenu_SelectedCharacter: 0 is
// Link). A build that does not know the part passes it over, as any part it does not know, and the server
// relays it as it is. On arrival it is taken out of the parts (CharacterOf has it), so nothing that paints a
// look sees it.
inline constexpr std::uint8_t kCharacterPart = 63;
inline constexpr std::uint32_t kCharacterMark = 0x010000;
inline constexpr std::uint16_t kCharacterMax = 0x0FFF;
// That mod's Customize options for the picked character (hair, eye and clothing colours, gear shown or
// hidden) ride along the same way, as part kCustomPart: its "colour" is the six options, four bits each,
// in the order of kCustomFlags (the mod's GameData Ints that hold them). Sent only with a character and
// only when one of them is set; taken out of the parts on arrival (CustomOf has it).
inline constexpr std::uint8_t kCustomPart = 62;
// 0.11.9 (the owner: one customizer, co-op's own): the indexes of the mod's option Ints (kCustomFlags) the module sets
// back to 0, the model's own, from the values read: every one read and not 0. With all held at 0 the mod's code
// paints nothing of its own, and part 62 is never sent by a 0.11.9 game.
std::vector<std::size_t> OptionsToHold(const std::array<std::optional<std::int32_t>, 6>& values);
inline constexpr std::array<const char*, 6> kCustomFlags = {
    "CharacterMenu_CustomHair",    "CharacterMenu_CustomEyes",     "CharacterMenu_CustomGear",
    "CharacterMenu_CustomClothes", "CharacterMenu_CustomClothes2", "CharacterMenu_CustomClothes3"};

// The rules, with no network: what to send and when, what the others wear.
// Not thread-safe (the functions below guard it).
class Share {
public:
    // Our look changed: it goes out at the next chance.
    void Set(Parts parts);
    // Our picked character (0: Link, or no Character Select mod): when it changed, the look goes out again.
    void SetCharacter(std::uint16_t number);
    // Our Customize options for it (kCustomPart's 24 bits): when they changed, the look goes out again.
    void SetCustom(std::uint32_t options);
    // Player `number`'s Customize options: 0 until heard, and for none set.
    std::uint32_t CustomOf(std::uint8_t number) const;
    // Player `number`'s picked character: 0 until one is heard, and for Link.
    std::uint16_t CharacterOf(std::uint8_t number) const;
    // An event of the session: a join or a (re)connect sends ours again; a
    // PLAYER_LOOK is kept; a player who left is forgotten. True when this
    // changed what a player wears (for the log and the puppets).
    bool OnEvent(const coop::net::Event& event);
    // Our look to send now (once per change or join); nothing when none is
    // due or none was ever chosen.
    std::optional<coop::protocol::PlayerLook> TakeSend();
    // What player `number` wears: nothing heard yet.
    std::optional<Parts> Of(std::uint8_t number) const;
    // A copy to paint: `player` wears a look no copy of theirs is painted in.
    // `copy`: the copy they were given (their first look), or a second, free
    // one (a new look; the neutral copy meanwhile when none is free). None
    // within kCopyDwellMs of the last time a puppet wore it. `now_ms`: any
    // steady clock, the same as Done's.
    struct Job {
        std::size_t copy = 0;
        std::uint8_t player = 0;
        Parts parts;
        bool operator==(const Job&) const = default;
    };
    std::vector<Job> Jobs(std::uint64_t now_ms);
    void Done(const Job& job, std::uint64_t now_ms);
    // The copy player `number`'s puppet wears (1 to the pool's size): from the
    // moment it is theirs (row 198: before its first paint, the copy that paint
    // is for); nothing without one (no pool, all taken, or the moment a new look
    // goes through the neutral copy): the puppet wears the neutral copy.
    std::optional<std::size_t> CopyOf(std::uint8_t number) const;
    // The copies player `number` holds (the worn one, then one being painted).
    std::vector<std::size_t> CopiesOf(std::uint8_t number) const;
    // Copies are given only where the puppets' copies are painted (Hookshot's
    // module), `copies` of them (the pack's, kMaxCopies at most); 0: off, every
    // copy is freed.
    void EnableCopies(std::size_t copies);
    std::size_t Copies() const { return pool_; }

private:
    void Assign(std::uint8_t number);
    void Free(std::uint8_t number);

    std::optional<Parts> ours_;
    bool due_ = false;
    std::uint16_t character_ = 0;
    bool character_said_ = false;   // a character went out once: a look goes out without colours too
    std::map<std::uint8_t, Parts> theirs_;
    std::map<std::uint8_t, std::uint16_t> their_character_;
    std::uint32_t custom_ = 0;
    std::map<std::uint8_t, std::uint32_t> their_custom_;
    std::size_t pool_ = 0;   // copies in the pool (0: off)
    static constexpr std::uint64_t kUnknown = ~std::uint64_t{0};   // freed with no clock: Jobs' now
    struct Copy {
        std::uint8_t owner = 0;     // the player holding it (worn or being painted), 0 for none
        std::uint8_t player = 0;    // who it is painted for (0: nobody, or never painted)
        Parts parts;
        bool worn = false;          // a puppet may wear it: freed, it waits kCopyDwellMs before a paint
        std::uint64_t paint_ms = 0; // not painted or given before (kUnknown: freed, its dwell from the next Jobs)
    };
    struct Hold {
        std::size_t worn = 0;       // the copy the puppet wears (0: the neutral copy)
        std::size_t next = 0;       // the copy being painted for a new look (0: none)
    };
    std::array<Copy, kMaxCopies> copies_{};
    std::array<Hold, coop::protocol::kMaxPlayers + 1> holds_{};   // by player number
    std::size_t FreeCopy(std::uint64_t now_ms) const;   // a free copy out of its dwell, the lowest (0: none)
    std::size_t AnyFree() const;    // the lowest copy no player holds, in its dwell or not (0: none)
    void Release(std::size_t copy);   // no player holds it now
    void Wear(std::uint8_t number, std::size_t copy);
    void Fill();                    // give freed copies to players waiting on the neutral one
    std::uint64_t now_ms_ = 0;      // the last Jobs/Done clock (OnEvent has none)
};

// Which pick goes out (coop_hook reads the mod's saved Int twice a second): the character this game shows for its
// own player, the save's CharacterMenu_SelectedCharacter as it is now (1 to kCharacterMax; nothing, 0 or anything
// else: Link), on any save, the host's too. Row 327 (0.12.0): 0.11.9 to 0.12.0 sent a guest's own-save pick on the
// host's save (OwnPick, kept in coop-character.txt) while the guest's game showed the save's Int (the mod's code
// makes the player from it): after a join or any new load the others saw Link, or another character, where the
// guest saw its NPC. What the others see is now always what the player sees; a guest wanting its own character on
// the host's save picks it there (or by age, coop_char_ages.h, which writes the Int itself).
inline std::uint16_t PickShown(std::optional<std::int32_t> saved) {
    return saved && *saved > 0 && *saved <= int{kCharacterMax} ? static_cast<std::uint16_t>(*saved)
                                                                : std::uint16_t{0};
}

// The hook's one Share. Set: any thread. OnEvent: the network thread, with
// its client (sends at once). Frame: the game's thread, each frame. Of: any.
void Set(Parts parts);
void SetCharacter(std::uint16_t number);
std::uint16_t CharacterOf(std::uint8_t number);
void SetCustom(std::uint32_t options);
std::uint32_t CustomOf(std::uint8_t number);
void OnEvent(const coop::net::Event& event, coop::net::Client& client);
void Frame(coop::host::Session* session);
std::optional<Parts> Of(std::uint8_t number);
std::vector<Share::Job> Jobs(std::uint64_t now_ms);
void Done(const Share::Job& job, std::uint64_t now_ms);
std::optional<std::size_t> CopyOf(std::uint8_t number);
void EnableCopies(std::size_t copies);

}  // namespace CoopLookShare
