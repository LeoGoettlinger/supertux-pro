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

#include <cassert>
#include <cstring>
#include <iostream>
#include <string>

#include "network/room_code.hpp"

int main(int /*argc*/, char** /*argv*/)
{
  // 1. Default port 8-char room code roundtrip ("XXXX-XXXX")
  uint32_t ip1 = RoomCode::string_to_ipv4("192.168.1.42");
  assert(ip1 == 0xC0A8012AU);
  assert(RoomCode::ipv4_to_string(ip1) == "192.168.1.42");

  std::string code8 = RoomCode::encode(ip1, RoomCode::DEFAULT_PORT);
  assert(code8.size() == 9); // "XXXX-XXXX"
  NetAddress dec8 = RoomCode::decode(code8);
  assert(dec8.is_valid());
  assert(dec8.ipv4_host_order == ip1);
  assert(dec8.port == RoomCode::DEFAULT_PORT);

  // Lowercase & no-hyphen tolerance
  std::string messy = "  " + RoomCode::normalize_code(code8) + " ";
  for (char& c : messy)
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  NetAddress dec_messy = RoomCode::decode(messy);
  assert(dec_messy == dec8);

  // 2. Custom port 11-char room code roundtrip ("XXXX-XXXX-XXX")
  uint32_t ip2 = RoomCode::string_to_ipv4("85.214.132.117");
  uint16_t custom_port = 41234;
  std::string code11 = RoomCode::encode(ip2, custom_port);
  NetAddress dec11 = RoomCode::decode(code11);
  assert(dec11.is_valid());
  assert(dec11.ipv4_host_order == ip2);
  assert(dec11.port == custom_port);

  // 3. Typo detection via CRC checksum
  std::string corrupted = code8;
  corrupted[0] = (corrupted[0] == 'A') ? 'B' : 'A';
  NetAddress bad = RoomCode::decode(corrupted);
  assert(!bad.is_valid());

  // 4. Direct IP[:port] fallback
  NetAddress dec_ip = RoomCode::decode("127.0.0.1:29999");
  assert(dec_ip.is_valid());
  assert(RoomCode::ipv4_to_string(dec_ip.ipv4_host_order) == "127.0.0.1");
  assert(dec_ip.port == 29999);

  // 5. LAN PIN generation
  std::string pin = RoomCode::make_lan_pin(12345);
  assert(pin.size() == 4);

  // 6. Live non-blocking UDP socket loopback test
  UdpSocket host_sock;
  UdpSocket peer_sock;
  assert(host_sock.open(0, true));
  assert(peer_sock.open(0, true));
  assert(host_sock.get_bound_port() != 0);
  assert(peer_sock.get_bound_port() != 0);

  uint32_t loopback = RoomCode::string_to_ipv4("127.0.0.1");
  std::string loopback_code = RoomCode::encode(loopback, host_sock.get_bound_port());
  NetAddress host_target = RoomCode::decode(loopback_code);
  assert(host_target.is_valid());
  assert(host_target.port == host_sock.get_bound_port());

  const char* payload = "STXP-HELLO-P2P";
  assert(peer_sock.send_to(host_target, payload, std::strlen(payload)));

  char recv_buf[64] = {};
  NetAddress sender{};
  int got = -1;
  for (int attempt = 0; attempt < 1000 && got < 0; ++attempt)
  {
    got = host_sock.recv_from(recv_buf, sizeof(recv_buf), sender);
  }
  assert(got == static_cast<int>(std::strlen(payload)));
  assert(std::string(recv_buf, static_cast<size_t>(got)) == payload);
  assert(sender.port == peer_sock.get_bound_port());

  std::cout << "RoomCodeTest passed! Sample 8-char code: " << code8
            << ", 11-char code: " << code11
            << ", LAN PIN: " << pin << std::endl;
  return 0;
}
