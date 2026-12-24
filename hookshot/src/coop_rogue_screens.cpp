// SPDX-License-Identifier: GPL-3.0-or-later
// Trial of Courage: our screens' run lifetime (coop_rogue_screens.h).
#include "coop_rogue_screens.h"

#include <cstdio>
#include <cstring>

namespace CoopRogueScreens {

namespace nui = CoopNativeUi;

namespace {

template <typename T>
bool ReadValue(nui::Game& game, std::uint64_t address, T& out) {
    return game.Read(address, &out, sizeof out);
}

std::uint32_t Rotl(std::uint32_t x, int r) { return (x << r) | (x >> (32 - r)); }

// Up (opening or open) or an open asked (coop_native_ui.cpp UpOrAsked's reading).
bool UpOrAsked(nui::Game& game, std::uint64_t screen) {
    std::int8_t request = 0;
    std::uint8_t state = 0;
    if (!ReadValue(game, screen + nui::addr::kScreenRequest, request) ||
        !ReadValue(game, screen + nui::addr::kScreenState, state)) {
        return false;
    }
    return ((state == 1 || state == nui::addr::kStateOpen) && request >= 0) || (state == 0 && request >= 1);
}

}  // namespace

std::uint32_t NameHash(std::string_view name) {
    constexpr std::uint32_t c1 = 0xcc9e2d51, c2 = 0x1b873593;
    const auto* p = reinterpret_cast<const unsigned char*>(name.data());
    const std::size_t n = name.size();
    std::uint32_t h = 0;
    std::size_t i = 0;
    for (; i + 4 <= n; i += 4) {
        std::uint32_t k = static_cast<std::uint32_t>(p[i]) | (static_cast<std::uint32_t>(p[i + 1]) << 8) |
                          (static_cast<std::uint32_t>(p[i + 2]) << 16) | (static_cast<std::uint32_t>(p[i + 3]) << 24);
        k = Rotl(k * c1, 15) * c2;
        h = Rotl(h ^ k, 13) * 5 + 0xe6546b64;
    }
    std::uint32_t k = 0;
    switch (n & 3) {
    case 3: k ^= static_cast<std::uint32_t>(p[i + 2]) << 16; [[fallthrough]];
    case 2: k ^= static_cast<std::uint32_t>(p[i + 1]) << 8; [[fallthrough]];
    case 1:
        k ^= p[i];
        h ^= Rotl(k * c1, 15) * c2;
    }
    h ^= static_cast<std::uint32_t>(n);
    h ^= h >> 16;
    h *= 0x85ebca6b;
    h ^= h >> 13;
    h *= 0xc2b2ae35;
    h ^= h >> 16;
    return h;
}

bool Lifetime::Ready(nui::Game& game, std::string_view build) {
    if (ready_ != 0) return ready_ > 0;
    ready_ = -1;
    if (build.substr(0, kBuild.size()) != kBuild) {
        Say("not made: another game build (" + std::string(build.substr(0, 16)) + ")");
        return false;
    }
    for (const auto& [off, word] : addr::kWords) {
        std::uint32_t got = 0;
        if (!ReadValue(game, game.At(off), got) || got != word) {
            char b[96];
            std::snprintf(b, sizeof b, "not made: main+%#llx is %#x, not %#x", static_cast<unsigned long long>(off),
                          got, word);
            Say(b);
            return false;
        }
    }
    const auto block = game.Call(game.At(nui::addr::kMalloc), {pane_.size() + 1, 0, 0, 0, 0});
    if (!block || *block == 0 || !game.Write(*block, pane_.c_str(), pane_.size() + 1)) {
        Say("not made: the game gave no memory");
        return false;
    }
    name_block_ = *block;
    ready_ = 1;
    return true;
}

std::uint64_t Lifetime::Manager(nui::Game& game) {
    std::uint64_t global = 0, manager = 0;
    if (!ReadValue(game, game.At(addr::kManagerSlot), global) || global == 0 || !ReadValue(game, global, manager)) {
        return 0;
    }
    return manager;
}

std::uint64_t Lifetime::Find(nui::Game& game) {
    found_gen_ = nui::PlayUiGeneration();
    return name_block_ == 0 ? 0 : nui::ScreenByVtableName(game, nui::addr::kInfoVtable, name_block_);
}

bool Lifetime::Closed(nui::Game& game, std::uint64_t screen) {
    std::uint8_t state = 0;
    std::int8_t pending = 0;
    return ReadValue(game, screen + addr::kScreenState, state) &&
           ReadValue(game, screen + addr::kScreenPending, pending) && state == 0 && pending <= 0;
}

void Lifetime::Unload(nui::Game& game, const char* why) {
    screen_ptr_ = 0;   // (every pointer of ours dropped this same step)
    const std::uint64_t manager = Manager(game);
    if (manager == 0) {
        Say(std::string("not unloaded (") + why + "): no screen manager");
        return;
    }
    ++calls_;
    game.Call(game.At(addr::kUnload), {manager, NameHash(screen_), 0, 0, 0});
    heap_ask_ = true;
    Say(std::string("unloaded (") + why + ")");
}

State Lifetime::Step(nui::Game& game, bool want, std::string_view build, std::uint64_t now_ms) {
    if (nui::PlayUiDown()) {   // (a scene load or the title: no screen is called into; found again after)
        screen_ptr_ = 0;
        return state_;
    }
    switch (state_) {
    case State::none: {
        if (!want) return state_;
        if (!Ready(game, build)) {
            state_ = State::failed;
            return state_;
        }
        const std::uint64_t manager = Manager(game);
        if (manager == 0) {
            Say("not made: no screen manager");
            state_ = State::failed;
            return state_;
        }
        if ((screen_ptr_ = Find(game)) != 0) {   // (made already: by an earlier run of ours that was not unloaded)
            state_ = State::made;
            Say("found made already");
            return state_;
        }
        ++calls_;
        game.Call(game.At(addr::kMake), {manager, NameHash(screen_), 0, 0, 0});
        state_ = State::making;
        asked_ms_ = now_ms;
        steps_ = 0;
        return state_;
    }
    case State::making: {
        ++steps_;
        if ((screen_ptr_ = Find(game)) != 0) {
            state_ = State::made;
            heap_ask_ = true;
            Say("made after " + std::to_string(steps_) + " steps (" + std::to_string(now_ms - asked_ms_) + " ms)");
            return state_;
        }
        if (now_ms - asked_ms_ < kMakeWaitMs) return state_;
        Say("not made");
        Unload(game, "what the make left");
        state_ = State::failed;
        return state_;
    }
    case State::made:
        if (want) {
            if (Screen() == 0 || !nui::ScreenLive(screen_ptr_)) screen_ptr_ = Find(game);
            return state_;
        }
        state_ = State::closing;
        [[fallthrough]];
    case State::closing: {
        const std::uint64_t screen = Find(game);
        if (screen != 0 && !Closed(game, screen)) {
            std::uint64_t vtable = 0, fn = 0;
            // (open or an open asked: shut once; already closing: wait for it)
            if (!shut_asked_ && UpOrAsked(game, screen) && ReadValue(game, screen, vtable) && vtable != 0 &&
                ReadValue(game, vtable + nui::addr::kSlotClose * 8ull, fn) && fn != 0) {
                shut_asked_ = true;
                game.Call(fn, {screen, ~0ull, 0, 0, 0});   // (shut first; unloaded a later step, once closed)
            }
            screen_ptr_ = 0;
            return state_;
        }
        shut_asked_ = false;
        Unload(game, "not needed");
        state_ = State::none;
        return state_;
    }
    case State::failed:
        if (!want) state_ = State::none;   // (asked again later: tried again)
        return state_;
    }
    return state_;
}

}  // namespace CoopRogueScreens
