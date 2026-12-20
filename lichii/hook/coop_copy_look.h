// SPDX-License-Identifier: GPL-3.0-or-later
// rca-copy-hidden-torchslug-0144: the look line of a held copy, for the retest.
//
// The owner's rc-0144-3 run: a copy of player 2's Enemy_TorchSlug, held awake (coop_copy_awake.h), moving at 60
// samples a second, 38 m from our downed Link and in the spectate camera's view, was not seen on our screen. Nothing in
// the log says why. Its actor +0x464 had bit 17 (0x20000), as every Enemy_TorchSlug copy had (also at 16 m with P1
// standing; never a Moblin or BabyDodongo). What the game's code says (main of the lane1 exefs, Longshot addresses):
// - +0x464 bit 17 is LOD flag bit 8 (u16 [[actor+0x270]+0xb0]+0xc4), bit 15 is flag bit 6: the level request (key
//   0x69eb5887) builds its mask at main+0x12c2b8..0x12c2e4 (lsr #8 -> bit 17, lsr #6 -> bit 15) and adds it also when
//   flag bit 4 (the far 0xe040 part) is clear. So "requests 0x28000" = flag bits 6 and 8, no far bit.
// - Flag bits 6 and 8 are the LOD judge's own result (its virtual at [manager+0x950], main+0x369df8), kept where the
//   manager's mask [manager+0x930] has them (main+0x369e68..0x369ef8): the game's level of detail for that kind, not
//   anything of co-op's. Enemy_TorchSlug's LODParam has AreaNearDistance 5 and AreaMiddle0DistanceScale 3 (a 15 m middle
//   area); Enemy_Moblin's ForbidPushJobDefault_RescueHigh has 10 and 5. All other LOD values are the same.
// - The engine actor's calc (main+0x3ad2ce0, vtable +0x198 of main+0x4c5b7a8) reads bit 17 at main+0x3ad318c: set, it
//   sets bit 3 of every slot of the model's animation player ([[[actor+0x270]+0x40]+0x18]+0x18, list at +0x30: s32
//   count +0x18, slots at +0x20, 0x18 apart, u8 flags +0x10), clear, it clears it; only when slot 0 has bit 1. Then it
//   calls the pose step main+0x299900 on that list. No draw call is made there.
// Not found: whether that slot bit (or anything else) hides the model. This line says, for each held copy while we
// spectate, and for each held copy with bit 17, what the game has for it, so the next "not seen" names the gate.
// Pure (no reads): the walk reads, this decides when and writes the text.
#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace CoopCopyLook {

using Vec3 = std::array<float, 3>;  // x, y (up), z

inline constexpr std::uint32_t kModelTierBit = 0x20000;  // actor +0x464 bit 17 (LOD flag bit 8)
inline constexpr std::uint64_t kHolderLod = 0xb0;        // [actor+0x270] + this: the LOD component
inline constexpr std::uint64_t kLodFlags = 0xc4;         // u16 on it
inline constexpr std::uint64_t kHolderAnim = 0x40;       // [actor+0x270] + this, then +0x18, +0x18: the anim player
inline constexpr std::uint64_t kAnimLink = 0x18;
inline constexpr std::uint64_t kAnimSlots = 0x30;        // the anim player's slot list
inline constexpr std::uint64_t kSlotCount = 0x18;        // s32 on the list
inline constexpr std::uint64_t kSlotArray = 0x20;        // the slots
inline constexpr std::uint64_t kSlotStride = 0x18;
inline constexpr std::uint64_t kSlotFlags = 0x10;        // u8 on a slot (bit 3: what bit 17 sets)
inline constexpr std::uint64_t kActorFlags4a8 = 0x4a8;   // u32 (bit 9 out of range, bit 23 camera, bit 24 bone bind)
inline constexpr std::size_t kSlotsShown = 4;
inline constexpr std::uint64_t kEveryUs = 3'000'000;     // one line per copy at most this often
inline constexpr int kPerScene = 40;                     // and at most this many lines a scene

// One held copy as the walk read it.
struct Look {
    std::string name;
    std::uint8_t owner = 0;
    std::uint32_t state = 0;                      // actor +0x2c
    std::optional<std::uint32_t> requests;        // actor +0x464
    std::optional<std::uint16_t> lod;             // LOD flags
    std::optional<std::uint32_t> flags4a8;        // actor +0x4a8
    std::optional<std::int32_t> slot_count;       // anim player's slots (nothing: no anim player read)
    std::vector<std::uint8_t> slot_flags;         // their u8 +0x10, at most kSlotsShown
    std::optional<Vec3> owner_place;              // the owner's place of it
    Vec3 place{};                                 // ours
    std::optional<Vec3> link;                     // our Link
    std::optional<Vec3> spectate_offset;          // CoopDbno::SpectateOffset (nothing: not spectating)
    bool in_view = false;
};

inline float Apart(const Vec3& a, const Vec3& b) {
    const float dx = a[0] - b[0], dy = a[1] - b[1], dz = a[2] - b[2];
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

// "coop: awake: look 'Enemy_TorchSlug' of player 2: requests 0x28000 (LOD tier bit 17), lod 0x0140, anim slots 2
// [0a 0a], state 4, 4a8 0x00800000, 38.2 m from our Link, 3.1 m from the watched player (spectating), ours 0.1 m
// from the owner's, in view"
inline std::string Text(const Look& l) {
    char buf[512];
    std::string out;
    std::snprintf(buf, sizeof buf, "coop: awake: look '%s' of player %u: requests ", l.name.c_str(),
                  static_cast<unsigned>(l.owner));
    out += buf;
    if (l.requests) {
        std::snprintf(buf, sizeof buf, "0x%x%s", static_cast<unsigned>(*l.requests),
                      (*l.requests & kModelTierBit) != 0 ? " (LOD tier bit 17)" : "");
        out += buf;
    } else {
        out += "not read";
    }
    if (l.lod) {
        std::snprintf(buf, sizeof buf, ", lod 0x%04x", static_cast<unsigned>(*l.lod));
    } else {
        std::snprintf(buf, sizeof buf, ", lod not read");
    }
    out += buf;
    if (l.slot_count) {
        std::snprintf(buf, sizeof buf, ", anim slots %d [", static_cast<int>(*l.slot_count));
        out += buf;
        for (std::size_t i = 0; i < l.slot_flags.size(); ++i) {
            std::snprintf(buf, sizeof buf, "%s%02x", i == 0 ? "" : " ", static_cast<unsigned>(l.slot_flags[i]));
            out += buf;
        }
        out += "]";
    } else {
        out += ", no anim player";
    }
    std::snprintf(buf, sizeof buf, ", state %u", static_cast<unsigned>(l.state));
    out += buf;
    if (l.flags4a8) {
        std::snprintf(buf, sizeof buf, ", 4a8 0x%08x", static_cast<unsigned>(*l.flags4a8));
        out += buf;
    }
    const Vec3 at = l.owner_place.value_or(l.place);
    if (l.link) {
        std::snprintf(buf, sizeof buf, ", %.1f m from our Link", static_cast<double>(Apart(*l.link, at)));
        out += buf;
        if (l.spectate_offset) {
            const Vec3 watched{(*l.link)[0] + (*l.spectate_offset)[0], (*l.link)[1] + (*l.spectate_offset)[1],
                               (*l.link)[2] + (*l.spectate_offset)[2]};
            std::snprintf(buf, sizeof buf, ", %.1f m from the watched player (spectating)",
                          static_cast<double>(Apart(watched, at)));
            out += buf;
        }
    } else {
        out += ", our Link not read";
    }
    if (l.owner_place) {
        std::snprintf(buf, sizeof buf, ", ours %.1f m from the owner's", static_cast<double>(Apart(l.place, *l.owner_place)));
        out += buf;
    }
    out += l.in_view ? ", in view" : ", out of view";
    return out;
}

// When a held copy gets a line: while we spectate, or when it has bit 17; at most every kEveryUs a copy and
// kPerScene a scene.
class Gate {
public:
    bool Want(std::uint64_t address, bool spectating, std::optional<std::uint32_t> requests, const std::string& scene,
              std::uint64_t now_us) {
        if (scene != scene_) {
            scene_ = scene;
            last_.clear();
            said_ = 0;
        }
        if (!spectating && !(requests && (*requests & kModelTierBit) != 0)) {
            return false;
        }
        if (said_ >= kPerScene) {
            return false;
        }
        const auto it = last_.find(address);
        if (it != last_.end() && now_us - it->second < kEveryUs) {
            return false;
        }
        last_[address] = now_us;
        ++said_;
        return true;
    }

private:
    std::string scene_;
    std::unordered_map<std::uint64_t, std::uint64_t> last_;
    int said_ = 0;
};

}  // namespace CoopCopyLook
