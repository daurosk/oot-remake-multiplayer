// ENet's own clock, held by a test: ENet reads the time the test gave, and no time passes inside or between its calls.
//
// enet_time_set only offsets ENet's clock, which runs on in real time: a thread that stands still between setting it
// and ENet's read of it (a PC with 30 compilers running) gave ENet hundreds of ms the test never stepped, and ENet sent
// again what was on its way. coop_protocol_tests links ENet's host.c, peer.c and protocol.c built to read
// coop_test_enet_time_get (tests/CMakeLists.txt): ENet's clock as always, until an EnetClock lives.
#pragma once

#include <enet/enet.h>

namespace coop_test {

struct EnetClock {
  explicit EnetClock(enet_uint32 ms);  // held from here on
  ~EnetClock();                        // ENet's own clock again
  EnetClock(const EnetClock&) = delete;
  EnetClock& operator=(const EnetClock&) = delete;
  void set(enet_uint32 ms);
};

}  // namespace coop_test
