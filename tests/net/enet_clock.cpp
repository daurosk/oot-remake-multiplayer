#include "enet_clock.hpp"

#include <atomic>

namespace {
std::atomic<bool> held{false};
std::atomic<enet_uint32> held_ms{0};
}  // namespace

extern "C" enet_uint32 coop_test_enet_time_get(void) { return held ? held_ms.load() : enet_time_get(); }

namespace coop_test {

EnetClock::EnetClock(enet_uint32 ms) {
  held_ms = ms;
  held = true;
}
EnetClock::~EnetClock() { held = false; }
void EnetClock::set(enet_uint32 ms) { held_ms = ms; }

}  // namespace coop_test
