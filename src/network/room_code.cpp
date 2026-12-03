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

#include "network/room_code.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <sstream>

#ifdef _WIN32
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <winsock2.h>
#  include <ws2tcpip.h>
#else
#  include <arpa/inet.h>
#  include <errno.h>
#  include <fcntl.h>
#  include <ifaddrs.h>
#  include <net/if.h>
#  include <netinet/in.h>
#  include <sys/socket.h>
#  include <unistd.h>
#endif

namespace {

// Unambiguous 32-character alphabet (no 0/O/1/I)
constexpr char ALPHABET[33] = "23456789ABCDEFGHJKLMNPQRSTUVWXYZ";
constexpr uint64_t OBFUSCATE_MASK_40 = 0x5A3C9E7B42ULL;
constexpr uint64_t OBFUSCATE_MASK_55 = 0x4B29D5A3C9E7B4ULL & 0x7FFFFFFFFFFFFFULL;

int alphabet_index(char c)
{
  char up = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
  if (up == '0' || up == 'O') up = 'Q';
  if (up == '1' || up == 'I') up = 'J';
  for (int i = 0; i < 32; ++i)
  {
    if (ALPHABET[i] == up)
      return i;
  }
  return -1;
}

uint8_t compute_crc8(uint64_t val, int bits)
{
  uint8_t crc = 0x5D;
  for (int i = 0; i < bits; i += 8)
  {
    uint8_t byte = static_cast<uint8_t>((val >> i) & 0xFFU);
    crc ^= byte;
    for (int b = 0; b < 8; ++b)
    {
      if (crc & 0x80U)
        crc = static_cast<uint8_t>((crc << 1U) ^ 0x31U);
      else
        crc = static_cast<uint8_t>(crc << 1U);
    }
  }
  return crc;
}

std::string format_grouped(const std::string& raw)
{
  std::string out;
  for (size_t i = 0; i < raw.size(); ++i)
  {
    if (i > 0 && (i % 4) == 0)
      out.push_back('-');
    out.push_back(raw[i]);
  }
  return out;
}

#ifdef _WIN32
class WinsockInitializer final
{
public:
  WinsockInitializer() : m_ok(false)
  {
    WSADATA wsa;
    m_ok = (WSAStartup(MAKEWORD(2, 2), &wsa) == 0);
  }
  ~WinsockInitializer()
  {
    if (m_ok)
      WSACleanup();
  }
private:
  bool m_ok;
};

void ensure_winsock()
{
  static WinsockInitializer s_init;
}
#endif

} // namespace

std::string
RoomCode::encode(uint32_t ipv4_host_order, uint16_t port)
{
  if (ipv4_host_order == 0)
    return "";

  if (port == DEFAULT_PORT || port == 0)
  {
    // 32-bit IP + 8-bit checksum = 40 bits = 8 base32 chars ("XXXX-XXXX")
    uint8_t crc = compute_crc8(ipv4_host_order, 32);
    uint64_t packed = (static_cast<uint64_t>(ipv4_host_order) << 8ULL) | static_cast<uint64_t>(crc);
    packed ^= OBFUSCATE_MASK_40;

    std::string chars(8, '2');
    for (int i = 0; i < 8; ++i)
    {
      chars[static_cast<size_t>(i)] = ALPHABET[(packed >> (i * 5)) & 0x1FULL];
    }
    return format_grouped(chars);
  }
  else
  {
    // 32-bit IP + 16-bit port + 7-bit checksum = 55 bits = 11 base32 chars
    uint64_t payload = (static_cast<uint64_t>(ipv4_host_order) << 16ULL) | static_cast<uint64_t>(port);
    uint8_t crc = static_cast<uint8_t>(compute_crc8(payload, 48) & 0x7FU);
    uint64_t packed = (payload << 7ULL) | static_cast<uint64_t>(crc);
    packed ^= OBFUSCATE_MASK_55;

    std::string chars(11, '2');
    for (int i = 0; i < 11; ++i)
    {
      chars[static_cast<size_t>(i)] = ALPHABET[(packed >> (i * 5)) & 0x1FULL];
    }
    return format_grouped(chars);
  }
}

std::string
RoomCode::encode(const NetAddress& addr)
{
  return encode(addr.ipv4_host_order, addr.port);
}

std::string
RoomCode::normalize_code(const std::string& raw)
{
  std::string clean;
  clean.reserve(raw.size());
  for (char c : raw)
  {
    if (std::isalnum(static_cast<unsigned char>(c)))
    {
      clean.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
    }
  }
  return clean;
}

std::string
RoomCode::make_lan_pin(uint16_t seed)
{
  std::string pin(4, '2');
  uint32_t mixed = (static_cast<uint32_t>(seed) * 2654435761U) ^ 0xA5A5U;
  for (size_t i = 0; i < 4; ++i)
  {
    pin[i] = ALPHABET[(mixed >> (i * 5)) & 0x1FU];
  }
  return pin;
}

NetAddress
RoomCode::decode(const std::string& code_or_ip)
{
  // Trim whitespace
  std::string trimmed = code_or_ip;
  trimmed.erase(trimmed.begin(), std::find_if(trimmed.begin(), trimmed.end(),
    [](unsigned char ch) { return !std::isspace(ch); }));
  trimmed.erase(std::find_if(trimmed.rbegin(), trimmed.rend(),
    [](unsigned char ch) { return !std::isspace(ch); }).base(), trimmed.end());

  if (trimmed.empty())
    return {};

  // Allow direct "ip:port" or "ip" as fallback
  if (trimmed.find('.') != std::string::npos || trimmed == "localhost")
  {
    std::string host = trimmed;
    uint16_t port = DEFAULT_PORT;
    size_t colon = trimmed.find(':');
    if (colon != std::string::npos)
    {
      host = trimmed.substr(0, colon);
      try
      {
        int p = std::stoi(trimmed.substr(colon + 1));
        if (p > 0 && p <= 65535)
          port = static_cast<uint16_t>(p);
      }
      catch (...)
      {
        return {};
      }
    }
    if (host == "localhost")
      host = "127.0.0.1";

    uint32_t ip = string_to_ipv4(host);
    if (ip == 0)
      return {};
    return NetAddress{ ip, port };
  }

  std::string clean = normalize_code(trimmed);
  if (clean.size() == 8)
  {
    uint64_t packed = 0;
    for (size_t i = 0; i < 8; ++i)
    {
      int idx = alphabet_index(clean[i]);
      if (idx < 0)
        return {};
      packed |= (static_cast<uint64_t>(idx) << (i * 5));
    }
    packed ^= OBFUSCATE_MASK_40;
    uint8_t crc = static_cast<uint8_t>(packed & 0xFFULL);
    uint32_t ip = static_cast<uint32_t>((packed >> 8ULL) & 0xFFFFFFFFULL);
    if (compute_crc8(ip, 32) != crc || ip == 0)
      return {};
    return NetAddress{ ip, DEFAULT_PORT };
  }
  else if (clean.size() == 11)
  {
    uint64_t packed = 0;
    for (size_t i = 0; i < 11; ++i)
    {
      int idx = alphabet_index(clean[i]);
      if (idx < 0)
        return {};
      packed |= (static_cast<uint64_t>(idx) << (i * 5));
    }
    packed ^= OBFUSCATE_MASK_55;
    uint8_t crc = static_cast<uint8_t>(packed & 0x7FULL);
    uint64_t payload = (packed >> 7ULL) & 0xFFFFFFFFFFFFULL;
    if (static_cast<uint8_t>(compute_crc8(payload, 48) & 0x7FU) != crc)
      return {};
    uint16_t port = static_cast<uint16_t>(payload & 0xFFFFULL);
    uint32_t ip = static_cast<uint32_t>((payload >> 16ULL) & 0xFFFFFFFFULL);
    if (ip == 0 || port == 0)
      return {};
    return NetAddress{ ip, port };
  }

  return {};
}

std::string
RoomCode::ipv4_to_string(uint32_t ipv4_host_order)
{
  std::ostringstream out;
  out << ((ipv4_host_order >> 24U) & 0xFFU) << '.'
      << ((ipv4_host_order >> 16U) & 0xFFU) << '.'
      << ((ipv4_host_order >> 8U) & 0xFFU) << '.'
      << (ipv4_host_order & 0xFFU);
  return out.str();
}

uint32_t
RoomCode::string_to_ipv4(const std::string& ip_str)
{
#ifdef _WIN32
  ensure_winsock();
#endif
  in_addr addr{};
  if (inet_pton(AF_INET, ip_str.c_str(), &addr) != 1)
    return 0;
  return ntohl(addr.s_addr);
}

// ============================================================================
// UdpSocket
// ============================================================================

UdpSocket::UdpSocket() :
#ifdef _WIN32
  m_handle(INVALID_SOCKET),
#else
  m_fd(-1),
#endif
  m_bound_port(0)
{
#ifdef _WIN32
  ensure_winsock();
#endif
}

UdpSocket::~UdpSocket()
{
  close();
}

bool
UdpSocket::is_open() const
{
#ifdef _WIN32
  return m_handle != INVALID_SOCKET;
#else
  return m_fd >= 0;
#endif
}

bool
UdpSocket::open(uint16_t bind_port, bool enable_broadcast)
{
  close();

#ifdef _WIN32
  SOCKET s = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (s == INVALID_SOCKET)
    return false;

  u_long nonblocking = 1;
  if (::ioctlsocket(s, FIONBIO, &nonblocking) != 0)
  {
    ::closesocket(s);
    return false;
  }

  BOOL reuse = TRUE;
  ::setsockopt(s, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&reuse), sizeof(reuse));

  if (enable_broadcast)
  {
    BOOL bcast = TRUE;
    ::setsockopt(s, SOL_SOCKET, SO_BROADCAST, reinterpret_cast<const char*>(&bcast), sizeof(bcast));
  }

  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_ANY);
  addr.sin_port = htons(bind_port);

  if (::bind(s, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) != 0)
  {
    ::closesocket(s);
    return false;
  }

  sockaddr_in bound{};
  int bound_len = sizeof(bound);
  if (::getsockname(s, reinterpret_cast<sockaddr*>(&bound), &bound_len) == 0)
    m_bound_port = ntohs(bound.sin_port);
  else
    m_bound_port = bind_port;

  m_handle = static_cast<uintptr_t>(s);
  return true;
#else
  int fd = ::socket(AF_INET, SOCK_DGRAM, 0);
  if (fd < 0)
    return false;

  int flags = ::fcntl(fd, F_GETFL, 0);
  if (flags < 0 || ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0)
  {
    ::close(fd);
    return false;
  }

  int reuse = 1;
  ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));

  if (enable_broadcast)
  {
    int bcast = 1;
    ::setsockopt(fd, SOL_SOCKET, SO_BROADCAST, &bcast, sizeof(bcast));
  }

  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_ANY);
  addr.sin_port = htons(bind_port);

  if (::bind(fd, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) < 0)
  {
    ::close(fd);
    return false;
  }

  sockaddr_in bound{};
  socklen_t bound_len = sizeof(bound);
  if (::getsockname(fd, reinterpret_cast<sockaddr*>(&bound), &bound_len) == 0)
    m_bound_port = ntohs(bound.sin_port);
  else
    m_bound_port = bind_port;

  m_fd = fd;
  return true;
#endif
}

void
UdpSocket::close()
{
#ifdef _WIN32
  if (m_handle != INVALID_SOCKET)
  {
    ::closesocket(static_cast<SOCKET>(m_handle));
    m_handle = INVALID_SOCKET;
  }
#else
  if (m_fd >= 0)
  {
    ::close(m_fd);
    m_fd = -1;
  }
#endif
  m_bound_port = 0;
}

bool
UdpSocket::send_to(const NetAddress& dest, const void* data, size_t size)
{
  if (!is_open() || !dest.is_valid() || !data || size == 0)
    return false;

  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(dest.ipv4_host_order);
  addr.sin_port = htons(dest.port);

#ifdef _WIN32
  int sent = ::sendto(static_cast<SOCKET>(m_handle),
                      static_cast<const char*>(data),
                      static_cast<int>(size),
                      0,
                      reinterpret_cast<const sockaddr*>(&addr),
                      sizeof(addr));
  return sent == static_cast<int>(size);
#else
  ssize_t sent = ::sendto(m_fd,
                          data,
                          size,
                          0,
                          reinterpret_cast<const sockaddr*>(&addr),
                          sizeof(addr));
  return sent == static_cast<ssize_t>(size);
#endif
}

int
UdpSocket::recv_from(void* buffer, size_t max_size, NetAddress& out_sender)
{
  if (!is_open() || !buffer || max_size == 0)
    return -1;

  sockaddr_in from{};
#ifdef _WIN32
  int from_len = sizeof(from);
  int received = ::recvfrom(static_cast<SOCKET>(m_handle),
                            static_cast<char*>(buffer),
                            static_cast<int>(max_size),
                            0,
                            reinterpret_cast<sockaddr*>(&from),
                            &from_len);
  if (received < 0)
  {
    return -1;
  }
#else
  socklen_t from_len = sizeof(from);
  ssize_t received = ::recvfrom(m_fd,
                                buffer,
                                max_size,
                                0,
                                reinterpret_cast<sockaddr*>(&from),
                                &from_len);
  if (received < 0)
  {
    return -1;
  }
#endif

  out_sender.ipv4_host_order = ntohl(from.sin_addr.s_addr);
  out_sender.port = ntohs(from.sin_port);
  return static_cast<int>(received);
}

uint32_t
UdpSocket::get_local_ipv4()
{
#ifdef _WIN32
  ensure_winsock();
  SOCKET tmp = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (tmp != INVALID_SOCKET)
  {
    sockaddr_in remote{};
    remote.sin_family = AF_INET;
    remote.sin_port = htons(53);
    ::inet_pton(AF_INET, "8.8.8.8", &remote.sin_addr);
    if (::connect(tmp, reinterpret_cast<const sockaddr*>(&remote), sizeof(remote)) == 0)
    {
      sockaddr_in local{};
      int len = sizeof(local);
      if (::getsockname(tmp, reinterpret_cast<sockaddr*>(&local), &len) == 0)
      {
        uint32_t ip = ntohl(local.sin_addr.s_addr);
        ::closesocket(tmp);
        if (ip != 0 && ip != 0x7F000001U)
          return ip;
      }
    }
    ::closesocket(tmp);
  }
  return 0x7F000001U;
#else
  // First try routing table via UDP connect trick (no packets sent)
  int tmp = ::socket(AF_INET, SOCK_DGRAM, 0);
  if (tmp >= 0)
  {
    sockaddr_in remote{};
    remote.sin_family = AF_INET;
    remote.sin_port = htons(53);
    ::inet_pton(AF_INET, "8.8.8.8", &remote.sin_addr);
    if (::connect(tmp, reinterpret_cast<const sockaddr*>(&remote), sizeof(remote)) == 0)
    {
      sockaddr_in local{};
      socklen_t len = sizeof(local);
      if (::getsockname(tmp, reinterpret_cast<sockaddr*>(&local), &len) == 0)
      {
        uint32_t ip = ntohl(local.sin_addr.s_addr);
        ::close(tmp);
        if (ip != 0 && (ip >> 24U) != 127U)
          return ip;
      }
    }
    ::close(tmp);
  }

  // Fallback: enumerate network interfaces
  ifaddrs* ifap = nullptr;
  if (::getifaddrs(&ifap) == 0 && ifap != nullptr)
  {
    uint32_t found = 0;
    for (ifaddrs* ifa = ifap; ifa != nullptr; ifa = ifa->ifa_next)
    {
      if (!ifa->ifa_addr || ifa->ifa_addr->sa_family != AF_INET)
        continue;
      if ((ifa->ifa_flags & IFF_UP) == 0 || (ifa->ifa_flags & IFF_LOOPBACK) != 0)
        continue;
      const auto* sin = reinterpret_cast<const sockaddr_in*>(ifa->ifa_addr);
      uint32_t ip = ntohl(sin->sin_addr.s_addr);
      if (ip != 0 && (ip >> 24U) != 127U)
      {
        found = ip;
        break;
      }
    }
    ::freeifaddrs(ifap);
    if (found != 0)
      return found;
  }

  return 0x7F000001U; // 127.0.0.1 fallback for same-machine testing
#endif
}

std::vector<uint32_t>
UdpSocket::get_broadcast_ipv4s()
{
  std::vector<uint32_t> result;
  result.push_back(0xFFFFFFFFU); // 255.255.255.255
  result.push_back(0x7F000001U); // 127.0.0.1 for local same-machine testing

#ifndef _WIN32
  ifaddrs* ifap = nullptr;
  if (::getifaddrs(&ifap) == 0 && ifap != nullptr)
  {
    for (ifaddrs* ifa = ifap; ifa != nullptr; ifa = ifa->ifa_next)
    {
      if (!ifa->ifa_addr || ifa->ifa_addr->sa_family != AF_INET)
        continue;
      if ((ifa->ifa_flags & IFF_UP) == 0)
        continue;
      if ((ifa->ifa_flags & IFF_BROADCAST) != 0 && ifa->ifa_broadaddr)
      {
        const auto* bsin = reinterpret_cast<const sockaddr_in*>(ifa->ifa_broadaddr);
        uint32_t bip = ntohl(bsin->sin_addr.s_addr);
        if (bip != 0 && std::find(result.begin(), result.end(), bip) == result.end())
          result.push_back(bip);
      }
    }
    ::freeifaddrs(ifap);
  }
#endif
  return result;
}
