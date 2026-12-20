// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_puppet_sound.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>

#include "coop/protocol/messages/player.hpp"
#include "coop_ocarina_sound.h"
#include "coop_puppet.h"

namespace CoopPuppetSound {

namespace {

template <typename T>
bool Read(CoopPuppet::Guest& guest, std::uint64_t address, T& out) {
    return address != 0 && guest.Read(address, &out, sizeof(out));
}

std::uint64_t Pointer(CoopPuppet::Guest& guest, std::uint64_t address) {
    std::uint64_t value = 0;
    return Read(guest, address, value) ? value : 0;
}

std::string Text(CoopPuppet::Guest& guest, std::uint64_t address) {
    if (address == 0) {
        return {};
    }
    std::array<char, 65> buf{};
    if (!guest.Read(address, buf.data(), buf.size() - 1)) {
        return {};
    }
    std::string out;
    for (const char c : buf) {
        if (c == '\0') {
            return out;
        }
        if (c < 0x20 || c > 0x7e) {
            return {};
        }
        out += c;
    }
    return {};  // not ended within 64
}

std::string Hex(std::uint64_t v) {
    char buf[24];
    std::snprintf(buf, sizeof(buf), "0x%llx", static_cast<unsigned long long>(v));
    return buf;
}

// The resource's asset accessor of a user; 0 when it has none.
std::uint64_t Accessor(CoopPuppet::Guest& guest, std::uint64_t user) {
    const std::uint64_t resource = Pointer(guest, user + addr::kUserResource);
    return resource != 0 ? Pointer(guest, resource + addr::kResourceAccessor) : 0;
}

} // namespace

std::string UserName(CoopPuppet::Guest& guest, std::uint64_t user) {
    const std::uint64_t resource = user != 0 ? Pointer(guest, user + addr::kUserResource) : 0;
    return resource != 0 ? Text(guest, Pointer(guest, resource + addr::kResourceName)) : std::string();
}

// Looks like a sound user: its event list (Playing) runs from its first link back to its
// head, and it is not an effect user. A field that only holds the resource pointer does not.
bool LooksLikeUser(CoopPuppet::Guest& guest, std::uint64_t user) {
    std::uint32_t flags = 0;
    std::int32_t offset = 0;
    if (!Read(guest, user + addr::kUserFlags, flags) || (flags & addr::kUserFlagEffect) != 0 ||
        !Read(guest, user + addr::kUserLinkOffset, offset) || offset < 0 || offset > 0x400) {
        return false;
    }
    const std::uint64_t head = user + addr::kUserEvents;
    std::uint64_t link = Pointer(guest, user + addr::kUserFirstLink);
    for (int i = 0; i <= kMaxEvents; ++i) {
        if (link == head) {
            return true;
        }
        if (link == 0) {
            return false;
        }
        link = Pointer(guest, link + addr::kLinkNext);
    }
    return false;
}

std::uint64_t FindUser(CoopPuppet::Guest& guest, std::uint64_t from, const std::string& name,
                       std::uint64_t* link) {
    if (from == 0) {
        return 0;
    }
    for (std::uint64_t off = 0; off < kUserScan; off += 8) {
        const std::uint64_t head = from + off;
        std::uint64_t node = Pointer(guest, head);
        for (int i = 0; node != 0 && node != head && i < kListSteps; ++i) {
            if (node > off) {
                const std::uint64_t user = node - off;
                if (user != from && Accessor(guest, user) != 0 && UserName(guest, user) == name &&
                    LooksLikeUser(guest, user)) {
                    if (link != nullptr) {
                        *link = off;
                    }
                    return user;
                }
            }
            node = Pointer(guest, node);
        }
    }
    return 0;
}

std::uint64_t SoundRoot(CoopPuppet::Guest& guest, std::uint64_t main_base) {
    const std::uint64_t got = main_base != 0 ? Pointer(guest, main_base + addr::kSoundRootGot) : 0;
    return got != 0 ? Pointer(guest, got) : 0;
}

std::uint64_t SLinkSystem(CoopPuppet::Guest& guest, std::uint64_t main_base) {
    const std::uint64_t root = SoundRoot(guest, main_base);
    return root != 0 ? Pointer(guest, root + addr::kRootSLinkSystem) : 0;
}

std::uint64_t FindUserInModules(CoopPuppet::Guest& guest, std::uint64_t root,
                                const std::string& name, std::string* how) {
    if (root == 0) {
        return 0;
    }
    for (std::uint64_t off = 0; off + 16 <= kSystemScan; off += 8) {
        std::int32_t count = 0;
        std::int32_t capacity = 0;
        if (!Read(guest, root + off, count) || !Read(guest, root + off + 4, capacity) ||
            count <= 0 || count > capacity || capacity > 8192) {
            continue;
        }
        const std::uint64_t data = Pointer(guest, root + off + 8);
        for (std::int32_t i = 0; data != 0 && i < count; ++i) {
            const std::uint64_t module = Pointer(guest, data + 8 * static_cast<std::uint64_t>(i));
            for (std::uint64_t field = 0; module != 0 && field < kModuleScan; field += 8) {
                const std::uint64_t user = Pointer(guest, module + field);
                if (user != 0 && Accessor(guest, user) != 0 && UserName(guest, user) == name &&
                    LooksLikeUser(guest, user)) {
                    if (how != nullptr) {
                        *how = "module " + std::to_string(i) + " of the array at root +" + Hex(off) +
                               ", field +" + Hex(field);
                    }
                    return user;
                }
            }
        }
    }
    return 0;
}

std::uint64_t FindOcarinaModule(CoopPuppet::Guest& guest, std::uint64_t main_base,
                                std::uint64_t root, std::string* how) {
    if (main_base == 0 || root == 0) {
        return 0;
    }
    const std::uint64_t got = Pointer(guest, main_base + addr::kOcarinaModuleVtableGot);
    if (got == 0) {
        return 0;
    }
    const std::uint64_t vtable = got + 0x10;
    const auto is = [&](std::uint64_t p) { return p != 0 && Pointer(guest, p) == vtable; };
    // In `object`'s first kRootScan bytes: a field pointing at it, or an array holding it.
    const auto look = [&](std::uint64_t object, std::string& where) -> std::uint64_t {
        for (std::uint64_t off = 0; off < kRootScan; off += 8) {
            const std::uint64_t p = Pointer(guest, object + off);
            if (is(p)) {
                where = "+" + Hex(off);
                return p;
            }
            std::int32_t count = 0;
            std::int32_t capacity = 0;
            if (!Read(guest, object + off, count) || !Read(guest, object + off + 4, capacity) ||
                count <= 0 || count > capacity || capacity > 1024) {
                continue;
            }
            const std::uint64_t data = Pointer(guest, object + off + 8);
            for (std::int32_t i = 0; data != 0 && i < count; ++i) {
                const std::uint64_t m = Pointer(guest, data + 8 * static_cast<std::uint64_t>(i));
                if (is(m)) {
                    where = "array +" + Hex(off) + " [" + std::to_string(i) + "]";
                    return m;
                }
            }
        }
        return 0;
    };
    std::string where;
    if (const std::uint64_t m = look(root, where); m != 0) {
        if (how != nullptr) {
            *how = "root " + where;
        }
        return m;
    }
    for (std::uint64_t off = 0; off < kRootScan; off += 8) {
        const std::uint64_t child = Pointer(guest, root + off);
        if (child == 0 || child == root || (child & 7) != 0) {
            continue;
        }
        if (const std::uint64_t m = look(child, where); m != 0) {
            if (how != nullptr) {
                *how = "root +" + Hex(off) + " -> " + where;
            }
            return m;
        }
    }
    return 0;
}

static std::string Words(CoopPuppet::Guest& guest, std::uint64_t at, std::uint64_t size) {
    std::string out;
    for (std::uint64_t off = 0; off < size; off += 8) {
        out += (off == 0 ? "" : " ") + Hex(Pointer(guest, at + off));
    }
    return out;
}

// For each pointer field in `at`'s first 0x80 bytes: the text at [p + 0x10] or at p (a
// resource's or a string's name), as " +off 'text'".
static std::string Names(CoopPuppet::Guest& guest, std::uint64_t at) {
    std::string out;
    for (std::uint64_t off = 0; at != 0 && off < 0x80; off += 8) {
        const std::uint64_t p = Pointer(guest, at + off);
        if (p == 0 || (p & 7) != 0) {
            continue;
        }
        std::string t = Text(guest, Pointer(guest, p + 0x10));
        if (t.size() < 3) {
            t = Text(guest, p);
        }
        if (t.size() >= 3) {
            out += " +" + Hex(off) + " '" + t + "'";
        }
    }
    return out;
}

std::string DescribeModule(CoopPuppet::Guest& guest, std::uint64_t module) {
    const std::uint64_t user = Pointer(guest, module + addr::kModuleUser);
    std::uint32_t flags = 0;
    Read(guest, user + addr::kUserFlags, flags);
    const std::uint64_t back = Pointer(guest, user + addr::kUserModuleBack);
    const std::uint64_t inner = user != 0 ? Pointer(guest, user + addr::kModuleUserInner) : 0;
    return "module " + Hex(module) + ", user +0x40 " + Hex(user) + " '" + UserName(guest, user) +
           "' accessor " + Hex(user != 0 ? Accessor(guest, user) : 0) + " flags " + Hex(flags) +
           (user != 0 && LooksLikeUser(guest, user) ? " passes" : " fails") +
           " the user check, back link " + (back == module + 0x38 ? "ok" : Hex(back)) +
           ", its +0x8 " + Hex(inner) + " '" + (inner != 0 ? UserName(guest, inner) : std::string()) +
           "' accessor " + Hex(inner != 0 ? Accessor(guest, inner) : 0) +
           (inner != 0 && LooksLikeUser(guest, inner) ? " passes" : " fails") + " the user check" +
           (user != 0 ? ", user words " + Words(guest, user, 0x80) + Names(guest, user) +
                            ", +0x20 words " + Words(guest, Pointer(guest, user + 0x20), 0x80) +
                            Names(guest, Pointer(guest, user + 0x20))
                      : std::string());
}

std::uint64_t OcarinaModuleUser(CoopPuppet::Guest& guest, std::uint64_t module, std::string* field) {
    const auto is = [&](std::uint64_t user) {
        return user != 0 && Accessor(guest, user) != 0 && UserName(guest, user) == kOcarinaUser &&
               LooksLikeUser(guest, user);
    };
    const std::uint64_t held = module != 0 ? Pointer(guest, module + addr::kModuleUser) : 0;
    if (is(held)) {
        if (field != nullptr) {
            *field = "+0x40";
        }
        return held;
    }
    const std::uint64_t inner = held != 0 ? Pointer(guest, held + addr::kModuleUserInner) : 0;
    if (is(inner)) {
        if (field != nullptr) {
            *field = "+0x40 -> +0x8";
        }
        return inner;
    }
    return 0;
}

bool StillOcarinaUser(CoopPuppet::Guest& guest, std::uint64_t main_base, std::uint64_t user,
                      std::uint64_t module) {
    if (user == 0 || Accessor(guest, user) == 0 || UserName(guest, user) != kOcarinaUser ||
        !LooksLikeUser(guest, user)) {
        return false;
    }
    if (module == 0) {
        return true;
    }
    const std::uint64_t got = Pointer(guest, main_base + addr::kOcarinaModuleVtableGot);
    return got != 0 && Pointer(guest, module) == got + 0x10 && OcarinaModuleUser(guest, module) == user;
}

std::uint64_t FindUserInSystem(CoopPuppet::Guest& guest, std::uint64_t system,
                               const std::string& name, std::string* how) {
    if (system == 0) {
        return 0;
    }
    const auto is = [&](std::uint64_t user) {
        return user != 0 && Accessor(guest, user) != 0 && UserName(guest, user) == name &&
               LooksLikeUser(guest, user);
    };
    // Pointer arrays.
    for (std::uint64_t off = 0; off + 16 <= kSystemScan; off += 8) {
        std::int32_t count = 0;
        std::int32_t capacity = 0;
        if (!Read(guest, system + off, count) || !Read(guest, system + off + 4, capacity) ||
            count <= 0 || count > capacity || capacity > 8192) {
            continue;
        }
        const std::uint64_t data = Pointer(guest, system + off + 8);
        for (std::int32_t i = 0; data != 0 && i < count; ++i) {
            const std::uint64_t user = Pointer(guest, data + 8 * static_cast<std::uint64_t>(i));
            if (is(user)) {
                if (how != nullptr) {
                    *how = "array at system +" + Hex(off) + " [" + std::to_string(i) + "]";
                }
                return user;
            }
        }
    }
    // Circular lists, the link anywhere in the user's first kUserScan bytes.
    for (std::uint64_t off = 0; off < kSystemScan; off += 8) {
        const std::uint64_t head = system + off;
        std::uint64_t node = Pointer(guest, head);
        for (int i = 0; node != 0 && node != head && i < kSystemListSteps; ++i) {
            for (std::uint64_t link = 0; link < kUserScan && link <= node; link += 8) {
                if (is(node - link)) {
                    if (how != nullptr) {
                        *how = "list at system +" + Hex(off) + ", link +" + Hex(link);
                    }
                    return node - link;
                }
            }
            node = Pointer(guest, node);
        }
    }
    return 0;
}

std::uint64_t SoundUser(CoopPuppet::Guest& guest, std::uint64_t actor) {
    const std::uint64_t parts = Pointer(guest, actor + addr::kActorParts);
    const std::uint64_t xlink = parts != 0 ? Pointer(guest, parts + addr::kPartsXLink) : 0;
    return xlink != 0 ? Pointer(guest, xlink + addr::kXLinkSoundUser) : 0;
}

std::uint64_t EffectUser(CoopPuppet::Guest& guest, std::uint64_t actor) {
    const std::uint64_t parts = Pointer(guest, actor + addr::kActorParts);
    const std::uint64_t xlink = parts != 0 ? Pointer(guest, parts + addr::kPartsXLink) : 0;
    return xlink != 0 ? Pointer(guest, xlink + addr::kXLinkEffectUser) : 0;
}

void Reset(State& state) {
    state.sounding = 0;
    state.phase = 0.0f;
    state.pitch_ms = 0;
    state.pitched = false;
    state.step = State::Step::none;
    state.pending = State::Step::none;
    state.user = 0;
    state.logged_user = 0;
    state.user_said = false;
    state.missing_said = false;
    state.ocarina_user = 0;
    state.ocarina_module = 0;
    state.ocarina_looked = false;
    state.module_said.clear();
    state.playing.clear();
    state.named_user = 0;
}

void MadeAgain(State& state) {
    state.actor = 0;       // Next: 'actor != state.actor' -> Reset, once no call is pending
    state.named_user = 0;  // LogPlaying: the new user's name is said even at the old address
}

std::uint64_t FindOcarinaUser(State& state, CoopPuppet::Guest& guest, std::uint64_t main_base, std::uint64_t own,
                              const std::string& who, const std::function<void(const std::string&)>& say) {
    const std::uint64_t user = own;
    // The notes are the game's "Ocarina" user's assets (issue 152): played on it
    // (not placed at the puppet: the game's own notes are not placed either).
    // A cached user is checked again first (review-ocarina-notes M1).
    if (state.ocarina_user != 0 &&
        !StillOcarinaUser(guest, main_base, state.ocarina_user, state.ocarina_module)) {
        say(who + ": the Ocarina sound user " + Hex(state.ocarina_user) +
            " is gone; looked for again");
        state.ocarina_user = 0;
        state.ocarina_module = 0;
        state.ocarina_looked = false;
        state.module_said.clear();
    }
    if (state.ocarina_looked && state.ocarina_user == 0) {
        // The module's user may get its resource later (first use on this game?): look
        // again on each note, saying the module line only when it changes.
        std::string where;
        const std::uint64_t module =
            FindOcarinaModule(guest, main_base, SoundRoot(guest, main_base), &where);
        if (module != 0) {
            const std::string line = who + ": Ocarina " + DescribeModule(guest, module) + " (" + where + ")";
            if (line != state.module_said) {
                state.module_said = line;
                say(line);
            }
        }
        std::string field;
        if (const std::uint64_t u = OcarinaModuleUser(guest, module, &field); u != 0) {
            state.ocarina_user = u;
            state.ocarina_module = module;
            say(who + ": Ocarina notes go to sound user " + Hex(u) + " '" + kOcarinaUser +
                "' (Ocarina module at " + where + ", field " + field + ", on a later note)");
        }
    }
    if (!state.ocarina_looked) {
        state.ocarina_looked = true;
        std::uint64_t off = 0;
        std::string how;
        const std::uint64_t system = SLinkSystem(guest, main_base);
        state.ocarina_user = FindUserInModules(guest, SoundRoot(guest, main_base), kOcarinaUser, &how);
        std::string no_module;
        if (state.ocarina_user == 0) {
            // The module by its vtable. Its +0x40 object is the Ocarina.bars bank's handle
            // (no name, must not be played on); the user the game emits its own notes on
            // is at that object's +0x8 (OcarinaModuleUser). Either is taken only if it is a
            // real SLink user named "Ocarina".
            std::string where;
            const std::uint64_t module =
                FindOcarinaModule(guest, main_base, SoundRoot(guest, main_base), &where);
            if (module != 0) {
                state.module_said = who + ": Ocarina " + DescribeModule(guest, module) + " (" + where + ")";
                say(state.module_said);
            } else {
                no_module = "; no Ocarina module (vtable [main+" +
                            Hex(addr::kOcarinaModuleVtableGot) + "]+0x10) near the sound root " +
                            Hex(SoundRoot(guest, main_base));
            }
            std::string field;
            if (const std::uint64_t u = OcarinaModuleUser(guest, module, &field); u != 0) {
                state.ocarina_user = u;
                state.ocarina_module = module;
                how = "Ocarina module at " + where + ", field " + field;
            }
        }
        if (state.ocarina_user == 0) {
            state.ocarina_user = FindUserInSystem(guest, system, kOcarinaUser, &how);
        }
        if (state.ocarina_user == 0) {
            state.ocarina_user = FindUser(guest, user, kOcarinaUser, &off);
            how = "list at +" + Hex(off) + " of its own user";
        }
        say(state.ocarina_user != 0
                ? who + ": Ocarina notes go to sound user " + Hex(state.ocarina_user) + " '" +
                      kOcarinaUser + "' (" + how + ")"
                : who + ": no '" + kOcarinaUser + "' sound user found (SLink system " +
                      Hex(system) + " vtable main+" +
                      Hex(Pointer(guest, system) - main_base) + ", own user " + Hex(user) + (LooksLikeUser(guest, user) ? " passes" : " fails") +
                      " the user check" + no_module + "): notes searched in its own user");
    }
    return state.ocarina_user;
}

std::optional<CoopPuppet::Call> Next(State& state, const Wanted& wanted, CoopPuppet::Guest& guest,
                                     std::uint64_t main_base, std::uint64_t actor,
                                     std::uint64_t block, std::uint64_t now_ms,
                                     const std::string& who, const Say& say) {
    if (main_base == 0 || actor == 0 || block == 0) {
        return std::nullopt;
    }
    if (actor != state.actor && state.pending == State::Step::none) {
        Reset(state);  // made again: nothing sounds on it, and its handle is old
        state.actor = actor;
    }
    if (state.step == State::Step::none && wanted.serial != 0 &&
        (wanted.serial != state.serial_done || wanted.at_ms != state.at_done)) {
        state.serial_done = wanted.serial;
        state.at_done = wanted.at_ms;
        const bool stale = now_ms > wanted.at_ms && now_ms - wanted.at_ms > kStaleMs;
        state.want = stale ? 0 : wanted.note;
        if (state.sounding != 0) {
            state.step = State::Step::kill;  // the note before stops first
        } else if (state.want != 0) {
            state.step = State::Step::search;
        }
    }
    if (state.step == State::Step::none) {
        // Phase 4: the held note's bend and vibrato on its voice (nothing at rest).
        return PitchCall(state, wanted.pitch, wanted.vibrato, main_base, block, now_ms);
    }
    CoopPuppet::Call c;
    switch (state.step) {
    case State::Step::none:
    case State::Step::pitch:
    case State::Step::emit:
        if (state.step == State::Step::none) {
            return std::nullopt;
        }
        // The user may have gone since the search (review-ocarina-notes M1): never emit on it then.
        if (state.ocarina_user != 0 && state.user == state.ocarina_user &&
            !StillOcarinaUser(guest, main_base, state.ocarina_user, state.ocarina_module)) {
            say(who + ": the Ocarina sound user " + Hex(state.ocarina_user) +
                " is gone; this note is dropped and the user looked for again");
            state.ocarina_user = 0;
            state.ocarina_module = 0;
            state.ocarina_looked = false;
            state.step = State::Step::none;
            return std::nullopt;
        }
        c.function = main_base + addr::kEmit;
        c.x[0] = state.user;
        c.x[1] = block + block::kAsset;
        c.x[2] = block + block::kHandle;
        c.x[3] = 0;
        break;
    case State::Step::kill:
        c.function = main_base + addr::kKill;
        c.x[0] = block + block::kHandle;
        break;
    case State::Step::search: {
        const std::uint64_t user = SoundUser(guest, actor);
        const std::uint64_t accessor = user != 0 ? Accessor(guest, user) : 0;
        if (accessor == 0) {
            if (!state.missing_said) {
                state.missing_said = true;
                say(who + " has no sound user (XLink component +0x78 " + Hex(user) +
                    "): its Ocarina is not played");
            }
            state.step = State::Step::none;
            return std::nullopt;
        }
        if (user != state.logged_user || !state.user_said) {
            state.logged_user = user;
            state.user_said = true;
            const std::uint64_t resource = Pointer(guest, user + addr::kUserResource);
            std::uint32_t flags = 0;
            Read(guest, user + addr::kUserFlags, flags);
            say(who + "'s sound user " + Hex(user) + " is '" +
                Text(guest, Pointer(guest, resource + addr::kResourceName)) + "' (" +
                ((flags & addr::kUserFlagEffect) != 0 ? "ELink" : "SLink") + " flags " +
                Hex(flags) + ")");
        }
        FindOcarinaUser(state, guest, main_base, user, who, say);
        const std::uint64_t notes_user = state.ocarina_user != 0 ? state.ocarina_user : user;
        const std::uint64_t notes_accessor =
            state.ocarina_user != 0 ? Accessor(guest, state.ocarina_user) : accessor;
        if (notes_accessor == 0) {
            state.step = State::Step::none;
            return std::nullopt;
        }
        state.user = notes_user;
        const std::string name = CoopOcarinaSound::AssetName(state.want);
        std::array<char, block::kTextCapacity> text{};
        for (std::size_t i = 0; i < name.size() && i + 1 < text.size(); ++i) {
            text[i] = name[i];
        }
        const std::uint64_t zero = 0;
        // The handle as the game's node starts one: u8 0xff, u16 0xffff, u32 0.
        const std::array<std::uint8_t, 8> handle{0xff, 0, 0xff, 0xff, 0, 0, 0, 0};
        if (!guest.Write(block + block::kText, text.data(), text.size()) ||
            !guest.Write(block + block::kAsset, &zero, sizeof(zero)) ||
            !guest.Write(block + block::kHandle, handle.data(), handle.size())) {
            state.step = State::Step::none;
            return std::nullopt;
        }
        c.function = main_base + addr::kSearchAsset;
        c.x[0] = notes_accessor;
        c.x[1] = block + block::kAsset;
        c.x[2] = block + block::kText;
        break;
    }
    }
    state.pending = state.step;
    return c;
}

void Finish(State& state, std::uint64_t result, const std::string& who, const Say& say) {
    const auto done = state.pending;
    state.pending = State::Step::none;
    switch (done) {
    case State::Step::kill:
        state.sounding = 0;
        state.phase = 0.0f;
        state.pitch_ms = 0;
        state.pitched = false;  // the next voice starts at ratio 1
        state.step = state.want != 0 ? State::Step::search : State::Step::none;
        break;
    case State::Step::pitch:
        break;
    case State::Step::search:
        if ((result & 1) != 0) {
            state.step = State::Step::emit;
        } else {
            say(who + ": the sound '" + CoopOcarinaSound::AssetName(state.want) +
                "' is not in its sound user");
            state.step = State::Step::none;
        }
        break;
    case State::Step::emit:
        state.sounding = state.want;
        state.phase = 0.0f;
        state.pitch_ms = 0;
        state.pitched = false;
        state.step = State::Step::none;
        say(who + " plays sound '" + CoopOcarinaSound::AssetName(state.want) + "' (returned " +
            Hex(result & 0xff) + ")");
        break;
    case State::Step::none:
        break;
    }
}

std::optional<CoopPuppet::Call> PitchCall(State& state, std::int8_t pitch, std::uint8_t vibrato,
                                          std::uint64_t main_base, std::uint64_t block, std::uint64_t now_ms) {
    if (main_base == 0 || block == 0 || state.sounding == 0 || state.pending != State::Step::none ||
        state.step != State::Step::none) {
        return std::nullopt;
    }
    const CoopOcarinaSound::Bend bend{pitch, vibrato};
    if (bend.rest() && !state.pitched) {
        state.phase = 0.0f;
        return std::nullopt;  // at rest: nothing (nearly every frame)
    }
    if (state.pitch_ms != 0 && now_ms >= state.pitch_ms && now_ms < state.pitch_ms + kPitchEveryMs) {
        return std::nullopt;  // one a frame (the frame's call budget asks this slot again within it)
    }
    const std::uint64_t dt_ms =
        state.pitch_ms == 0 || now_ms < state.pitch_ms ? 0 : std::min(now_ms - state.pitch_ms, kPitchDtMostMs);
    // The game: no vibrato and the phase back to 0 when the depth is 0 (main+0x335b110).
    state.phase = bend.vibrato != 0 ? CoopOcarinaSound::VibratoStep(state.phase, static_cast<float>(dt_ms) / 1000.0f)
                                    : 0.0f;
    const float ratio = bend.rest() ? 1.0f : CoopOcarinaSound::BendRatio(bend, state.phase);
    state.last_pitch = pitch;
    state.last_vibrato = vibrato;
    state.last_ratio = ratio;
    state.pitch_ms = now_ms == 0 ? 1 : now_ms;
    state.pitched = !bend.rest();
    CoopPuppet::Call c;
    c.function = main_base + CoopOcarinaSound::bend::kSetPitch;
    c.x[0] = block + block::kHandle;
    c.s0 = ratio;
    state.pending = State::Step::pitch;
    return c;
}

std::vector<std::pair<std::uint64_t, std::string>> Events(CoopPuppet::Guest& guest, std::uint64_t user) {
    std::vector<std::pair<std::uint64_t, std::string>> out;
    if (user == 0) {
        return out;
    }
    std::int32_t offset = 0;
    if (!Read(guest, user + addr::kUserLinkOffset, offset)) {
        return out;
    }
    const std::uint64_t head = user + addr::kUserEvents;
    std::uint64_t link = Pointer(guest, user + addr::kUserFirstLink);
    for (int i = 0; link != 0 && link != head && i < kMaxEvents; ++i) {
        const std::uint64_t event = link - static_cast<std::uint64_t>(static_cast<std::int64_t>(offset));
        const std::uint64_t asset = Pointer(guest, event + addr::kEventAsset);
        out.emplace_back(event, asset != 0 ? Text(guest, Pointer(guest, asset)) : std::string());
        link = Pointer(guest, link + addr::kLinkNext);
    }
    return out;
}

std::string Playing(CoopPuppet::Guest& guest, std::uint64_t user) {
    std::string out;
    for (const auto& [event, name] : Events(guest, user)) {
        if (!out.empty()) {
            out += ", ";
        }
        out += name.empty() ? "?" : name;
    }
    return out;
}

void LogPlaying(State& state, CoopPuppet::Guest& guest, std::uint64_t actor,
                std::uint64_t now_ms, const std::string& who, const Say& say) {
    if (now_ms < state.playing_ms + kPlayingEveryMs) {
        return;
    }
    state.playing_ms = now_ms;
    const std::uint64_t user = SoundUser(guest, actor);
    if (user != state.named_user) {
        // Row 319: the name the puppet's sound user was made with ([[user + 0x58] + 0x10]), so a run can tell
        // which voice list the game gave it (the ActorInfo row's Player_<Age>_V<NN> / CoopPuppet_<Age>, or the
        // component's Player_<Age>). Said again when the user changes (a puppet made again, an age change).
        state.named_user = user;
        say(who + " sound user " + Hex(user) + " is '" + (user != 0 ? UserName(guest, user) : std::string()) + "'");
    }
    std::string now = Playing(guest, user);
    if (state.ocarina_user != 0) {
        // The game's Ocarina user: the notes played there (issue 152).
        const std::string notes = Playing(guest, state.ocarina_user);
        if (!notes.empty()) {
            now += (now.empty() ? "" : ", ") + std::string("Ocarina user: ") + notes;
        }
    }
    if (now != state.playing) {
        state.playing = now;
        say(who + " sounds: " + (now.empty() ? std::string("none") : now));
    }
}

// --- design-ocarina-songs-heard phase 1 -----------------------------------------

namespace {
std::array<std::atomic<std::uint64_t>, kBlocksMax> g_blocks{};
}  // namespace

bool AddBlock(std::uint64_t base) {
    if (base == 0) {
        return false;
    }
    for (auto& b : g_blocks) {
        if (b.load(std::memory_order_relaxed) == base) {
            return true;
        }
    }
    for (auto& b : g_blocks) {
        std::uint64_t free = 0;
        if (b.compare_exchange_strong(free, base, std::memory_order_relaxed)) {
            return true;
        }
    }
    return false;
}

void RemoveBlock(std::uint64_t base) {
    for (auto& b : g_blocks) {
        std::uint64_t at = base;
        b.compare_exchange_strong(at, 0, std::memory_order_relaxed);
    }
}

bool InBlock(std::uint64_t cell) {
    for (const auto& b : g_blocks) {
        const std::uint64_t base = b.load(std::memory_order_relaxed);
        if (base != 0 && base <= cell && cell < base + CoopPuppet::block::kSize) {
            return true;
        }
    }
    return false;
}

void ClearBlocks() {
    for (auto& b : g_blocks) {
        b.store(0, std::memory_order_relaxed);
    }
}

bool Within(const std::optional<std::array<float, 3>>& at, const std::array<float, 3>& from, float metres) {
    if (!at) {
        return false;
    }
    float sum = 0.0f;
    for (std::size_t i = 0; i < 3; ++i) {
        const float d = (*at)[i] - from[i];
        sum += d * d;
    }
    return sum <= metres * metres;
}

void PushLong(LongState& state, const LongEvent& event) {
    while (state.queue.size() >= kLongQueueMax) {
        state.queue.pop_front();
    }
    state.queue.push_back(event);
}

namespace {

// The work the queue and the voices ask for now, as state.step (none: nothing).
void PickLong(LongState& state, std::uint64_t now_ms, bool hear, bool silence, const std::string& silence_why,
              const std::string& who, const std::function<void(const std::string&)>& say) {
    namespace os = coop::protocol::ocarina_sound;
    const auto kill = [&](std::size_t v, std::string why) {
        state.voice = v;
        state.why = std::move(why);
        state.step = LongState::Step::kill;
    };
    if (silence) {
        std::erase_if(state.queue, [](const LongEvent& e) { return e.what == os::start; });
        for (std::size_t v = 0; v < state.voices.size(); ++v) {
            if (state.voices[v].id != 0) {
                return kill(v, silence_why);
            }
        }
    }
    for (std::size_t v = 0; v < state.voices.size(); ++v) {
        const auto& voice = state.voices[v];
        if (voice.id != 0 && now_ms >= voice.started_ms && now_ms - voice.started_ms >= kLongLongestMs) {
            return kill(v, "no stop in 20 s");
        }
    }
    while (!state.queue.empty()) {
        const LongEvent e = state.queue.front();
        if (e.what == os::stop_all) {
            for (std::size_t v = 0; v < state.voices.size(); ++v) {
                if (state.voices[v].id != 0) {
                    return kill(v, e.at_ms == 0 && !state.why.empty() ? state.why : std::string("stop all"));
                }
            }
            state.queue.pop_front();
            continue;
        }
        state.queue.pop_front();
        if (e.what == os::stop) {
            std::size_t oldest = state.voices.size();
            for (std::size_t v = 0; v < state.voices.size(); ++v) {
                if (state.voices[v].id == e.id &&
                    (oldest == state.voices.size() || state.voices[v].started_ms < state.voices[oldest].started_ms)) {
                    oldest = v;
                }
            }
            if (oldest != state.voices.size()) {
                return kill(oldest, "stop");
            }
            continue;
        }
        const std::string name = CoopOcarinaSound::SoundName(e.id);
        if (e.what != os::start || name.empty()) {
            continue;
        }
        if (now_ms > e.at_ms && now_ms - e.at_ms > kStaleMs) {
            say(who + " ocarina sound '" + name + "' not started (" + std::to_string(now_ms - e.at_ms) +
                " ms late)");
            continue;
        }
        if (!hear || silence) {
            say(who + " ocarina sound '" + name + "' not started (not heard: hidden or past 30 m)");
            continue;
        }
        // Its voice: the same sound already sounding starts again on it; else a free one; else the oldest.
        std::size_t pick = state.voices.size();
        for (std::size_t v = 0; v < state.voices.size() && pick == state.voices.size(); ++v) {
            if (state.voices[v].id == e.id) pick = v;
        }
        for (std::size_t v = 0; v < state.voices.size() && pick == state.voices.size(); ++v) {
            if (state.voices[v].id == 0) pick = v;
        }
        if (pick == state.voices.size()) {
            pick = 0;
            for (std::size_t v = 1; v < state.voices.size(); ++v) {
                if (state.voices[v].started_ms < state.voices[pick].started_ms) pick = v;
            }
        }
        state.want = e.id;
        state.want_ms = e.at_ms;
        state.voice = pick;
        if (state.voices[pick].id != 0) {
            state.why = "started again";
            state.step = LongState::Step::kill;  // FinishLong goes on to the search
        } else {
            state.step = LongState::Step::search;
        }
        return;
    }
}

}  // namespace

std::optional<CoopPuppet::Call> NextLong(LongState& state, State& notes, CoopPuppet::Guest& guest,
                                         std::uint64_t main_base, std::uint64_t actor, std::uint64_t block,
                                         std::uint64_t now_ms, bool hear, bool silence,
                                         const std::string& silence_why, std::uint64_t own_user,
                                         const std::string& who, const std::function<void(const std::string&)>& say) {
    if (main_base == 0 || block == 0 || state.pending != LongState::Step::none) {
        return std::nullopt;
    }
    if (state.step == LongState::Step::none) {
        PickLong(state, now_ms, hear, silence, silence_why, who, say);
    }
    const std::uint64_t handle = block + block::kLongHandle + 8 * state.voice;
    CoopPuppet::Call c;
    switch (state.step) {
    case LongState::Step::none:
        return std::nullopt;
    case LongState::Step::kill:
        c.function = main_base + addr::kKill;
        c.x[0] = handle;
        break;
    case LongState::Step::search: {
        const std::string name = CoopOcarinaSound::SoundName(state.want);
        if (notes.step != State::Step::none || notes.pending != State::Step::none) {
            return std::nullopt;  // the notes' search/emit first (they share the cached Ocarina user): next frame
        }
        const std::uint64_t own = actor != 0 ? SoundUser(guest, actor) : 0;
        const std::uint64_t ocarina =
            (notes.ocarina_user != 0 || own != 0) ? FindOcarinaUser(notes, guest, main_base, own, who, say) : 0;
        const std::uint64_t accessor = ocarina != 0 ? Accessor(guest, ocarina) : 0;
        if (accessor == 0) {
            // Never on the puppet's own user (it has no Ocarina_* asset, the 11-14 failure).
            say(who + " ocarina sound '" + name + "' not started (no 'Ocarina' sound user found)");
            state.want = 0;
            state.step = LongState::Step::none;
            return std::nullopt;
        }
        if (!state.user_said || state.user != ocarina) {
            state.user_said = true;
            say("ocarina heard: " + who + "'s sounds go to user " + Hex(ocarina) + " ; our own notes use " +
                (own_user != 0 ? Hex(own_user) + (own_user == ocarina ? " (the same: one user)" : " (not the same)")
                               : std::string("none seen yet")));
        }
        state.user = ocarina;
        std::array<char, block::kLongTextCapacity> text{};
        for (std::size_t i = 0; i < name.size() && i + 1 < text.size(); ++i) {
            text[i] = name[i];
        }
        const std::uint64_t zero = 0;
        const std::array<std::uint8_t, 8> init{0xff, 0, 0xff, 0xff, 0, 0, 0, 0};  // as the game's node
        if (!guest.Write(block + block::kLongText, text.data(), text.size()) ||
            !guest.Write(block + block::kLongAsset, &zero, sizeof zero) ||
            !guest.Write(handle, init.data(), init.size())) {
            state.want = 0;
            state.step = LongState::Step::none;
            return std::nullopt;
        }
        c.function = main_base + addr::kSearchAsset;
        c.x[0] = accessor;
        c.x[1] = block + block::kLongAsset;
        c.x[2] = block + block::kLongText;
        break;
    }
    case LongState::Step::emit:
        // The user may have gone since the search (review-ocarina-notes M1): never emit on it then.
        if (state.user != notes.ocarina_user ||
            !StillOcarinaUser(guest, main_base, state.user, notes.ocarina_module)) {
            say(who + " ocarina sound '" + CoopOcarinaSound::SoundName(state.want) +
                "' not started (the Ocarina sound user " + Hex(state.user) + " is gone)");
            if (state.user == notes.ocarina_user) {
                notes.ocarina_user = 0;
                notes.ocarina_module = 0;
                notes.ocarina_looked = false;
            }
            state.want = 0;
            state.step = LongState::Step::none;
            return std::nullopt;
        }
        c.function = main_base + addr::kEmit;
        c.x[0] = state.user;
        c.x[1] = block + block::kLongAsset;
        c.x[2] = handle;
        c.x[3] = 0;
        break;
    }
    state.pending = state.step;
    return c;
}

void FinishLong(LongState& state, std::uint64_t result, std::uint64_t now_ms, const std::string& who,
                const std::function<void(const std::string&)>& say) {
    const auto done = state.pending;
    state.pending = LongState::Step::none;
    auto& voice = state.voices[state.voice];
    switch (done) {
    case LongState::Step::kill:
        say(who + " ocarina sound '" + CoopOcarinaSound::SoundName(voice.id) + "' stopped (" + state.why + ")");
        voice = {};
        state.step = state.want != 0 ? LongState::Step::search : LongState::Step::none;
        break;
    case LongState::Step::search:
        if (state.want == 0) {
            state.step = LongState::Step::none;  // stopped meanwhile (StopAllLong)
        } else if ((result & 1) != 0) {
            state.step = LongState::Step::emit;
        } else {
            say(who + " ocarina sound '" + CoopOcarinaSound::SoundName(state.want) +
                "' not started (not in the 'Ocarina' sound user)");
            state.want = 0;
            state.step = LongState::Step::none;
        }
        break;
    case LongState::Step::emit:
        voice.id = state.want;
        voice.started_ms = now_ms == 0 ? 1 : now_ms;
        say(who + " ocarina sound '" + CoopOcarinaSound::SoundName(state.want) + "' started");
        state.want = 0;
        state.step = LongState::Step::none;
        break;
    case LongState::Step::none:
        break;
    }
}

} // namespace CoopPuppetSound
