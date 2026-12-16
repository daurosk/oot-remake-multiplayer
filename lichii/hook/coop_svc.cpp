// The emulator side of puppets (coop_svc.h, docs/puppet.md).
#include "coop_svc.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <string>
#include <utility>

#include "common/fs/path_util.h"
#include <fmt/format.h>

#include "common/logging.h"
#include "core/core.h"
#include "core/hle/kernel/k_process.h"
#include "core/hle/kernel/k_thread.h"
#include "core/hle/kernel/kernel.h"
#include "core/loader/nso.h"
#include "core/memory.h"

#include "coop_counters.h"
#include "coop_hold.h"
#include "coop_horse_guard.h"
#include "coop_sites.h"
#include "coop_puppet.h"
#include "coop_ride.h"  // HorseSeatOn (design-epona-native-seat-0144 P4)
#include "coop_core_switches.h"
#include "coop_puppet_config.h"

namespace CoopSvc {
namespace {

constexpr std::uint64_t kOcarinaProgramId = 0x0400486024DEC000ULL;
constexpr std::string_view kMainBuild = "E0F3CCFAF50065AE4EA01EB5AEB13B1A45DA3348";

std::string Env(const char* name) {
#ifdef _MSC_VER
    char* value = nullptr;
    std::size_t size = 0;
    if (_dupenv_s(&value, &size, name) != 0 || value == nullptr) {
        return {};
    }
    std::string out(value);
    std::free(value);
    return out;
#else
    const char* value = std::getenv(name);
    return value != nullptr ? std::string(value) : std::string();
#endif
}

bool EnvOn(const char* name) {
    const auto v = Env(name);
    return !v.empty() && v != "0";
}

bool Wanted() {
    return CoopCoreSwitches::Puppets() || EnvOn("LICHII_COOP_DEBUG_PUPPET") ||
           CoopCoreSwitches::Spawn() || EnvOn("LICHII_COOP_LIVE_EVENTS");
}

std::uint32_t Word(const std::vector<std::uint8_t>& bytes, std::size_t at) {
    std::uint32_t w = 0;
    std::memcpy(&w, bytes.data() + at, sizeof(w));
    return w;
}

class ProcessGuest : public CoopPuppet::Guest {
public:
    explicit ProcessGuest(Core::Memory::Memory& memory) : memory_(memory) {}
    bool Read(std::uint64_t address, void* out, std::size_t size) override {
        if (size == 0) {
            return true;
        }
        if (address + size < address || !memory_.IsValidVirtualAddressRange(address, size)) {
            return false;
        }
        return memory_.ReadBlockUnsafe(address, out, size);
    }
    bool Write(std::uint64_t address, const void* in, std::size_t size) override {
        if (size == 0) {
            return true;
        }
        if (address + size < address || !memory_.IsValidVirtualAddressRange(address, size)) {
            return false;
        }
        return memory_.WriteBlockUnsafe(address, in, size);
    }
    bool Fetch32(std::uint64_t address, std::uint32_t set, std::uint32_t clear, std::uint32_t* before) override {
        if ((address & 3) != 0 || !memory_.IsValidVirtualAddressRange(address, sizeof(std::uint32_t))) {
            return false;
        }
        auto* word = reinterpret_cast<std::uint32_t*>(memory_.GetPointerSilent(address));
        if (word == nullptr) {
            return false;
        }
        std::atomic_ref<std::uint32_t> a(*word);
        std::uint32_t old = a.load(std::memory_order_relaxed);
        while (!a.compare_exchange_weak(old, (old | set) & ~clear, std::memory_order_acq_rel, std::memory_order_relaxed)) {
        }
        if (before != nullptr) {
            *before = old;
        }
        return true;
    }

private:
    Core::Memory::Memory& memory_;
};


} // namespace

namespace {
std::mutex g_refusal_mutex;
std::string g_refusal;  // guarded: why co-op is off in this game (Refusal())

void SetRefusal(std::string why) {
    std::lock_guard lock(g_refusal_mutex);
    g_refusal = std::move(why);
}

} // namespace

std::string Refusal() {
    std::lock_guard lock(g_refusal_mutex);
    return g_refusal;
}

void PatchMain(std::uint64_t title_id, std::string_view module, std::string_view build_id,
               const std::vector<std::uint8_t>& original, std::vector<std::uint8_t>& out) {
    if (title_id != kOcarinaProgramId || module != "main") {
        return;
    }
    SetRefusal({});  // a new game start
    constexpr std::size_t header = sizeof(Loader::NSOHeader);
    if (build_id == kMainBuild && original.size() >= header + kCaveEnd &&
        out.size() >= header + kCaveEnd) {
        // No game mods with co-op (issue 136): a mod that patches the game's
        // code where co-op does would break one or the other. Checked always,
        // so co-op stays off with any such mod, puppets on or not.
        if (const auto changed = CoopSites::ChangedSite(out, header)) {
            char where[24];
            std::snprintf(where, sizeof where, "%#llx", static_cast<unsigned long long>(*changed));
            SetRefusal(std::string("main+") + where);
            LOG_WARNING(Loader,
                        "    - Skipping \"coop puppet\": main+{} is not the game's own (a game "
                        "mod patches it); co-op stays off. Remove or turn off the game's mods.",
                        where);
            return;
        }
    }
    if (!Wanted()) {
        return;
    }
    if (build_id != kMainBuild) {
        LOG_WARNING(Loader, "    - Skipping \"coop puppet\": build id {} is not {}", build_id,
                    kMainBuild);
        return;
    }
    const std::size_t cave = header + kCaveOffset;
    if (original.size() < header + kCaveEnd || out.size() < header + kCaveEnd) {
        LOG_WARNING(Loader, "    - Skipping \"coop puppet\": main is too small");
        return;
    }
    for (const auto& h : kHooks) {
        const std::size_t at = header + h.offset;
        if (Word(original, at) != h.original || Word(out, at) != h.original) {
            LOG_WARNING(Loader,
                        "    - Skipping \"coop puppet\": main+{:#x} holds {:#010x} (patched "
                        "{:#010x}), expected {:#010x}",
                        h.offset, Word(original, at), Word(out, at), h.original);
            return;
        }
    }
    for (std::size_t i = cave; i < cave + kCave.size(); ++i) {
        if (original[i] != 0) {  // `out` was checked by ChangedSite
            LOG_WARNING(Loader, "    - Skipping \"coop puppet\": main+{:#x} is not free",
                        i - header);
            return;
        }
    }
    for (const auto& h : kHooks) {
        const std::uint32_t call = HookWord(h.offset);
        std::memcpy(out.data() + header + h.offset, &call, sizeof(call));
    }
    std::memcpy(out.data() + cave, kCave.data(), kCave.size());
    LOG_INFO(Loader,
             "    - Applying \"coop puppet\": bl {:#x} at main+{:#x} and main+{:#x}, {} bytes "
             "of cave",
             kCaveOffset, kHooks[0].offset, kHooks[1].offset, kCave.size());
    // The AI hold's own cave and hook (coop_hold.h), when asked for.
    // (design-epona-native-seat-0144: another player's horse copy is held with it; P4: on unless LICHII_COOP_HORSE_SEAT=0.)
    if (EnvOn("LICHII_COOP_OBJECTS_AI_HOLD") || CoopRide::HorseSeatOn()) {
        const std::size_t at = header + CoopHold::kHookOffset;
        if (Word(original, at) != CoopHold::kHookOriginal ||
            Word(out, at) != CoopHold::kHookOriginal) {
            LOG_WARNING(Loader, "    - Skipping \"coop ai hold\": main+{:#x} holds {:#010x}",
                        CoopHold::kHookOffset, Word(out, at));
        } else {
            const std::uint32_t call = CoopHold::HookWord();
            std::memcpy(out.data() + at, &call, sizeof(call));
            std::memcpy(out.data() + header + CoopHold::kCaveOffset, CoopHold::kCave.data(),
                        CoopHold::kCave.size());
            LOG_INFO(Loader, "    - Applying \"coop ai hold\": bl {:#x} at main+{:#x}",
                     CoopHold::kCaveOffset, CoopHold::kHookOffset);
        }
    }
    // Looping platforms' pause counters (coop_counters.h, Hot Onion's
    // method): on with the cave unless LICHII_COOP_PLATFORMS=0.
    if (Env("LICHII_COOP_PLATFORMS") != "0") {
        const std::size_t at = header + CoopCounters::kStartOffset;
        const std::size_t cave_at = header + CoopCounters::kCaveOffset;
        bool room = cave_at + CoopCounters::kCave.size() <= original.size() &&
                    header + CoopCounters::kRingPointer + 8 <= original.size();
        for (std::size_t i = cave_at; room && i < cave_at + CoopCounters::kCave.size(); ++i) {
            room = original[i] == 0 && out[i] == 0;
        }
        for (std::size_t i = 0; room && i < 8; ++i) {
            const std::size_t p = header + CoopCounters::kRingPointer + i;
            room = original[p] == 0 && out[p] == 0;
        }
        if (Word(original, at) != CoopCounters::kStartOriginal ||
            Word(out, at) != CoopCounters::kStartOriginal || !room) {
            LOG_WARNING(Loader, "    - Skipping \"coop counters\": main+{:#x} holds {:#010x}{}",
                        CoopCounters::kStartOffset, Word(out, at), room ? "" : ", cave not room");
        } else {
            const std::uint32_t jump = CoopCounters::HookWord();
            std::memcpy(out.data() + at, &jump, sizeof(jump));
            std::memcpy(out.data() + cave_at, CoopCounters::kCave.data(), CoopCounters::kCave.size());
            LOG_INFO(Loader, "    - Applying \"coop counters\": b {:#x} at main+{:#x}",
                     CoopCounters::kCaveOffset, CoopCounters::kStartOffset);
        }
    }
    // design-epona-native-seat-0144 P2: the horse guard (coop_horse_guard.h), P4: on unless LICHII_COOP_HORSE_SEAT=0.
    // All three entries or none: words as shipped and the cave and its table zero (room), else left out with a line.
    if (CoopRide::HorseSeatOn()) {
        namespace hg = CoopHorseGuard;
        const std::size_t cave_at = header + hg::kCaveOffset;
        const std::size_t table_at = header + hg::kTableOffset;
        bool room = cave_at + hg::kCave.size() <= table_at && table_at + hg::kTableSize <= original.size() &&
                    table_at + hg::kTableSize <= header + kCaveEnd;
        for (std::size_t i = cave_at; room && i < table_at + hg::kTableSize; ++i) {
            room = original[i] == 0 && out[i] == 0;
        }
        const hg::Entry* bad = nullptr;
        for (const hg::Entry& e : hg::kEntries) {
            if (!bad && (Word(original, header + e.offset) != e.original || Word(out, header + e.offset) != e.original)) {
                bad = &e;
            }
        }
        if (bad || !room) {
            LOG_WARNING(Loader, "    - Skipping \"coop horse guard\": {}", bad ? fmt::format("main+{:#x} holds {:#010x}",
                        bad->offset, Word(out, header + bad->offset)) : std::string("cave not room"));
        } else {
            for (const hg::Entry& e : hg::kEntries) {
                const std::uint32_t jump = hg::HookWord(e);
                std::memcpy(out.data() + header + e.offset, &jump, sizeof(jump));
            }
            std::memcpy(out.data() + cave_at, hg::kCave.data(), hg::kCave.size());
            LOG_INFO(Loader, "    - Applying \"coop horse guard\": b {:#x} at main+{:#x}, {:#x}, {:#x}", hg::kCaveOffset,
                     hg::kEntries[0].offset, hg::kEntries[1].offset, hg::kEntries[2].offset);
        }
    }
    if (CoopCoreSwitches::Puppets() || EnvOn("LICHII_COOP_DEBUG_PUPPET")) {
        CoopPuppetConfig::Configure();  // the cave may be here for the other callers alone
    }
}

bool Call(Core::System& system, std::uint32_t imm, std::array<std::uint64_t, 8>& args) {
    if (imm != kPuppetSvc) {
        return false;
    }
    auto& process = Kernel::GetCurrentProcess(system.Kernel());
    if (!process.Is64Bit() || process.GetProgramId() != kOcarinaProgramId) {
        return false;
    }
    ProcessGuest guest(process.GetMemory());
    const auto now_ms = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch())
            .count());
    const std::uint64_t buffer = args[0];
    // The puppet director, then the others by order (coop_callers.h).
    auto call = CoopCallers::Next(guest, args[2] != 0, args[1], now_ms);
    // Looks G3: a call with Call::hold_one needs its byte held around the game call itself (CoopCallers::HoldOne),
    // which this cave makes after we return: it is answered as the game refusing it (x0 0), never made here.
    while (call && call->hold_one != 0) {
        call = CoopCallers::Next(guest, true, 0, now_ms);
    }
    if (!call) {
        args[0] = 0;
        return true;
    }
    const bool ok =
        guest.Write(buffer + kBufferStack, call->stack.data(), sizeof(call->stack)) &&
        guest.Write(buffer + kBufferFunction, &call->function, sizeof(call->function)) &&
        guest.Write(buffer + kBufferRegisters, call->x.data(), sizeof(call->x)) &&
        guest.Write(buffer + kBufferS0, &call->s0, sizeof(call->s0));
    args[0] = ok ? 1 : 0;
    return true;
}

} // namespace CoopSvc
