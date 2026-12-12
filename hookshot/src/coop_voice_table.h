// SPDX-License-Identifier: GPL-3.0-or-later
// The voice table's later fields (hos_coop_voice.h). Each counts only when this game's table reaches that field's own end,
// so a field added after it never hides it: a game built before key_held (every 0.14.x game, any v3 game) still gives the
// Microphone row, and a module never reads past the table it was given. Plain, tested (tests/hookshot/module_test.cpp).
#pragma once
#include <cstddef>
#include <cstdint>

#include "hos_coop_voice.h"

namespace CoopVoiceTable {

// mic_list and mic_choose (patch 0009 / patches-v4 0023): the co-op settings' Microphone row.
inline bool HasMicChoose(const HosCoopVoiceApi* api) {
    return api != nullptr && api->size >= offsetof(HosCoopVoiceApi, mic_choose) + sizeof(api->mic_choose) &&
           api->mic_list != nullptr && api->mic_choose != nullptr;
}

// key_held (patches-v4 0044, Linux games only; NULL on Windows).
inline bool HasKeyHeld(const HosCoopVoiceApi* api) {
    return api != nullptr && api->size >= offsetof(HosCoopVoiceApi, key_held) + sizeof(api->key_held) &&
           api->key_held != nullptr;
}

// Push to talk's key as the game reads it (Linux): never while the chat box takes the keys, never without key_held.
inline bool KeyHeldByGame(const HosCoopVoiceApi* api, std::uint32_t vk, bool keys_taken) {
    if (vk == 0 || vk > 255 || keys_taken || !HasKeyHeld(api)) {
        return false;
    }
    return api->key_held(static_cast<unsigned>(vk)) != 0;
}

}  // namespace CoopVoiceTable
