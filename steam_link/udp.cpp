// SPDX-License-Identifier: MIT
// squadala-steam-link: a separate program, MIT-licensed (steam_link/LICENSE), not part of the GPL co-op code.
#include "udp.hpp"

#include <utility>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <mswsock.h>
#ifndef SIO_UDP_CONNRESET
#define SIO_UDP_CONNRESET _WSAIOW(IOC_VENDOR, 12)
#endif
using socklen_t = int;
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace sqsl {
namespace {
constexpr std::uint32_t kLoopback = 0x7F000001u;

#ifdef _WIN32
using Native = SOCKET;
Native native(std::intptr_t h) { return static_cast<SOCKET>(h); }
constexpr std::intptr_t kNone = static_cast<std::intptr_t>(INVALID_SOCKET);
void close_native(std::intptr_t h) { closesocket(native(h)); }
#else
using Native = int;
Native native(std::intptr_t h) { return static_cast<int>(h); }
constexpr std::intptr_t kNone = -1;
void close_native(std::intptr_t h) { ::close(native(h)); }
#endif
}  // namespace

bool net_start(std::string& why) {
#ifdef _WIN32
  WSADATA data;
  if (WSAStartup(MAKEWORD(2, 2), &data) != 0) {
    why = "the network did not start (WSAStartup)";
    return false;
  }
#else
  (void)why;
#endif
  return true;
}

Udp::~Udp() { close(); }

Udp::Udp(Udp&& other) noexcept
    : handle_(std::exchange(other.handle_, kNone)), port_(std::exchange(other.port_, std::uint16_t{0})) {}

Udp& Udp::operator=(Udp&& other) noexcept {
  if (this != &other) {
    close();
    handle_ = std::exchange(other.handle_, kNone);
    port_ = std::exchange(other.port_, std::uint16_t{0});
  }
  return *this;
}

bool Udp::is_open() const { return handle_ != kNone && handle_ != -1; }

void Udp::close() {
  if (is_open()) close_native(handle_);
  handle_ = kNone;
  port_ = 0;
}

bool Udp::open(std::uint16_t port, std::string& why) {
  close();
  const Native s = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
#ifdef _WIN32
  if (s == INVALID_SOCKET) {
#else
  if (s < 0) {
#endif
    why = "no UDP socket";
    return false;
  }
  handle_ = static_cast<std::intptr_t>(s);
  sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_port = htons(port);
  a.sin_addr.s_addr = htonl(kLoopback);
  if (::bind(s, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0) {
    why = "127.0.0.1 port " + std::to_string(port) + " is taken";
    close();
    return false;
  }
  socklen_t len = sizeof a;
  ::getsockname(s, reinterpret_cast<sockaddr*>(&a), &len);
  port_ = ntohs(a.sin_port);
  int buffer = 1 << 20;
  ::setsockopt(s, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&buffer), sizeof buffer);
  ::setsockopt(s, SOL_SOCKET, SO_SNDBUF, reinterpret_cast<const char*>(&buffer), sizeof buffer);
#ifdef _WIN32
  u_long on = 1;
  ioctlsocket(s, FIONBIO, &on);
  // A datagram to a closed port must not make the next receive fail (WSAECONNRESET).
  BOOL off = FALSE;
  DWORD got = 0;
  WSAIoctl(s, SIO_UDP_CONNRESET, &off, sizeof off, nullptr, 0, &got, nullptr, nullptr);
#else
  ::fcntl(s, F_SETFL, ::fcntl(s, F_GETFL, 0) | O_NONBLOCK);
#endif
  return true;
}

bool Udp::send_to(std::uint16_t to_port, const void* data, std::size_t size) {
  if (!is_open() || to_port == 0) return false;
  sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_port = htons(to_port);
  a.sin_addr.s_addr = htonl(kLoopback);
  const auto sent = ::sendto(native(handle_), static_cast<const char*>(data), static_cast<int>(size), 0,
                             reinterpret_cast<sockaddr*>(&a), sizeof a);
  return sent >= 0 && static_cast<std::size_t>(sent) == size;
}

int Udp::receive(void* buf, std::size_t cap, std::uint16_t& from_port) {
  if (!is_open()) return -1;
  sockaddr_in a{};
  socklen_t len = sizeof a;
  const auto got = ::recvfrom(native(handle_), static_cast<char*>(buf), static_cast<int>(cap), 0,
                              reinterpret_cast<sockaddr*>(&a), &len);
  if (got < 0) return -1;
  if (a.sin_family != AF_INET || ntohl(a.sin_addr.s_addr) != kLoopback) return -2;
  from_port = ntohs(a.sin_port);
  return static_cast<int>(got);
}

void wait_readable(const std::vector<const Udp*>& sockets, int ms) {
  fd_set set;
  FD_ZERO(&set);
  Native top = 0;
  bool any = false;
  for (const Udp* u : sockets) {
    if (u == nullptr || !u->is_open()) continue;
    const Native s = native(u->handle());
    FD_SET(s, &set);
    if (s > top) top = s;
    any = true;
  }
  timeval tv{};
  tv.tv_sec = ms / 1000;
  tv.tv_usec = (ms % 1000) * 1000;
  if (!any) {
#ifdef _WIN32
    Sleep(static_cast<DWORD>(ms));
#else
    ::select(0, nullptr, nullptr, nullptr, &tv);
#endif
    return;
  }
  ::select(static_cast<int>(top + 1), &set, nullptr, nullptr, &tv);
}

}  // namespace sqsl
