//  SuperTux
//  Copyright (C) 2026 SuperTux Development Team
//
//  This program is free software: you can redistribute it and/or modify
//  it under the terms of the GNU General Public License as published by
//  the Free Software Foundation, either version 3 of the License, or
//  (at your option) any later version.
//
//  This program is distributed in the hope that it will be useful,
//  but WITHOUT ANY WARRANTY; without even the implied warranty of
//  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
//  GNU General Public License for more details.
//
//  You should have received a copy of the GNU General Public License
//  along with this program.  If not, see <http://www.gnu.org/licenses/>.

#pragma once

#include <cstdint>
#include <string>
#include <vector>

struct NetAddress final
{
  uint32_t ipv4_host_order = 0;
  uint16_t port = 0;

  bool is_valid() const { return ipv4_host_order != 0 && port != 0; }
  bool operator==(const NetAddress& other) const
  {
    return ipv4_host_order == other.ipv4_host_order && port == other.port;
  }
  bool operator!=(const NetAddress& other) const
  {
    return !(*this == other);
  }
};

/** Encodes/decodes human-friendly P2P room codes so players can connect
    simply by typing a short code instead of raw IP addresses and ports. */
class RoomCode final
{
public:
  static constexpr uint16_t DEFAULT_PORT = 27886;

public:
  /** Encode an IPv4 address (host byte order) and port into a short room code
      such as "ABCD-EFGH" (when using DEFAULT_PORT) or "ABCD-EFGH-IJKL". */
  static std::string encode(uint32_t ipv4_host_order, uint16_t port = DEFAULT_PORT);
  static std::string encode(const NetAddress& addr);

  /** Decode a room code OR a raw "ip:port" / "ip" string into a NetAddress.
      Returns an invalid NetAddress (is_valid() == false) on failure. */
  static NetAddress decode(const std::string& code_or_ip);

  /** Normalize user input (uppercase, strip spaces) for display/comparison. */
  static std::string normalize_code(const std::string& raw);

  /** Generate a 4-character LAN room PIN (e.g. "K7M4") for zero-IP LAN auto-discovery. */
  static std::string make_lan_pin(uint16_t seed);

  /** Format IPv4 (host byte order) as dotted quad "a.b.c.d". */
  static std::string ipv4_to_string(uint32_t ipv4_host_order);

  /** Parse dotted quad "a.b.c.d" into host byte order IPv4. Returns 0 on failure. */
  static uint32_t string_to_ipv4(const std::string& ip_str);

private:
  RoomCode() = delete;
};

/** Non-blocking cross-platform UDP socket wrapper (POSIX + Winsock2). */
class UdpSocket final
{
public:
  UdpSocket();
  ~UdpSocket();

  bool open(uint16_t bind_port, bool enable_broadcast = true);
  void close();

  bool is_open() const;
  uint16_t get_bound_port() const { return m_bound_port; }

  bool send_to(const NetAddress& dest, const void* data, size_t size);
  int recv_from(void* buffer, size_t max_size, NetAddress& out_sender);

  /** Discover primary local LAN IPv4 address in host byte order. */
  static uint32_t get_local_ipv4();

  /** Discover all local non-loopback IPv4 broadcast addresses in host byte order. */
  static std::vector<uint32_t> get_broadcast_ipv4s();

private:
#ifdef _WIN32
  uintptr_t m_handle;
#else
  int m_fd;
#endif
  uint16_t m_bound_port;

private:
  UdpSocket(const UdpSocket&) = delete;
  UdpSocket& operator=(const UdpSocket&) = delete;
};
