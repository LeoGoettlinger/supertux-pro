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

#include <array>
#include <cstdint>
#include <deque>
#include <string>
#include <vector>

#include "control/controller.hpp"
#include "math/vector.hpp"
#include "network/cloudflare_tunnel.hpp"
#include "network/room_code.hpp"
#include "supertux/player_status.hpp"
#include "util/currenton.hpp"

class DrawingContext;
class GameSession;
class Player;
class Sector;

/** Online Multiplayer (up to 4 players via Cloudflare Quick Tunnel `trycloudflare.com`
    + 4-digit PIN approval) and shared Gameplay Manager (Physical Leash + Custom Checkpoints). */
class NetworkManager final : public Currenton<NetworkManager>
{
public:
  static constexpr int MAX_LOCAL_PLAYERS = 2;
  static constexpr int MAX_ONLINE_PLAYERS = 4;

  enum class Role {
    NONE,
    HOST,
    CLIENT
  };

  enum class ConnectionState {
    OFFLINE,
    STARTING_TUNNEL,
    HOSTING,
    WAITING_APPROVAL,
    CONNECTED
  };

  struct PeerInfo final
  {
    int player_id = -1;
    std::string nickname;
    int ping_ms = 0;
  };

  struct PeerSlot final
  {
    bool active = false;
    int player_id = -1;
    std::string nickname{};
    int ping_ms = 0;
    float last_heard = 0.0f;
    uint32_t last_input_seq = 0;
    uint32_t input_mask = 0;
    Controller remote_controller{};

    void clear()
    {
      active = false;
      player_id = -1;
      nickname.clear();
      ping_ms = 0;
      last_heard = 0.0f;
      last_input_seq = 0;
      input_mask = 0;
      remote_controller.reset();
    }
  };

  struct RemotePlayerState final
  {
    bool present = false;
    int player_id = 0;
    std::string nickname{};
    Vector pos{0.0f, 0.0f};
    Vector velocity{0.0f, 0.0f};
    float snapshot_age = 0.0f;
    BonusType bonus = BONUS_NONE;
    BonusType pocket = BONUS_NONE;
    bool dead = false;
    bool dying = false;
    bool winning = false;
    bool ghost = false;
    bool duck = false;
    bool visible = true;
    int dir = 1;
    std::string action;
  };

public:
  NetworkManager();
  ~NetworkManager() override;

  /** Host an Online Multiplayer room (max 4 players):
      starts local HTTP server + automatic `cloudflared tunnel --url ...`
      and extracts the short `<slug>` of `https://<slug>.trycloudflare.com`. */
  bool start_online_host();

  /** Connect to an Online Multiplayer room by typing ONLY `<slug>` (e.g. `myapp123`
      for `https://myapp123.trycloudflare.com`) and receive a 4-digit PIN to show the Host. */
  bool connect_by_slug(const std::string& slug_input);

  /** Host types the 4-digit PIN displayed on the connecting player's screen to approve & connect! */
  bool approve_join_pin(const std::string& pin_4digit, std::string* out_approved_nick = nullptr);

  /** Disconnect / close online session. */
  void disconnect(const std::string& reason = "");

  /** Per-step network & gameplay update (called from ScreenManager). */
  void update(float dt_sec);

  /** Draw in-sector visuals: physical Leash tether & Custom Checkpoint flag/marker. */
  void draw_sector_overlay(DrawingContext& context);

  /** Draw top-screen HUD status (tunnel code, pending join badge, leash indicator). */
  void draw_hud(DrawingContext& context);

  // --- Host Management Controls ---
  /** Teleport a specific online player (`player_id` 1..3) or all players (`player_id == -1`) to the Host! */
  bool host_teleport_to_self(int target_player_id = -1);

  /** Kick a connected online player (`player_id` 1..3) from the Host's session. */
  bool host_kick_player(int target_player_id);

  /** List currently connected remote peers (for Host Management menu). */
  std::vector<PeerInfo> get_connected_peers() const;

  /** Number of pending players waiting for the Host to enter their 4-digit PIN. */
  int get_pending_join_count() const;

  // --- Session queries ---
  inline Role get_role() const { return m_role; }
  inline ConnectionState get_state() const { return m_state; }
  inline bool is_active() const { return m_role != Role::NONE; }
  inline bool is_host() const { return m_role == Role::HOST; }
  inline bool is_client() const { return m_role == Role::CLIENT; }
  inline bool is_connected() const
  {
    return m_role == Role::HOST || (m_role == Role::CLIENT && m_state == ConnectionState::CONNECTED);
  }

  inline int get_local_player_id() const { return m_local_player_id; }
  int get_connected_player_count() const;

  /** Returns the short TryCloudflare slug (e.g. `myapp123`). */
  std::string get_tunnel_slug() const;
  std::string get_tunnel_full_url() const;
  uint16_t get_local_http_port() const { return m_http_server.get_bound_port(); }

  /** Returns the 4-digit PIN that a joining client sees while waiting for Host approval. */
  std::string get_client_4digit_pin() const { return m_http_client.get_4digit_pin(); }

  /** Returns live measured client RTT in milliseconds (or average peer RTT on Host). */
  int get_ping_ms() const;

  /** Monotonic state revision incremented whenever tunnel status, pending PINs, or peer list changes (for live UI auto-refresh). */
  uint32_t get_ui_revision() const { return m_ui_revision; }

  inline const std::string& get_status_message() const { return m_status_message; }

  // --- Level / Sector / Checkpoint hooks ---
  void notify_level_started(const std::string& levelfile);
  void notify_sector_changed(const std::string& sector_name, const std::string& spawnpoint_name);
  void notify_level_restarted(bool reset_checkpoint);
  void notify_level_aborted();
  void notify_worldmap_loaded(const std::string& worldmap_file, const std::string& sector_name);

  /** Place a custom checkpoint at the given player's position (or local player if nullptr). */
  bool place_custom_checkpoint(Player* source_player = nullptr);

  /** Teleport/respawn players to the active custom checkpoint (or level checkpoint). */
  bool teleport_to_custom_checkpoint();

  bool has_custom_checkpoint() const { return m_has_custom_checkpoint; }
  const Vector& get_custom_checkpoint_pos() const { return m_custom_checkpoint_pos; }
  const std::string& get_custom_checkpoint_sector() const { return m_custom_checkpoint_sector; }

  /** Broadcast all Leash & Checkpoint rules live from Host to all connected Peers! */
  void broadcast_rules();

  /** Standalone/testable physical leash pair solver (also used directly in unit tests). */
  static void solve_leash_pair(Sector* sector_opt,
                               Player& a,
                               Player& b,
                               float dt_sec,
                               float max_dist,
                               float min_reel_len,
                               float stiffness,
                               float reel_force,
                               int pull_sharing_mode,
                               bool rescue_hang,
                               bool snap_teleport,
                               float snap_distance,
                               bool a_reels,
                               bool b_reels);

private:
  struct ReliableEvent final
  {
    uint32_t event_id = 0;
    uint8_t type = 0;
    std::string str_a;
    std::string str_b;
    float float_a = 0.0f;
    float float_b = 0.0f;
    int32_t int_a = 0;
  };

private:
  std::vector<uint8_t> build_client_input_packet();
  std::vector<uint8_t> build_host_snapshot_packet();
  std::vector<uint8_t> serialize_reliable_event(const ReliableEvent& ev);
  void queue_reliable_event(uint8_t type, const std::string& str_a = "", const std::string& str_b = "",
                            float fa = 0.0f, float fb = 0.0f, int32_t ia = 0, int target_pid = -1);

  void process_host_tunnel_updates();
  void process_client_tunnel_updates();
  void apply_snapshot_bytes(const std::vector<uint8_t>& bytes);
  void apply_reliable_bytes(const std::vector<uint8_t>& bytes);
  void handle_reliable_event(const ReliableEvent& ev);

  void apply_host_peer_controllers(Sector& sector);
  void apply_client_player_states(Sector& sector, float dt_sec);
  void ensure_player_exists(Sector& sector, int player_id);

  void update_gameplay_features(GameSession& session, Sector& sector, float dt_sec);
  void update_leash_physics(Sector& sector, float dt_sec);
  std::vector<std::pair<Player*, Player*>> build_leash_pairs(const std::vector<Player*>& alive_players) const;

  uint32_t pack_controller_mask(const Controller& controller) const;
  void unpack_controller_mask(uint32_t mask, Controller& controller) const;

private:
  LocalHttpTunnelServer m_http_server;
  CloudflaredProcess m_cloudflared;
  TunnelHttpClient m_http_client;

  Role m_role;
  ConnectionState m_state;
  int m_local_player_id;
  std::string m_status_message;

  std::array<PeerSlot, MAX_ONLINE_PLAYERS> m_peers;
  std::array<RemotePlayerState, MAX_ONLINE_PLAYERS> m_remote_states;

  uint32_t m_input_seq;
  uint32_t m_snapshot_seq;
  uint32_t m_next_event_id;
  std::deque<uint32_t> m_received_event_ids;

  float m_state_send_timer;
  float m_input_send_timer;
  int m_last_pending_join_count;
  std::string m_last_observed_slug;
  uint32_t m_ui_revision;

  std::string m_current_levelfile;
  std::string m_current_worldmapfile;

  // Leash runtime state
  bool m_any_retracting;
  float m_current_effective_leash_length;
  float m_leash_hud_flash_timer;

  // Custom Checkpoint Anywhere state
  bool m_has_custom_checkpoint;
  std::string m_custom_checkpoint_sector;
  Vector m_custom_checkpoint_pos;
  float m_checkpoint_anim_time;

private:
  NetworkManager(const NetworkManager&) = delete;
  NetworkManager& operator=(const NetworkManager&) = delete;
};
