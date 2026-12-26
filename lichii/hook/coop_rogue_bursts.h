// SPDX-License-Identifier: GPL-3.0-or-later
//
// The Trial's one-shot bursts (design-trial-powers-0152 "Changes 2", P2a): one row a look. A new look is a new row, no new
// code. CoopRogueFx::Bands::Burst shows one (coop_rogue_fx.h).
//
// Every set is in the game's always-loaded effect file (Effect/static), so a burst asks for no file in any scene
// (tools/puppet_pack/tests/test_elink.py checks the table against the game's file). Several of these sets have an emitter
// that never ends by itself: each burst is killed at the end of its `life`.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace CoopRogueFx {

enum class BurstId : std::uint8_t {
    stun, shock, freeze, thaw, burn,           // a condition begins at a foe; thaw: its ice breaks
    hit, hit_storm, hit_frost, hit_flame,      // a hit an upgrade raised, in its element's colour
    landing, bolt, chill, flames, spin, guard  // a power at its place
};

struct Burst {
    std::string_view name = {};              // the dev command's word
    std::string_view set = {};
    std::string_view spare = {};             // when no loaded file has `set` (a changed game file)
    std::array<float, 3> colour{1.0f, 1.0f, 1.0f};  // times the set's own colours
    float opacity = 1.0f;                    // times the set's own
    float size = 1.0f;                       // the set's scale, times the caller's
    float height = 0.0f;                     // metres above the given place, times the caller's scale
    float life = 0.6f;                       // seconds, then it is killed
    std::string_view sound = {};             // Link's sound key for it, played by the caller, not by the emitter; empty: none
    float volume = 1.0f;                     // of that sound
};

// CHOICE: colours, sizes, heights and lives are by eye from the sets' use in the game; none was seen in a game yet.
inline constexpr std::array<float, 3> kWhite{1.0f, 1.0f, 1.0f}, kStormColour{1.0f, 0.9f, 0.35f},
    kFrostColour{0.45f, 0.8f, 1.0f}, kFlameColour{1.0f, 0.45f, 0.12f};
inline constexpr std::array<Burst, 15> kBursts{{
    // name, set, spare, colour, opacity, size, height, life, sound, volume (the order of BurstId)
    {"stun", "RctHit_DekuNutStun_00", "RctHit_Effective_00", kWhite, 1.0f, 1.0f, 0.8f, 0.8f, "", 1.0f},
    {"shock", "RctHit_Arrow_Light_Finish_00", "Wpn_ItemArrowLight_ShootEnd_00", kStormColour, 1.0f, 1.0f, 0.8f, 0.6f,
     "Condition_ElectricShock", 0.7f},
    {"freeze", "RctHit_Arrow_Ice_Finish_01", "Wpn_ItemArrowIce_ShootEnd_01", kWhite, 1.0f, 1.0f, 0.8f, 0.8f,
     "Condition_Frozen", 0.7f},
    {"thaw", "Wpn_ItemArrowIce_ShootEnd_01", "Wpn_Arrow_Ice_Disappear_00", kFrostColour, 1.0f, 0.8f, 0.8f, 0.6f,
     "Condition_Frozen_End", 0.7f},
    {"burn", "RctHit_Arrow_Fire_Finish_00", "Wpn_ItemArrowFire_ShootEnd_00", kWhite, 1.0f, 1.0f, 0.8f, 0.8f, "", 1.0f},
    {"hit", "RctHit_Effective_00", "RctHit_DekuNutStun_00", kWhite, 1.0f, 1.0f, 0.0f, 0.5f, "", 1.0f},
    {"hit_storm", "RctHit_Effective_00", "RctHit_DekuNutStun_00", kStormColour, 1.0f, 1.0f, 0.0f, 0.5f, "", 1.0f},
    {"hit_frost", "RctHit_Effective_00", "RctHit_DekuNutStun_00", kFrostColour, 1.0f, 1.0f, 0.0f, 0.5f, "", 1.0f},
    {"hit_flame", "RctHit_Effective_00", "RctHit_DekuNutStun_00", kFlameColour, 1.0f, 1.0f, 0.0f, 0.5f, "", 1.0f},
    {"landing", "Wpn_Hammer_ShockWave_00", "Ply_JumpAttackLand_Smoke_00", kWhite, 1.0f, 1.2f, 0.05f, 0.8f, "JumpAttack",
     1.0f},
    {"bolt", "Wpn_ItemArrowLight_ShootEnd_00", "RctHit_Arrow_Light_Finish_00", kStormColour, 1.0f, 1.2f, 0.8f, 0.6f,
     "Condition_ElectricShock", 1.0f},
    {"chill", "Wpn_ItemArrowIce_ShootEnd_01", "RctHit_Arrow_Ice_Finish_01", kWhite, 1.0f, 2.0f, 0.1f, 0.8f,
     "Condition_Frozen", 1.0f},
    {"flames", "Ply_Fire_Burn_S_00", "Ply_Fire_Burn_M_00", kWhite, 1.0f, 0.8f, 0.0f, 3.0f, "", 1.0f},
    {"spin", "Ply_Attack_Rotation_01", "Ply_Attack_Rotation_Light_01", kWhite, 1.0f, 1.5f, 0.75f, 0.6f,
     "RotationCut_ChargeFull", 1.0f},
    {"guard", "RctHit_Ineffective_Guard_Player_00", "RctHit_Effective_00", kWhite, 1.0f, 1.5f, 0.8f, 0.6f, "Guard_Player",
     1.0f},
}};
constexpr const Burst& BurstOf(BurstId id) { return kBursts[static_cast<std::size_t>(id)]; }

}  // namespace CoopRogueFx
