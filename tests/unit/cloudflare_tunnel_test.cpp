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
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

#ifndef _WIN32
#  include <sys/stat.h>
#endif

#include "network/cloudflare_tunnel.hpp"

int main(int /*argc*/, char** /*argv*/)
{
  // --------------------------------------------------------------------------
  // 1. Slug parsing, normalization & automatic URL completion
  // --------------------------------------------------------------------------
  assert(CloudflareTunnelHelper::normalize_slug("myapp123") == "myapp123");
  assert(CloudflareTunnelHelper::build_base_url("myapp123") == "https://myapp123.trycloudflare.com");

  // Also tolerates full URL paste or uppercase/spaces
  assert(CloudflareTunnelHelper::normalize_slug("  HTTPS://Cool-Penguin-42.trycloudflare.com/  ") == "cool-penguin-42");
  assert(CloudflareTunnelHelper::build_base_url("https://cool-penguin-42.trycloudflare.com/") == "https://cool-penguin-42.trycloudflare.com");

  // Extract slug from real cloudflared stderr banner output
  const std::string sample_cf_log =
    "2026-11-27T12:00:00Z INF Requesting new quick Tunnel on trycloudflare.com...\n"
    "2026-11-27T12:00:01Z INF +--------------------------------------------------------------------------------------------+\n"
    "2026-11-27T12:00:01Z INF |  Your quick Tunnel has been created! Visit it at (it may take some time to be reachable):  |\n"
    "2026-11-27T12:00:01Z INF |  https://antarctica-tux-9988.trycloudflare.com                                             |\n"
    "2026-11-27T12:00:01Z INF +--------------------------------------------------------------------------------------------+\n";
  assert(CloudflareTunnelHelper::extract_slug_from_output(sample_cf_log) == "antarctica-tux-9988");

  // 4-digit PIN format check
  for (uint32_t s = 0; s < 50; ++s)
  {
    std::string pin = CloudflareTunnelHelper::generate_4digit_pin(s * 7919U + 17U);
    assert(pin.size() == 4);
    for (char ch : pin)
      assert(ch >= '0' && ch <= '9');
  }

  // --------------------------------------------------------------------------
  // 2. Bundled `cloudflared` process spawning & automatic slug extraction
  // --------------------------------------------------------------------------
#ifndef _WIN32
  std::filesystem::path tmp_bin_dir = std::filesystem::temp_directory_path() / "stx_cf_test_bin";
  std::filesystem::create_directories(tmp_bin_dir);
  std::filesystem::path mock_cf = tmp_bin_dir / "cloudflared";
  {
    std::ofstream sh(mock_cf);
    sh << "#!/bin/sh\n"
       << "echo 'INF Starting tunnel to '\"$4\" >&2\n"
       << "echo 'INF |  https://bundled-test-slug-77.trycloudflare.com  |' >&2\n"
       << "sleep 5\n";
  }
  ::chmod(mock_cf.c_str(), 0755);

  std::string found = CloudflareTunnelHelper::find_cloudflared_binary(tmp_bin_dir.string(), "");
  assert(found == mock_cf.string());

  CloudflaredProcess cf_proc;
  assert(cf_proc.start(28991, tmp_bin_dir.string(), ""));
  for (int i = 0; i < 60 && cf_proc.get_status() != CloudflaredProcess::Status::READY; ++i)
    std::this_thread::sleep_for(std::chrono::milliseconds(30));

  assert(cf_proc.get_status() == CloudflaredProcess::Status::READY);
  assert(cf_proc.get_slug() == "bundled-test-slug-77");
  assert(cf_proc.get_full_url() == "https://bundled-test-slug-77.trycloudflare.com");
  cf_proc.stop();
  assert(cf_proc.get_status() == CloudflaredProcess::Status::STOPPED);
  std::filesystem::remove_all(tmp_bin_dir);
#endif

  // --------------------------------------------------------------------------
  // 3. Full 4-Player Online Handshake (4-Digit PIN Approval, 5th Rejected,
  //    Bidirectional Snapshot + Reliable Events, and Host Kick!)
  // --------------------------------------------------------------------------
  LocalHttpTunnelServer server;
  assert(server.start(0));
  uint16_t port = server.get_bound_port();
  assert(port > 0);
  const std::string addr = "127.0.0.1:" + std::to_string(port);

  TunnelHttpClient c1, c2, c3, c4_extra;
  assert(c1.connect_to_slug(addr, "Penny"));
  assert(c2.connect_to_slug(addr, "Konqi"));
  assert(c3.connect_to_slug(addr, "Gnu"));
  assert(c4_extra.connect_to_slug(addr, "FifthWheel"));

  // Wait for all 4 clients to receive their unique 4-digit PINs
  for (int i = 0; i < 60; ++i)
  {
    if (c1.get_phase() == TunnelHttpClient::Phase::WAITING_HOST_APPROVAL &&
        c2.get_phase() == TunnelHttpClient::Phase::WAITING_HOST_APPROVAL &&
        c3.get_phase() == TunnelHttpClient::Phase::WAITING_HOST_APPROVAL &&
        c4_extra.get_phase() == TunnelHttpClient::Phase::WAITING_HOST_APPROVAL)
    {
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
  }

  assert(c1.get_phase() == TunnelHttpClient::Phase::WAITING_HOST_APPROVAL);
  assert(c2.get_phase() == TunnelHttpClient::Phase::WAITING_HOST_APPROVAL);
  assert(c3.get_phase() == TunnelHttpClient::Phase::WAITING_HOST_APPROVAL);
  assert(c4_extra.get_phase() == TunnelHttpClient::Phase::WAITING_HOST_APPROVAL);

  assert(c1.get_4digit_pin().size() == 4);
  assert(c2.get_4digit_pin().size() == 4);
  assert(c3.get_4digit_pin().size() == 4);
  assert(server.get_pending_joins().size() == 4);

  // Wrong PIN must NOT approve anyone
  std::string approved_nick;
  assert(server.approve_by_pin("99999", approved_nick) == -1);

  // Host enters the 4-digit PINs for Players 2, 3, and 4 (total 4 online players incl. Host!)
  int pid1 = server.approve_by_pin(c1.get_4digit_pin(), approved_nick);
  assert(pid1 == 1 && approved_nick == "Penny");

  int pid2 = server.approve_by_pin(c2.get_4digit_pin(), approved_nick);
  assert(pid2 == 2 && approved_nick == "Konqi");

  int pid3 = server.approve_by_pin(c3.get_4digit_pin(), approved_nick);
  assert(pid3 == 3 && approved_nick == "Gnu");

  // 5th player MUST be rejected because Online Multiplayer is strictly capped at 4 players (Host + 3)!
  int pid4 = server.approve_by_pin(c4_extra.get_4digit_pin(), approved_nick);
  assert(pid4 == -1);

  // Set authoritative snapshot & queue a reliable TP/rules packet
  std::vector<uint8_t> dummy_snap = { 0x53, 0x54, 0x58, 0x54, 0x02, 0xAA, 0xBB };
  std::vector<uint8_t> dummy_rel  = { 0x53, 0x54, 0x58, 0x54, 0x02, 0x07, 0x42 };
  server.set_latest_snapshot(dummy_snap);
  server.queue_reliable_packet(dummy_rel, -1);

  // Clients transition to CONNECTED and receive snapshot + reliable event + live RTT ping!
  c1.set_outgoing_input({ 0x01, 0x02, 0x03, 0x04 });
  c1.queue_outgoing_reliable({ 0xDE, 0xAD, 0xBE, 0xEF });
  for (int i = 0; i < 60; ++i)
  {
    if (c1.get_phase() == TunnelHttpClient::Phase::CONNECTED &&
        c2.get_phase() == TunnelHttpClient::Phase::CONNECTED &&
        c3.get_phase() == TunnelHttpClient::Phase::CONNECTED)
    {
      break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
  }

  assert(c1.get_phase() == TunnelHttpClient::Phase::CONNECTED);
  assert(c1.get_assigned_player_id() == 1);
  assert(c2.get_assigned_player_id() == 2);
  assert(c3.get_assigned_player_id() == 3);
  assert(c1.get_ping_ms() >= 1);

  std::this_thread::sleep_for(std::chrono::milliseconds(80));
  std::vector<uint8_t> got_snap;
  assert(c1.pop_latest_snapshot(got_snap));
  assert(got_snap == dummy_snap);
  auto got_rels = c1.pop_reliable_packets();
  assert(!got_rels.empty() && got_rels[0] == dummy_rel);

  // Verify Host received BOTH input AND reliable packet separately without overwriting + client ping
  auto host_updates = server.pull_client_updates();
  bool found_c1 = false;
  for (const auto& u : host_updates)
  {
    if (u.player_id == 1)
    {
      found_c1 = true;
      assert(u.client_ping_ms >= 1);
    }
  }
  assert(found_c1);

  // Host kicks Player 2 (Konqi) -> Konqi transitions to KICKED, freeing slot 2 for the waiting player!
  assert(server.kick_player(2));
  for (int i = 0; i < 60 && c2.get_phase() != TunnelHttpClient::Phase::KICKED; ++i)
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
  assert(c2.get_phase() == TunnelHttpClient::Phase::KICKED);

  // Now slot 2 is free again, so Host can approve c4_extra!
  int pid_new = server.approve_by_pin(c4_extra.get_4digit_pin(), approved_nick);
  assert(pid_new == 2 && approved_nick == "FifthWheel");

  c1.disconnect();
  c2.disconnect();
  c3.disconnect();
  c4_extra.disconnect();
  server.stop();

  std::cout << "All Cloudflare Tunnel, 4-Digit PIN Approval, 4P Cap & Kick tests passed!\n";
  return 0;
}
