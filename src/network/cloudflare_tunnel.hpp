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

#include <atomic>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

/** Parses & normalizes Cloudflare Try-Tunnel slugs and URLs.
    Examples:
      "myapp123"                             -> slug: "myapp123", url: "https://myapp123.trycloudflare.com"
      "https://myapp123.trycloudflare.com/"  -> slug: "myapp123", url: "https://myapp123.trycloudflare.com"
      "127.0.0.1:27888"                      -> direct HTTP fallback for local/unit testing: "http://127.0.0.1:27888"
*/
class CloudflareTunnelHelper final
{
public:
  /** Extract just the short tunnel slug (e.g. "myapp123") from any text/output. */
  static std::string extract_slug_from_output(const std::string& log_text);

  /** Normalize user input ("myapp123" or full URL) into the short slug. */
  static std::string normalize_slug(const std::string& user_input);

  /** Build the target base URL from user input ("myapp123" -> "https://myapp123.trycloudflare.com"). */
  static std::string build_base_url(const std::string& user_input);

  /** Generate a random 4-digit numeric verification PIN ("0000" .. "9999"). */
  static std::string generate_4digit_pin(uint32_t seed);

  /** Locate bundled or system-installed cloudflared executable, or download into userdir if needed. */
  static std::string find_cloudflared_binary(const std::string& exe_dir_hint = "",
                                             const std::string& user_dir_hint = "");

private:
  CloudflareTunnelHelper() = delete;
};

/** Manages the background `cloudflared tunnel --url http://127.0.0.1:<port>` process
    so the Host does not need to open a terminal or install anything manually. */
class CloudflaredProcess final
{
public:
  enum class Status {
    STOPPED,
    STARTING,
    READY,
    FAILED
  };

public:
  CloudflaredProcess();
  ~CloudflaredProcess();

  /** Start `cloudflared tunnel --no-autoupdate --url http://127.0.0.1:<local_port>`
      using bundled/system binary (with automatic fallback download if missing). */
  bool start(uint16_t local_http_port,
             const std::string& exe_dir_hint = "",
             const std::string& user_dir_hint = "");

  void stop();

  Status get_status() const;
  std::string get_slug() const;
  std::string get_full_url() const;
  std::string get_error_message() const;

private:
  void worker_run(uint16_t local_http_port, std::string exe_dir_hint, std::string user_dir_hint);

private:
  mutable std::mutex m_mutex;
  Status m_status;
  std::string m_slug;
  std::string m_full_url;
  std::string m_error_message;
  std::atomic<bool> m_stop_requested;
  std::thread m_worker;
#ifdef _WIN32
  void* m_process_handle;
#else
  int m_child_pid;
#endif

private:
  CloudflaredProcess(const CloudflaredProcess&) = delete;
  CloudflaredProcess& operator=(const CloudflaredProcess&) = delete;
};

/** Lightweight embedded HTTP server running on 127.0.0.1:<port> for the Host.
    Cloudflare Quick Tunnel forwards `https://<slug>.trycloudflare.com` straight to this server.
    Handles:
      - POST /join  (Client requests join -> returns 4-digit PIN & session token)
      - POST /poll  (Client sends binary input packet & receives latest binary host snapshot + reliable events)
*/
class LocalHttpTunnelServer final
{
public:
  struct PendingJoin final
  {
    std::string token;
    std::string nickname;
    std::string pin_4digit;
    bool approved = false;
    bool rejected = false;
    int assigned_player_id = -1;
    uint64_t created_ms = 0;
    uint64_t last_poll_ms = 0;
  };

  struct ConnectedClientSession final
  {
    std::string token;
    std::string nickname;
    int player_id = -1;
    bool kicked = false;
    uint64_t last_seen_ms = 0;
    int client_ping_ms = 0;
    std::vector<uint8_t> latest_client_packet;
    std::deque<std::vector<uint8_t>> incoming_reliable_packets;
    std::deque<std::vector<uint8_t>> outgoing_reliable_packets;
  };

public:
  LocalHttpTunnelServer();
  ~LocalHttpTunnelServer();

  bool start(uint16_t port = 0);
  void stop();

  bool is_running() const { return m_running.load(); }
  uint16_t get_bound_port() const { return m_bound_port; }

  /** Update the latest authoritative snapshot payload served to all approved clients. */
  void set_latest_snapshot(const std::vector<uint8_t>& snapshot);

  /** Queue a reliable event packet to all approved clients (or a specific player_id if >= 1). */
  void queue_reliable_packet(const std::vector<uint8_t>& pkt, int target_player_id = -1);

  /** Host enters a 4-digit PIN to approve a pending joiner!
      Returns assigned player_id (1..3) on success, -1 if PIN not found or room full (max 4 players total). */
  int approve_by_pin(const std::string& pin_4digit, std::string& out_nickname);

  /** Kick a connected player by player_id (1..3). */
  bool kick_player(int player_id);

  /** Snapshot of pending join requests (for UI badge/hint) and active sessions. */
  std::vector<PendingJoin> get_pending_joins() const;
  std::vector<ConnectedClientSession> pull_client_updates();

private:
  void accept_loop();
  void handle_connection(uintptr_t client_sock);
  std::string handle_http_request(const std::string& method,
                                  const std::string& path,
                                  const std::string& body);

private:
  std::atomic<bool> m_running;
  std::atomic<int> m_active_handlers;
  uint16_t m_bound_port;
  uintptr_t m_listen_sock;
  std::thread m_accept_thread;

  mutable std::mutex m_mutex;
  uint32_t m_rng_state;
  std::vector<uint8_t> m_latest_snapshot;
  std::unordered_map<std::string, PendingJoin> m_pending_joins;
  std::unordered_map<std::string, ConnectedClientSession> m_sessions;

private:
  LocalHttpTunnelServer(const LocalHttpTunnelServer&) = delete;
  LocalHttpTunnelServer& operator=(const LocalHttpTunnelServer&) = delete;
};

/** Asynchronous HTTPS/HTTP tunnel client used by joining Peers.
    Communicates with `https://<slug>.trycloudflare.com` (via libcurl when compiled in,
    with direct socket HTTP fallback for localhost/LAN/unit tests, or system curl fallback). */
class TunnelHttpClient final
{
public:
  enum class Phase {
    DISCONNECTED,
    REQUESTING_PIN,
    WAITING_HOST_APPROVAL,
    CONNECTED,
    KICKED,
    FAILED
  };

public:
  TunnelHttpClient();
  ~TunnelHttpClient();

  bool connect_to_slug(const std::string& slug_or_url, const std::string& nickname);
  void disconnect();

  Phase get_phase() const;
  std::string get_4digit_pin() const;
  std::string get_slug() const;
  int get_assigned_player_id() const;
  std::string get_status_text() const;
  int get_ping_ms() const;

  /** Update latest client input packet to be sent on next poll cycle (~60 Hz). */
  void set_outgoing_input(const std::vector<uint8_t>& pkt);
  void queue_outgoing_reliable(const std::vector<uint8_t>& pkt);

  /** Retrieve latest snapshot & reliable events received from Host. */
  bool pop_latest_snapshot(std::vector<uint8_t>& out_snapshot);
  std::vector<std::vector<uint8_t>> pop_reliable_packets();

private:
  void worker_loop(std::string base_url, std::string nickname);
  bool http_post(void* curl_handle, const std::string& url, const std::string& body, std::string& out_response);

private:
  std::atomic<bool> m_running;
  std::atomic<int> m_ping_ms;
  std::thread m_worker;

  mutable std::mutex m_mutex;
  Phase m_phase;
  std::string m_slug;
  std::string m_token;
  std::string m_pin_4digit;
  int m_assigned_player_id;
  std::string m_status_text;

  std::vector<uint8_t> m_outgoing_input;
  std::deque<std::vector<uint8_t>> m_outgoing_reliable;

  bool m_has_new_snapshot;
  std::vector<uint8_t> m_latest_snapshot;
  std::deque<std::vector<uint8_t>> m_incoming_reliable;

private:
  TunnelHttpClient(const TunnelHttpClient&) = delete;
  TunnelHttpClient& operator=(const TunnelHttpClient&) = delete;
};
