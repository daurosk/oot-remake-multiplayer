// SPDX-License-Identifier: MIT
// squadala-steam-link: a separate program, MIT-licensed (steam_link/LICENSE), not part of the GPL co-op code.
// Loopback UDP sockets (127.0.0.1 only): the control line to the game and the game's datagrams.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace sqsl {

bool net_start(std::string& why);   // WSAStartup on Windows; nothing elsewhere

class Udp {
 public:
  Udp() = default;
  ~Udp();
  Udp(const Udp&) = delete;
  Udp& operator=(const Udp&) = delete;
  Udp(Udp&& other) noexcept;
  Udp& operator=(Udp&& other) noexcept;

  // Binds 127.0.0.1:port (0: any free port), non-blocking.
  bool open(std::uint16_t port, std::string& why);
  bool is_open() const;
  std::uint16_t port() const { return port_; }
  bool send_to(std::uint16_t to_port, const void* data, std::size_t size);
  // A datagram from 127.0.0.1 into buf: its size, -1 when none is waiting. from_port: its sender's port.
  // Datagrams from any other address are read and dropped (-2).
  int receive(void* buf, std::size_t cap, std::uint16_t& from_port);
  std::intptr_t handle() const { return handle_; }
  void close();

 private:
  std::intptr_t handle_ = -1;
  std::uint16_t port_ = 0;
};

// Waits up to ms for one of the sockets to have a datagram.
void wait_readable(const std::vector<const Udp*>& sockets, int ms);

}  // namespace sqsl
