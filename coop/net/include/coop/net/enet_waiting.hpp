#pragma once

// ENet's count of a peer's waiting data, kept true (issue 175).
//
// ENet adds every packet that waits in a peer's incoming queues to
// peer->totalWaitingData and refuses new packets from that peer once it
// reaches host->maximumWaitingData. ENet 1.3.18 subtracts a packet only when
// it is handed to us (enet_peer_receive). An unreliable message that never
// becomes whole (one of its fragments lost on the way) is thrown away by
// enet_peer_remove_incoming_commands without being subtracted, so over a line
// that loses packets the count only grows. At the cap ENet refuses everything
// from that peer, reliable packets too, and does not acknowledge them: the
// other side resends until its 10 s timeout and the player is dropped. A
// reconnect sets the count to 0 and it starts again.
//
// The caps stay (they bound what a peer can make us hold); after each service
// round the count is set to what really waits, so only real data counts.

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <enet/enet.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>

#include "coop/protocol/messages/flags.hpp"

// Written against ENet 1.3.18's peer.c (its list layout, and where it adds to
// and takes from the count). A new ENet: check those again, then change this.
static_assert(ENET_VERSION == ENET_VERSION_CREATE(1, 3, 18),
              "check coop/net/enet_waiting.hpp against the new ENet's peer.c");

namespace coop::net {

// Bytes of the packets that really wait in `peer`'s queues: not yet whole or
// not yet in order on each channel, and whole ones not yet handed to us.
inline std::size_t waiting_bytes(const ENetPeer& peer) {
  std::size_t total = 0;
  auto add = [&total](const ENetList& list) {
    for (const ENetListNode* node = list.sentinel.next; node != &list.sentinel; node = node->next) {
      const auto* command = reinterpret_cast<const ENetIncomingCommand*>(node);
      if (command->packet != nullptr) total += command->packet->dataLength;
    }
  };
  for (std::size_t i = 0; i < peer.channelCount; ++i) {
    add(peer.channels[i].incomingReliableCommands);
    add(peer.channels[i].incomingUnreliableCommands);
  }
  add(peer.dispatchedCommands);
  return total;
}

// What we gave ENet for `peer` that it still holds (row 260): queued and not
// sent yet, and reliable sent but not acknowledged. ENet bounds none of it: a
// reliable send past the peer's window stays queued (protocol.c, windowSize),
// so to a peer that takes less than we send this only grows. Each command's
// fragmentLength: a whole message's length, or one fragment's.
inline std::size_t outgoing_bytes(const ENetPeer& peer) {
  std::size_t total = 0;
  auto add = [&total](const ENetList& list) {
    for (const ENetListNode* node = list.sentinel.next; node != &list.sentinel; node = node->next) {
      total += reinterpret_cast<const ENetOutgoingCommand*>(node)->fragmentLength;
    }
  };
  add(peer.outgoingCommands);
  add(peer.outgoingSendReliableCommands);
  add(peer.sentReliableCommands);
  return total;
}

// Past this much held for a peer, unreliable messages to it (samples, poses:
// the next one replaces them) are not queued; reliable ones still are. Above
// the largest backlog normal play makes: the host's whole save outbox (four
// saves of up to protocol::kMaxSaveBytes, save::kMaxOutboxParts, checked in
// save_transfer.hpp) and 2 MiB more, so puppets never stop while saves are in
// flight (review-01112-d).
inline constexpr std::size_t kSlowPeerBytes = 4 * std::size_t{protocol::kMaxSaveBytes} + (std::size_t{2} << 20);
// Past this much the peer is dropped (it reconnects; the server tells it why:
// kDisconnectBacklog): held for it any longer, the memory would only grow.
inline constexpr std::size_t kMaxOutgoingBytes = std::size_t{16} << 20;
static_assert(kSlowPeerBytes < kMaxOutgoingBytes);

// Sets peer->totalWaitingData to what really waits. Returns the bytes ENet
// had counted too many (the packets it threw away without subtracting).
inline std::size_t mend_waiting_data(ENetPeer& peer) {
  const std::size_t real = waiting_bytes(peer);
  const std::size_t extra = peer.totalWaitingData > real ? peer.totalWaitingData - real : 0;
  peer.totalWaitingData = real;
  return extra;
}

// Steam ways (design-direct-connection-0144 phase 2): a datagram whose ENet header names this peer (its incoming
// peer id); never a CONNECT (it names no peer yet). Only such a datagram from a player's other way is handed to it.
inline bool addressed_to(const ENetPeer& peer, std::span<const std::uint8_t> datagram) {
  if (datagram.size() < 2) return false;
  const auto id = static_cast<enet_uint16>((datagram[0] << 8) | datagram[1]) &
                  static_cast<enet_uint16>(~(ENET_PROTOCOL_HEADER_FLAG_MASK | ENET_PROTOCOL_HEADER_SESSION_MASK));
  return id == peer.incomingPeerID;
}

// Steam ways (design-direct-connection-0144 phase 2): the peer was moved to another way; the reliable commands still
// unacknowledged went on the old one, perhaps a dead one, with a resend time doubled by every loss there. They go
// again at the next service, with the peer's own resend time (its round trip + 4 variances) as if sent once: ENet then
// takes up its usual doubling from there. sendAttempts and the peer's time-out counting are not touched.
inline void resend_in_flight(ENetPeer& peer, enet_uint32 service_time) {
  const enet_uint32 fresh = peer.roundTripTime + 4 * peer.roundTripTimeVariance;
  for (ENetListIterator it = enet_list_begin(&peer.sentReliableCommands); it != enet_list_end(&peer.sentReliableCommands);
       it = enet_list_next(it)) {
    auto* command = reinterpret_cast<ENetOutgoingCommand*>(it);
    command->roundTripTimeout = fresh;
    command->sentTime = service_time - fresh;   // (due now)
  }
  if (!enet_list_empty(&peer.sentReliableCommands)) peer.nextTimeout = service_time;
}

// design-enet-backoff-cap-0144: ENet doubles a reliable command's resend wait on every loss, without end. After a
// stall the wait can reach seconds: the message (and all behind it on its channel) comes that late, and once a wait
// is at or past the peer's time-out, the moment it comes due ENet takes that command's old sentTime as the start of
// the silence and ends a link whose acknowledgements arrived a moment ago (protocol.c check_timeouts). So after each
// service round the waits of what we send are held at
//   max(kResendWaitFloorMs, 2 * fresh, quiet / kResendWaitQuietShare)
// fresh = round trip + 4 variances (ENet's own first wait): a slow line keeps one doubling above its round trip;
// quiet = time since the peer last sent anything: a dead line or a peer standing still is not hammered, and a dead
// peer still leaves at its time-out (at most a quarter more). A wait is never raised; nothing changes on the wire.
// A line that has acknowledged nothing for longer than a resend wait (a stall, a dead peer, a hosting game standing
// still, one direction lost) is left to ENet exactly as before: its waits double and ENet checks its time-out on its
// own schedule, so whoever came back from a silence before (a 10 s limit fired after up to 13.8 s, 30 s after up to
// 55 s) still does. The moment acknowledgements flow again (ENet sets earliestTimeout back to 0), the waits are capped.
inline constexpr enet_uint32 kResendWaitFloorMs = 500;
inline constexpr enet_uint32 kResendWaitQuietShare = 4;
// ENet computes 1 << (sendAttempts - 1) at every time-out; held here so the shift stays inside 32 bits.
inline constexpr enet_uint16 kMaxSendAttempts = 30;

inline enet_uint32 resend_wait_cap(const ENetPeer& peer, enet_uint32 service_time) {
  const enet_uint32 fresh = peer.roundTripTime + 4 * peer.roundTripTimeVariance;
  enet_uint32 cap = std::max(kResendWaitFloorMs, 2 * fresh);
  if (peer.lastReceiveTime != 0) {
    const auto quiet = static_cast<std::int32_t>(service_time - peer.lastReceiveTime);   // (wrap-safe)
    if (quiet > 0) cap = std::max(cap, static_cast<enet_uint32>(quiet) / kResendWaitQuietShare);
  }
  return cap;
}

// Holds every waiting reliable command's resend wait at resend_wait_cap, then points peer.nextTimeout at the
// earliest one due in the sent list (ENet follows only the list's first command, so a fresh lost message could
// wait for an older one's long wait).
// Returns false when it left the peer alone (not connected, or nothing acknowledged for a while: see above).
inline bool cap_resend_waits(ENetPeer& peer, enet_uint32 service_time) {
  if (peer.state == ENET_PEER_STATE_DISCONNECTED || peer.state == ENET_PEER_STATE_ZOMBIE) return false;
  const enet_uint32 fresh = peer.roundTripTime + 4 * peer.roundTripTimeVariance;
  if (peer.earliestTimeout != 0 &&
      static_cast<std::int32_t>(service_time - peer.earliestTimeout) >=
          static_cast<std::int32_t>(std::max(kResendWaitFloorMs, 2 * fresh))) {
    return false;
  }
  const enet_uint32 cap = resend_wait_cap(peer, service_time);
  bool any = false;
  enet_uint32 due = 0;
  const auto walk = [&](ENetList& list, bool sent) {
    for (ENetListIterator it = enet_list_begin(&list); it != enet_list_end(&list); it = enet_list_next(it)) {
      auto* command = reinterpret_cast<ENetOutgoingCommand*>(it);
      command->roundTripTimeout = std::min(command->roundTripTimeout, cap);
      command->sendAttempts = std::min(command->sendAttempts, kMaxSendAttempts);
      if (!sent) continue;
      const enet_uint32 at = command->sentTime + command->roundTripTimeout;
      if (!any || static_cast<std::int32_t>(at - due) < 0) due = at;
      any = true;
    }
  };
  walk(peer.sentReliableCommands, true);
  walk(peer.outgoingSendReliableCommands, false);
  walk(peer.outgoingCommands, false);
  if (any) peer.nextTimeout = due;
  return true;
}

}  // namespace coop::net
