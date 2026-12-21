// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_puppet_flame.h"

#include <array>
#include <cstring>

#include "coop_puppet.h"
#include "coop_puppet_sound.h"

namespace CoopPuppetFlame {

static_assert(block::kText >= CoopPuppet::block::kHeadOwnerEu + 8);
static_assert(block::kEnd <= CoopPuppet::block::kSize);
static_assert(sizeof(kStartKey) <= block::kTextCapacity && sizeof(kFireKey) <= block::kTextCapacity);
static_assert(sizeof(kLookFrost) <= block::kTextCapacity && sizeof(kLookFlame) <= block::kTextCapacity &&
              sizeof(kLookStorm) <= block::kTextCapacity && sizeof(kLookEdge) <= block::kTextCapacity &&
              sizeof(kLookPowder) <= block::kTextCapacity);
static_assert(block::kLookText + block::kTextCapacity == block::kLookAsset && block::kLookAsset + 8 == block::kLookHandle &&
              block::kLookHandle + 0x10 == block::kLookEnd);
static_assert(block::kLookEnd <= CoopPuppet::block::kSize);

namespace {

namespace pa = CoopPuppet::addr;
namespace sa = CoopPuppetSound::addr;

constexpr std::uint32_t kGoneFirst = 7;  // actor states 7 to 11: being deleted, gone
constexpr std::uint32_t kGoneLast = 11;
constexpr unsigned kMaxNotes = 6;

template <typename T>
bool Read(CoopPuppet::Guest& guest, std::uint64_t address, T& out) {
    return address != 0 && guest.Read(address, &out, sizeof(out));
}

std::uint64_t EffectUser(CoopPuppet::Guest& guest, std::uint64_t actor) {
    std::uint64_t parts = 0, xlink = 0, user = 0;
    if (!Read(guest, actor + sa::kActorParts, parts) || parts == 0 ||
        !Read(guest, parts + sa::kPartsXLink, xlink) || xlink == 0 ||
        !Read(guest, xlink + sa::kXLinkEffectUser, user)) {
        return 0;
    }
    return user;
}

// The lowest slot whose bit is in both, with a piece there; -1 none.
int WantedSlot(std::uint8_t lit, std::uint8_t drawn, CoopPuppet::Guest& guest, std::uint64_t puppet) {
    const unsigned both = lit & drawn;
    for (int i = 0; i < 8; ++i) {
        if ((both & (1u << i)) != 0 && PieceIn(guest, puppet, i) != 0) {
            return i;
        }
    }
    return -1;
}

bool PutKey(CoopPuppet::Guest& guest, std::uint64_t at, const char* key) {
    std::array<char, block::kTextCapacity> text{};
    std::strncpy(text.data(), key, text.size() - 1);
    return guest.Write(at, text.data(), text.size());
}

bool FreshHandle(CoopPuppet::Guest& guest, std::uint64_t at) {
    // As the AI nodes start theirs: u8 0xff, u16 0xffff at +2, the rest 0.
    std::array<std::uint8_t, 0x10> h{};
    h[0] = 0xff;
    h[2] = 0xff;
    h[3] = 0xff;
    return guest.Write(at, h.data(), h.size());
}

void Note(State& s, const std::function<void(const std::string&)>& say, const std::string& line) {
    if (s.notes < kMaxNotes) {
        ++s.notes;
        say(line);
    }
}

}  // namespace

std::uint64_t PieceIn(CoopPuppet::Guest& guest, std::uint64_t puppet, int slot) {
    if (slot < 0 || slot >= 8) {
        return 0;
    }
    std::uint64_t parts = 0, eu = 0, holder = 0, piece = 0;
    std::uint32_t id = 0, holder_id = 0, state = 0;
    if (!Read(guest, puppet + pa::kActorParts, parts) || parts == 0 ||
        !Read(guest, parts + pa::kPartsEquipmentUser, eu) || eu == 0) {
        return 0;
    }
    const std::uint64_t at = eu + pa::kEquipSlots + pa::kEquipSlotStride * static_cast<std::uint64_t>(slot);
    if (!Read(guest, at + pa::kEquipSlotId, id) || id == 0xFFFFFFFFu ||
        !Read(guest, at + pa::kEquipSlotHolder, holder) || holder == 0 ||
        !Read(guest, holder + pa::kHolderId, holder_id) || holder_id != id ||
        !Read(guest, holder + pa::kHolderActor, piece) || piece == 0 ||
        !Read(guest, piece + pa::kActorState, state) || (state >= kGoneFirst && state <= kGoneLast)) {
        return 0;
    }
    return piece;
}

namespace {

struct KeyRoom {
    std::uint64_t text, asset, handle;
};

KeyRoom RoomOf(const State& s) {
    return s.look ? KeyRoom{block::kLookText, block::kLookAsset, block::kLookHandle}
                  : KeyRoom{block::kText, block::kAsset, block::kHandle};
}

const char* What(const State& s) {
    return s.look ? " look: " : " flame: ";
}

// One state's next call: `want` is the slot whose piece should play `key` (-1 none), with `start_key` (the flash,
// nullptr none) first. A state playing another key, or on another slot, is put out first; the new one starts on the
// step after.
std::optional<CoopPuppet::Call> Advance(State& s, int want, const char* start_key, const char* key,
                                        CoopPuppet::Guest& guest, std::uint64_t main_base, std::uint64_t puppet,
                                        std::uint64_t block, const std::string& who,
                                        const std::function<void(const std::string&)>& say) {
    if (s.pending != State::Step::none || puppet == 0 || block == 0) {
        return std::nullopt;
    }
    const KeyRoom room = RoomOf(s);
    // The piece it burns on (or was starting on) still there? A piece made
    // again (an age change, the gear re-worn) or taken off took its effects
    // with it; the new one starts unlit.
    if ((s.on || s.next != State::Step::none) && PieceIn(guest, puppet, s.slot) != s.actor) {
        if (s.on) {
            say(who + What(s) + (s.look ? std::string("the piece wearing it is gone or made again; its look went with it")
                                        : std::string("the burning piece is gone or made again; its flame went with it")));
        }
        s.on = false;
        s.next = State::Step::none;
        s.actor = 0;
        s.slot = -1;
        s.key = nullptr;
    }
    if (s.next == State::Step::none) {
        if (s.on && (want != s.slot || key != s.key)) {
            s.next = State::Step::find;  // put out: their stick went out, is put away, or wears another look now
        } else if (!s.on && want >= 0 && key != nullptr) {
            const std::uint64_t piece = PieceIn(guest, puppet, want);
            if (piece == s.refused && key == s.refused_key) {
                return std::nullopt;
            }
            s.slot = want;
            s.actor = piece;
            s.key = key;
            s.next = start_key != nullptr ? State::Step::start_search : State::Step::fire_search;
        } else {
            return std::nullopt;  // burning as wanted, or nothing to burn
        }
    }
    const std::uint64_t user = EffectUser(guest, s.actor);
    std::uint64_t resource = 0, accessor = 0;
    if (user == 0 || !Read(guest, user + sa::kUserResource, resource) || resource == 0 ||
        !Read(guest, resource + sa::kResourceAccessor, accessor) || accessor == 0) {
        Note(s, say, who + What(s) + "the piece " + std::to_string(s.actor) + " has no effect user yet");
        if (!s.on) {
            s.next = State::Step::none;  // asked again next frame
        }
        return std::nullopt;
    }
    CoopPuppet::Call c;
    switch (s.next) {
    case State::Step::start_search:
    case State::Step::fire_search: {
        const char* text = s.next == State::Step::start_search ? start_key : s.key;
        const std::uint64_t zero = 0;
        if (text == nullptr || !PutKey(guest, block + room.text, text) ||
            !guest.Write(block + room.asset, &zero, sizeof zero)) {
            return std::nullopt;
        }
        c.function = main_base + sa::kSearchAsset;
        c.x[0] = accessor;
        c.x[1] = block + room.asset;
        c.x[2] = block + room.text;
        break;
    }
    case State::Step::start_emit:
    case State::Step::fire_emit:
        if (!FreshHandle(guest, block + room.handle)) {
            return std::nullopt;
        }
        c.function = main_base + sa::kEmit;
        c.x[0] = user;
        c.x[1] = block + room.asset;
        c.x[2] = block + room.handle;
        c.x[3] = 0;
        break;
    case State::Step::find:
        if (s.key == nullptr || !PutKey(guest, block + room.text, s.key) || !FreshHandle(guest, block + room.handle)) {
            return std::nullopt;
        }
        c.function = main_base + addr::kFindPlaying;
        c.x[0] = user;
        c.x[1] = block + room.handle;
        c.x[2] = block + room.text;
        break;
    case State::Step::kill:
        c.function = main_base + addr::kKill;
        c.x[0] = block + room.handle;
        break;
    case State::Step::none:
        return std::nullopt;
    }
    s.pending = s.next;
    s.next = State::Step::none;
    return c;
}

// The step after one that wrote the shared room (the asset found, the handle filled): no other state may write it
// before this one has used it.
bool HoldsRoom(const State& s) {
    return s.next == State::Step::start_emit || s.next == State::Step::fire_emit || s.next == State::Step::kill;
}

int LookWanted(const char* key, std::uint8_t drawn, bool shown, int slot, CoopPuppet::Guest& guest,
               std::uint64_t puppet) {
    if (!shown || (drawn & (1u << slot)) == 0 || key == nullptr) return -1;
    return PieceIn(guest, puppet, slot) != 0 ? slot : -1;
}

State* PendingLook(Looks& l) {
    for (State& s : l.slots) {
        if (s.pending != State::Step::none) return &s;
    }
    return nullptr;
}

}  // namespace

std::optional<CoopPuppet::Call> Next(State& s, std::uint8_t lit, std::uint8_t drawn, bool shown,
                                     CoopPuppet::Guest& guest, std::uint64_t main_base,
                                     std::uint64_t puppet, std::uint64_t block, const std::string& who,
                                     const std::function<void(const std::string&)>& say) {
    if (s.pending != State::Step::none || puppet == 0 || block == 0) {
        return std::nullopt;
    }
    const int want = shown ? WantedSlot(lit, drawn, guest, puppet) : -1;
    return Advance(s, want, kStartKey, kFireKey, guest, main_base, puppet, block, who, say);
}

std::optional<CoopPuppet::Call> NextLooks(Looks& l, std::uint32_t look, std::uint8_t drawn, bool shown,
                                          CoopPuppet::Guest& guest, std::uint64_t main_base,
                                          std::uint64_t puppet, std::uint64_t block, const std::string& who,
                                          const std::function<void(const std::string&)>& say) {
    if (PendingLook(l) != nullptr || puppet == 0 || block == 0) {
        return std::nullopt;
    }
    // (each slot's element, Edge and Powder keys stack: a state of its own per kind, started / killed alone)
    for (int j = 0; j < kLookSlots * kLookKinds; ++j) {
        State& s = l.slots[static_cast<std::size_t>(j)];
        if (HoldsRoom(s)) {
            const int i = j / kLookKinds;
            const char* key = LookKey(look, i, j % kLookKinds);
            return Advance(s, LookWanted(key, drawn, shown, i, guest, puppet), nullptr, key, guest, main_base, puppet,
                           block, who, say);
        }
    }
    for (int j = 0; j < kLookSlots * kLookKinds; ++j) {
        State& s = l.slots[static_cast<std::size_t>(j)];
        const int i = j / kLookKinds;
        const char* key = LookKey(look, i, j % kLookKinds);
        if (key == nullptr && !s.on && s.next == State::Step::none) continue;  // nothing there, nothing to do
        if (auto c = Advance(s, LookWanted(key, drawn, shown, i, guest, puppet), nullptr, key, guest, main_base,
                             puppet, block, who, say)) {
            return c;
        }
    }
    return std::nullopt;
}

void Finish(State& s, std::uint64_t result, const std::string& who,
            const std::function<void(const std::string&)>& say) {
    const bool found = (result & 1) != 0;
    const State::Step done = s.pending;
    s.pending = State::Step::none;
    const std::string key = s.key != nullptr ? s.key : "";
    switch (done) {
    case State::Step::start_search:
        // No flash key on this piece: the flame alone.
        s.next = found ? State::Step::start_emit : State::Step::fire_search;
        break;
    case State::Step::start_emit:
        s.next = State::Step::fire_search;
        break;
    case State::Step::fire_search:
        if (found) {
            s.next = State::Step::fire_emit;
        } else {
            if (s.look) {
                // design-trial-weapon-looks-0144 4.4: key missing (an old pack, a mod replaced ELink2): refused once.
                Note(s, say, who + " look: their piece wears '" + key + "', but the puppet's (slot " +
                                 std::to_string(s.slot) + ") effect user has no such key (an old pack, or another " +
                                 "ELink2); left bare, not asked again");
            } else {
                Note(s, say, who + " flame: their piece is lit, but the puppet's has no '" + kFireKey +
                                 "' effect; left unlit");
            }
            s.refused = s.actor;
            s.refused_key = s.key;
            s.actor = 0;
            s.slot = -1;
            s.key = nullptr;
        }
        break;
    case State::Step::fire_emit:
        s.on = true;
        if (s.look) {
            say(who + " look: their piece (slot " + std::to_string(s.slot) + ") wears the pack's '" + key +
                "' on its own effect user (a picture only)");
        } else {
            say(who + " flame: their stick burns; the puppet's (slot " + std::to_string(s.slot) +
                ") shows the game's '" + kFireKey + "' (a picture only: no chemistry, no fire in this world)");
        }
        break;
    case State::Step::find:
        if (found) {
            s.next = State::Step::kill;
        } else {
            s.on = false;  // nothing of it plays any more (the game ended it)
            say(who + What(s) + "put out (it had already ended)");
            s.actor = 0;
            s.slot = -1;
            s.key = nullptr;
        }
        break;
    case State::Step::kill:
        s.on = false;
        say(who + What(s) + (s.look ? "'" + key + "' taken off (the game's own kill, as OneShotXLinkFadeByKey)"
                                    : std::string("put out (the game's own kill, as OneShotXLinkFadeByKey)")));
        s.actor = 0;
        s.slot = -1;
        s.key = nullptr;
        break;
    case State::Step::none:
        break;
    }
}

void Dropped(State& s) {
    if (s.pending != State::Step::none) {
        s.next = s.pending;
        s.pending = State::Step::none;
    }
}

void Forget(State& s) {
    const unsigned notes = s.notes;
    const bool look = s.look;
    s = State{};
    s.notes = notes;
    s.look = look;
}

void FinishLooks(Looks& l, std::uint64_t result, const std::string& who,
                 const std::function<void(const std::string&)>& say) {
    if (State* s = PendingLook(l)) Finish(*s, result, who, say);
}

void DroppedLooks(Looks& l) {
    if (State* s = PendingLook(l)) Dropped(*s);
}

void ForgetLooks(Looks& l) {
    for (State& s : l.slots) Forget(s);
}

bool LooksBusy(const Looks& l) {
    for (const State& s : l.slots) {
        if (s.on || s.next != State::Step::none || s.pending != State::Step::none) return true;
    }
    return false;
}

}  // namespace CoopPuppetFlame
