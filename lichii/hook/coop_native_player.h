// SPDX-License-Identifier: GPL-3.0-or-later
// The other player's Link as a real second Player (docs/native-player.md).
//
// Today another player is shown by a stripped actor from the puppet pack
// (CoopPuppet_<Age>), posed from outside. The target is the game's own
// Player_Child / Player_Adult, made by the game's create path and run by the
// game's own player code from the other player's input.
//
// Step 1, this file: LICHII_COOP_NATIVE_PLAYER=1 makes the Director create
// Player_<Age> instead of the pack actor and then leave it alone (no pose, no
// equip, no animation call, no write into it), and logs what the game does
// with a second Player: who "the player" is, whether the second one moves,
// which components it got. A test switch; off, nothing changes.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace CoopNativePlayer {

using Vec3 = std::array<float, 3>;
// Guest memory, as CoopPuppet::Guest::Read.
using ReadFn = std::function<bool(std::uint64_t address, void* out, std::size_t size)>;

// The game's own player actors (the preload walker's name table, main+0x944a44).
inline constexpr std::string_view kChild = "Player_Child";
inline constexpr std::string_view kAdult = "Player_Adult";

// Row 11 G2 (tools/puppet_pack/native_copy.py): a remote player's copy is the pack's CoopNative_<Age>, the
// game's Player_<Age> in everything but its sensors, contact collections and non-ground bodies (Phive layer
// NoHit), its life (not synced to the save) and its perception emitter (silent): no exits, areas, pickups,
// hits or enemy sight in the viewer's game. Only in a pack that lists them ("native_copies").
inline constexpr std::string_view kNativeChild = "CoopNative_Child";
inline constexpr std::string_view kNativeAdult = "CoopNative_Adult";

// rc17 (native-pvp-0130): a native copy's PvP twin, CoopNative_<Age>_Pvp (native_copy.py build_native_copy pvp):
// the same real Player with the player's Tgt sensor and contact collection, its damage rates and a LockOn/AutoAim
// sender, so it is hit and locked on to as the puppet's _Pvp copy (CoopPvpNative::PvpActor gives its name).
inline constexpr std::string_view kNativeChildPvp = "CoopNative_Child_Pvp";
inline constexpr std::string_view kNativeAdultPvp = "CoopNative_Adult_Pvp";

// G4 (tools/puppet_pack/native_copy.py add_native_copies, characters): a Character Select character's real Player,
// CoopNative_<Age>_C<nnn>: the native copy with that character's model project (Player_<Age>_C<nnn>, which the mod's
// hook never redirects), the mod's retargeted clips, its cloth and heaps. Only in a pack made with the mod.
// g4-charsel-step2-r: its PvP twin CoopNative_<Age>_C<nnn>_Pvp (a --puppet-pvp pack) is one too.
inline bool IsNativeCharacter(std::string_view actor) {
    constexpr std::string_view pvp = "_Pvp";  // (CoopPvpNative::kPvpSuffix: that header includes this one)
    if (actor.size() > pvp.size() && actor.substr(actor.size() - pvp.size()) == pvp) {
        actor.remove_suffix(pvp.size());
    }
    for (const std::string_view head : {kNativeChild, kNativeAdult}) {
        if (actor.size() == head.size() + 5 && actor.substr(0, head.size()) == head) {
            const std::string_view rest = actor.substr(head.size());
            return rest[0] == '_' && rest[1] == 'C' && rest[2] >= '0' && rest[2] <= '9' && rest[3] >= '0' &&
                   rest[3] <= '9' && rest[4] >= '0' && rest[4] <= '9';
        }
    }
    return false;
}

// design-custom-models-0145 phase 3 (tools/puppet_pack/native_copy.py add_native_copies, skins): an installed model's
// real Player, CoopNative_<Age>_Skin_<id> (id: 1-20 letters or digits), and its PvP twin ..._Pvp: the native copy with
// the model's project (CoopSkin_<id>_<Age>; the model has Link's skeleton), so a player in it is lifted and carried by
// the game's own lift. Only in a pack made with that model installed.
inline bool IsNativeSkin(std::string_view actor) {
    constexpr std::string_view pvp = "_Pvp";
    if (actor.size() > pvp.size() && actor.substr(actor.size() - pvp.size()) == pvp) {
        actor.remove_suffix(pvp.size());
    }
    for (const std::string_view head : {kNativeChild, kNativeAdult}) {
        if (actor.size() > head.size() + 6 && actor.substr(0, head.size()) == head &&
            actor.substr(head.size(), 6) == "_Skin_") {
            const std::string_view id = actor.substr(head.size() + 6);
            if (id.size() > 20) return false;
            for (const char c : id) {
                if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))) return false;
            }
            return true;
        }
    }
    return false;
}

// A real Player copy with a model of its own (a character's, G4, or an installed model's): a refused one falls back to
// its puppet until our next zone load (Director::NativeFails), never stopping the other real Players.
inline bool IsNativeOwnModel(std::string_view actor) {
    return IsNativeCharacter(actor) || IsNativeSkin(actor);
}

// The game's own player actors or the pack's native copies of them (their PvP twins, a character's and an installed
// model's too): a real Player, run by the game.
inline bool IsPlayerActor(std::string_view actor) {
    return actor == kChild || actor == kAdult || actor == kNativeChild || actor == kNativeAdult ||
           actor == kNativeChildPvp || actor == kNativeAdultPvp || IsNativeCharacter(actor) || IsNativeSkin(actor);
}

// Phase 3: the real Player of installed model 'id' at that age (CoopNative_<Age>_Skin_<id>).
inline std::string NativeSkinFor(bool adult, std::string_view id) {
    return std::string(adult ? kNativeAdult : kNativeChild) + "_Skin_" + std::string(id);
}

// The game's own Player_<Age> (a local co-op player: it is a player of this game).
inline std::string ActorFor(bool adult) {
    return std::string(adult ? kAdult : kChild);
}

// A remote player's copy: never the plain Player_<Age> (it would act as this game's Link).
inline std::string RemoteActorFor(bool adult) {
    return std::string(adult ? kNativeAdult : kNativeChild);
}

// G4: the real Player of the character whose model file is `file` (the pack's map, PackCharacterNumbers); "" past 999.
inline std::string NativeCharacterFor(bool adult, std::uint16_t file) {
    if (file > 999) {
        return {};
    }
    std::string name(adult ? kNativeAdult : kNativeChild);
    name += "_C";
    name += static_cast<char>('0' + file / 100);
    name += static_cast<char>('0' + file / 10 % 10);
    name += static_cast<char>('0' + file % 10);
    return name;
}

// The text of the pack's "native_copies" list ("[...]"), or "" when it has none. (PackNativeSkins: below)
inline std::string_view NativeCopiesList(std::string_view manifest) {
    const auto at = manifest.find("\"native_copies\"");
    if (at == std::string_view::npos) {
        return {};
    }
    const auto lb = manifest.find('[', at);
    const auto rb = lb == std::string_view::npos ? lb : manifest.find(']', lb);
    if (rb == std::string_view::npos) {
        return {};
    }
    return manifest.substr(lb, rb - lb);
}

// design-native-copies-uses-0144 U1/U2: the pack's harmless gear twins (build.py manifest "native_gear":
// ["Weapon_Sword_Kokiri_CopyGear", ...], json.dumps), each name once; none when the key is missing.
inline std::vector<std::string> PackNativeGear(std::string_view manifest) {
    std::vector<std::string> out;
    const auto at = manifest.find("\"native_gear\"");
    if (at == std::string_view::npos) return out;
    const auto lb = manifest.find('[', at);
    const auto rb = lb == std::string_view::npos ? lb : manifest.find(']', lb);
    if (rb == std::string_view::npos) return out;
    const std::string_view list = manifest.substr(lb, rb - lb);
    for (std::size_t q = list.find('"'); q != std::string_view::npos;) {
        const std::size_t end = list.find('"', q + 1);
        if (end == std::string_view::npos) break;
        std::string name(list.substr(q + 1, end - q - 1));
        if (name.ends_with("_CopyGear") && std::find(out.begin(), out.end(), name) == out.end()) {
            out.push_back(std::move(name));
        }
        q = list.find('"', end + 1);
    }
    return out;
}

// G4: the characters' real Players the pack's "native_copies" lists (IsNativeCharacter), sorted, once each.
inline std::vector<std::string> PackNativeCharacters(std::string_view manifest) {
    std::vector<std::string> out;
    const std::string_view list = NativeCopiesList(manifest);
    for (std::size_t at = list.find('"'); at != std::string_view::npos;) {
        const std::size_t end = list.find('"', at + 1);
        if (end == std::string_view::npos) {
            break;
        }
        if (const std::string_view name = list.substr(at + 1, end - at - 1); IsNativeCharacter(name)) {
            out.emplace_back(name);
        }
        at = list.find('"', end + 1);
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

// Phase 3: the installed models' real Players the pack's "native_copies" lists (IsNativeSkin), sorted, once each.
inline std::vector<std::string> PackNativeSkins(std::string_view manifest) {
    std::vector<std::string> out;
    const std::string_view list = NativeCopiesList(manifest);
    for (std::size_t at = list.find('"'); at != std::string_view::npos;) {
        const std::size_t end = list.find('"', at + 1);
        if (end == std::string_view::npos) {
            break;
        }
        if (const std::string_view name = list.substr(at + 1, end - at - 1); IsNativeSkin(name)) {
            out.emplace_back(name);
        }
        at = list.find('"', end + 1);
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

// Whether the manifest's "native_copies" list (["CoopNative_Adult", ...], build.py, json.dumps) names both `child`
// and `adult` (quoted: the plain name never matches its _Pvp twin's).
inline bool PackListsNative(std::string_view manifest, std::string_view child, std::string_view adult) {
    const auto list = NativeCopiesList(manifest);
    if (list.empty()) {
        return false;
    }
    const auto has = [list](std::string_view name) {
        return list.find("\"" + std::string(name) + "\"") != std::string_view::npos;
    };
    return has(child) && has(adult);
}

inline bool PackNativeCopies(std::string_view manifest) {
    return PackListsNative(manifest, kNativeChild, kNativeAdult);
}

// rc17 (native-pvp-0130): the pack also has CoopNative_<Age>_Pvp for both ages (a pack built with --puppet-pvp and
// the native copies). Without them a player whose copy is a _Pvp one stays on the puppet's _Pvp copy (as before).
inline bool PackNativePvpCopies(std::string_view manifest) {
    return PackNativeCopies(manifest) && PackListsNative(manifest, kNativeChildPvp, kNativeAdultPvp);
}

// Row 707 phase 2 (design-fix-coop-sfx-dropout, design-fix-510 F1): the pack's copies have their own footstep param
// (build.py "native_footsteps": "puppet"; tools/puppet_pack/native_copy.py add_native_copies own_steps), so a shown
// copy steps by itself. "player" (--player-footsteps, --no-sound) or no key (an older pack): the player's file.
inline bool PackNativeOwnSteps(std::string_view manifest) {
    constexpr std::string_view kKey = "\"native_footsteps\"";
    const auto at = manifest.find(kKey);
    if (at == std::string_view::npos) {
        return false;
    }
    const auto v = manifest.find_first_not_of(" \t\r\n:", at + kKey.size());
    return v != std::string_view::npos && manifest.substr(v, 8) == "\"puppet\"";
}

namespace addr {
inline constexpr std::uint64_t kActorState = 0x2c;      // 4: present
inline constexpr std::uint64_t kActorPosition = 0x31c;
inline constexpr std::uint64_t kActorParts = 0x270;     // the component table
// Slots of the component table (8 bytes each; reports/hs-puppets-alt-b.md).
inline constexpr std::uint64_t kPartPhysics = 0x50;     // slot 10
inline constexpr std::uint64_t kPartLife = 0x2b8;       // slot 87
inline constexpr std::uint64_t kPartPlayer = 0x358;     // slot 107
// The player preload lists (the docs' "player manager"): how many records.
inline constexpr std::uint64_t kSceneModulePtr = 0x4e97648;
inline constexpr std::uint64_t kSceneTable = 0x1f0;
inline constexpr std::uint64_t kTableArray = 0x58;
inline constexpr std::uint64_t kPlayerManagerSlot = 0x78;
inline constexpr std::uint64_t kListOneCount = 0x28;
inline constexpr std::uint64_t kListTwoCount = 0x38;
}  // namespace addr

// What one look at the game found.
struct Facts {
    std::uint64_t second = 0;        // the second Player's actor
    std::uint32_t state = 0;         // its actor state
    Vec3 at{};                       // where it is
    std::uint64_t parts = 0;         // its component table
    std::uint64_t player = 0;        // its Player component (0: none)
    std::uint64_t life = 0;
    std::uint64_t physics = 0;
    std::uint64_t local = 0;         // the local Link, as the game's own lookup (0x37cca0) finds it
    Vec3 local_at{};
    std::int32_t list_one = -1;      // preload records, list 1 and 2 (-1: not read)
    std::int32_t list_two = -1;
};

template <typename T>
inline bool ReadValue(const ReadFn& read, std::uint64_t address, T& out) {
    return address != 0 && read(address, &out, sizeof(T));
}

inline Facts Look(const ReadFn& read, std::uint64_t main_base, std::uint64_t second,
                  std::uint64_t local) {
    Facts f;
    f.second = second;
    f.local = local;
    ReadValue(read, second + addr::kActorState, f.state);
    ReadValue(read, second + addr::kActorPosition, f.at);
    if (ReadValue(read, second + addr::kActorParts, f.parts) && f.parts != 0) {
        ReadValue(read, f.parts + addr::kPartPlayer, f.player);
        ReadValue(read, f.parts + addr::kPartLife, f.life);
        ReadValue(read, f.parts + addr::kPartPhysics, f.physics);
    }
    if (local != 0) {
        ReadValue(read, local + addr::kActorPosition, f.local_at);
    }
    std::uint64_t scene = 0, table = 0, array = 0, manager = 0;
    std::uint32_t one = 0, two = 0;
    if (ReadValue(read, main_base + addr::kSceneModulePtr, scene) &&
        ReadValue(read, scene + addr::kSceneTable, table) &&
        ReadValue(read, table + addr::kTableArray, array) &&
        ReadValue(read, array + addr::kPlayerManagerSlot, manager) &&
        ReadValue(read, manager + addr::kListOneCount, one) &&
        ReadValue(read, manager + addr::kListTwoCount, two)) {
        f.list_one = static_cast<std::int32_t>(one);
        f.list_two = static_cast<std::int32_t>(two);
    }
    return f;
}

inline float Distance(const Vec3& a, const Vec3& b) {
    const float x = a[0] - b[0], y = a[1] - b[1], z = a[2] - b[2];
    return std::sqrt(x * x + y * y + z * z);
}

// The log of one second Player: a line when something changed (at most one a
// second), and one every kEveryMs anyway.
class Probe {
public:
    static constexpr std::uint64_t kQuietMs = 1000;
    static constexpr std::uint64_t kEveryMs = 5000;
    static constexpr float kMovedM = 0.05f;

    void Reset() { *this = Probe(); }
    // Row 11: why this real Player must not stay (empty: none). A missing component at the first look; the
    // game taking it for its player. (One reading our pad strays from its player's place: the Director's
    // kNativeFarPuts.)
    const std::string& Failed() const { return failed_; }

    // `local`: the local Link's actor now (0: not found). The first call
    // keeps where both stood and who the local Link was. `parked`: we put it
    // out of sight ourselves (the Director's park and put-backs, which follow
    // their place): its moves are ours, not reported (sweep-fix-a B5: 1217
    // 'the second one moved' lines in the rc0130 owner log, 8 % of co-op's).
    std::optional<std::string> Step(const ReadFn& read, std::uint64_t main_base,
                                    std::uint64_t second, std::uint64_t local,
                                    std::uint64_t now_ms, bool parked = false) {
        const Facts f = Look(read, main_base, second, local);
        if (!started_ && (f.player == 0 || f.life == 0 || f.physics == 0)) {
            failed_ = "has no Player, Life or Physics component";
        }
        if (f.second != 0 && f.local == f.second) {
            failed_ = "was taken by the game for its own player";
        }
        if (!started_) {
            started_ = true;
            first_ = f;
            last_ = f;
            last_ms_ = now_ms;
            return "native player: second " + Text(f) + "; first look";
        }
        std::string what;
        if (f.local != first_.local) {
            what += f.local == f.second ? "; THE GAME'S PLAYER IS NOW THE SECOND ONE"
                                    : "; the game's player changed";
        }
        if (f.state != last_.state) {
            what += "; state changed";
        }
        if (f.player != last_.player || f.life != last_.life || f.physics != last_.physics) {
            what += "; components changed";
        }
        if (f.list_one != last_.list_one || f.list_two != last_.list_two) {
            what += "; preload lists changed";
        }
        const float moved = Distance(f.at, last_.at);
        const float local_moved = Distance(f.local_at, last_.local_at);
        if (moved > kMovedM && !parked) {
            // Both moving the same way: it reads the local pad (controller 0).
            const Vec3 d{f.at[0] - last_.at[0], f.at[1] - last_.at[1], f.at[2] - last_.at[2]};
            const Vec3 l{f.local_at[0] - last_.local_at[0], f.local_at[1] - last_.local_at[1],
                         f.local_at[2] - last_.local_at[2]};
            const bool same = local_moved > kMovedM && Distance(d, l) < 0.25f * (moved + local_moved);
            what += same ? "; the second one moved WITH the local Link" : "; the second one moved";
        }
        const bool due = now_ms - last_ms_ >= kEveryMs;
        if (what.empty() ? !due : now_ms - last_ms_ < kQuietMs) {
            return std::nullopt;
        }
        char total[64];
        std::snprintf(total, sizeof(total), "; %.2f m from where it was made",
                      static_cast<double>(Distance(f.at, first_.at)));
        last_ = f;
        last_ms_ = now_ms;
        return "native player: second " + Text(f) + total + (what.empty() ? "; no change" : what);
    }

    static std::string Text(const Facts& f) {
        char buf[320];
        std::snprintf(buf, sizeof(buf),
                      "0x%llx state %u at (%.2f, %.2f, %.2f), components: player 0x%llx life 0x%llx "
                      "physics 0x%llx; the game's player 0x%llx at (%.2f, %.2f, %.2f); preload lists %d/%d",
                      static_cast<unsigned long long>(f.second), f.state, static_cast<double>(f.at[0]),
                      static_cast<double>(f.at[1]), static_cast<double>(f.at[2]),
                      static_cast<unsigned long long>(f.player), static_cast<unsigned long long>(f.life),
                      static_cast<unsigned long long>(f.physics),
                      static_cast<unsigned long long>(f.local), static_cast<double>(f.local_at[0]),
                      static_cast<double>(f.local_at[1]), static_cast<double>(f.local_at[2]), f.list_one,
                      f.list_two);
        return buf;
    }

private:
    std::string failed_;
    bool started_ = false;
    Facts first_;
    Facts last_;
    std::uint64_t last_ms_ = 0;
};

}  // namespace CoopNativePlayer
