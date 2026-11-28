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

#include "network/network_manager.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <ctime>
#include <iomanip>
#include <physfs.h>
#include <sstream>

#include "audio/sound_manager.hpp"
#include "control/input_manager.hpp"
#include "gui/menu_manager.hpp"
#include "math/rectf.hpp"
#include "math/util.hpp"
#include "object/camera.hpp"
#include "object/player.hpp"
#include "object/sprite_particle.hpp"
#include "supertux/colorscheme.hpp"
#include "supertux/constants.hpp"
#include "supertux/game_manager.hpp"
#include "supertux/game_session.hpp"
#include "supertux/gameconfig.hpp"
#include "supertux/globals.hpp"
#include "supertux/level.hpp"
#include "supertux/resources.hpp"
#include "supertux/savegame.hpp"
#include "supertux/screen_manager.hpp"
#include "supertux/sector.hpp"
#include "supertux/world.hpp"
#include "util/file_system.hpp"
#include "util/gettext.hpp"
#include "util/log.hpp"
#include "video/canvas.hpp"
#include "video/color.hpp"
#include "video/drawing_context.hpp"
#include "worldmap/tux.hpp"
#include "worldmap/worldmap.hpp"
#include "worldmap/worldmap_sector.hpp"

namespace {

constexpr uint32_t PROTOCOL_MAGIC = 0x53545854U; // "STXT" (SuperTux Tunnel v2)
constexpr uint8_t PROTOCOL_VERSION = 2;

enum PacketType : uint8_t {
  PKT_CLIENT_INPUT = 5,
  PKT_HOST_SNAPSHOT = 6,
  PKT_RELIABLE_EVENT = 7
};

enum ReliableEventType : uint8_t {
  EVT_START_LEVEL = 1,
  EVT_SECTOR_CHANGE = 2,
  EVT_RESTART_LEVEL = 3,
  EVT_ABORT_LEVEL = 4,
  EVT_CUSTOM_CHECKPOINT_SET = 5,
  EVT_CUSTOM_CHECKPOINT_TELEPORT = 6,
  EVT_RULES_UPDATE = 7,
  EVT_WORLDMAP_LOAD = 8,
  EVT_FORCE_TELEPORT_TO_POS = 9
};

class ByteWriter final
{
public:
  ByteWriter() : m_buf() { m_buf.reserve(512); }

  void write_u8(uint8_t v) { m_buf.push_back(v); }
  void write_u16(uint16_t v)
  {
    m_buf.push_back(static_cast<uint8_t>((v >> 8U) & 0xFFU));
    m_buf.push_back(static_cast<uint8_t>(v & 0xFFU));
  }
  void write_u32(uint32_t v)
  {
    m_buf.push_back(static_cast<uint8_t>((v >> 24U) & 0xFFU));
    m_buf.push_back(static_cast<uint8_t>((v >> 16U) & 0xFFU));
    m_buf.push_back(static_cast<uint8_t>((v >> 8U) & 0xFFU));
    m_buf.push_back(static_cast<uint8_t>(v & 0xFFU));
  }
  void write_i32(int32_t v) { write_u32(static_cast<uint32_t>(v)); }
  void write_f32(float v)
  {
    uint32_t bits = 0;
    std::memcpy(&bits, &v, sizeof(uint32_t));
    write_u32(bits);
  }
  void write_str(const std::string& s)
  {
    size_t len = std::min<size_t>(s.size(), 255);
    write_u8(static_cast<uint8_t>(len));
    for (size_t i = 0; i < len; ++i)
      m_buf.push_back(static_cast<uint8_t>(s[i]));
  }

  std::vector<uint8_t> take() { return std::move(m_buf); }

private:
  std::vector<uint8_t> m_buf;
};

class ByteReader final
{
public:
  ByteReader(const uint8_t* data, size_t size) :
    m_data(data), m_size(size), m_pos(0), m_ok(true)
  {}

  bool ok() const { return m_ok; }

  uint8_t read_u8()
  {
    if (m_pos + 1 > m_size) { m_ok = false; return 0; }
    return m_data[m_pos++];
  }
  uint16_t read_u16()
  {
    uint16_t hi = read_u8();
    uint16_t lo = read_u8();
    return static_cast<uint16_t>((hi << 8U) | lo);
  }
  uint32_t read_u32()
  {
    uint32_t b0 = read_u8();
    uint32_t b1 = read_u8();
    uint32_t b2 = read_u8();
    uint32_t b3 = read_u8();
    return (b0 << 24U) | (b1 << 16U) | (b2 << 8U) | b3;
  }
  int32_t read_i32() { return static_cast<int32_t>(read_u32()); }
  float read_f32()
  {
    uint32_t bits = read_u32();
    float v = 0.0f;
    std::memcpy(&v, &bits, sizeof(float));
    return v;
  }
  std::string read_str()
  {
    uint8_t len = read_u8();
    if (!m_ok || m_pos + len > m_size) { m_ok = false; return ""; }
    std::string out(reinterpret_cast<const char*>(m_data + m_pos), len);
    m_pos += len;
    return out;
  }

private:
  const uint8_t* m_data;
  size_t m_size;
  size_t m_pos;
  bool m_ok;
};

void write_header(ByteWriter& w, PacketType type)
{
  w.write_u32(PROTOCOL_MAGIC);
  w.write_u8(PROTOCOL_VERSION);
  w.write_u8(static_cast<uint8_t>(type));
}

Player* find_player_by_id(Sector& sector, int id)
{
  for (Player* p : sector.get_players())
  {
    if (p && p->get_id() == id)
      return p;
  }
  return nullptr;
}

Savegame& ensure_client_savegame(const std::string& path_hint)
{
  if (GameManager::current()->m_savegame)
    return *GameManager::current()->m_savegame;

  std::string dir = FileSystem::dirname(path_hint);
  while (!dir.empty() && dir.back() == '/')
    dir.pop_back();

  std::string world_name = FileSystem::basename(dir);
  if (world_name.empty() || world_name == ".")
    world_name = "world1";

  GameManager::current()->m_savegame = Savegame::from_current_profile(world_name);
  return *GameManager::current()->m_savegame;
}

void write_full_leash_config_to_str(std::string& out_serialized)
{
  if (!g_config)
    return;
  std::ostringstream ss;
  ss << (g_config->multiplayer_leash_enabled ? 1 : 0) << ";"
     << g_config->multiplayer_leash_length << ";"
     << g_config->multiplayer_leash_stiffness << ";"
     << g_config->multiplayer_leash_reel_force << ";"
     << g_config->multiplayer_leash_min_reel_length << ";"
     << g_config->multiplayer_leash_topology << ";"
     << g_config->multiplayer_leash_pull_sharing << ";"
     << g_config->multiplayer_leash_style << ";"
     << (g_config->multiplayer_leash_rescue_hang ? 1 : 0) << ";"
     << (g_config->multiplayer_leash_snap_teleport ? 1 : 0) << ";"
     << g_config->multiplayer_leash_snap_distance << ";"
     << (g_config->multiplayer_custom_checkpoints ? 1 : 0);
  out_serialized = ss.str();
}

void apply_full_leash_config_from_str(const std::string& serialized)
{
  if (!g_config || serialized.empty())
    return;
  std::vector<std::string> parts;
  std::stringstream ss(serialized);
  std::string tok;
  while (std::getline(ss, tok, ';'))
    parts.push_back(tok);

  if (parts.size() >= 12)
  {
    try
    {
      g_config->multiplayer_leash_enabled = (std::stoi(parts[0]) != 0);
      g_config->multiplayer_leash_length = std::stof(parts[1]);
      g_config->multiplayer_leash_stiffness = std::stof(parts[2]);
      g_config->multiplayer_leash_reel_force = std::stof(parts[3]);
      g_config->multiplayer_leash_min_reel_length = std::stof(parts[4]);
      g_config->multiplayer_leash_topology = std::stoi(parts[5]);
      g_config->multiplayer_leash_pull_sharing = std::stoi(parts[6]);
      g_config->multiplayer_leash_style = std::stoi(parts[7]);
      g_config->multiplayer_leash_rescue_hang = (std::stoi(parts[8]) != 0);
      g_config->multiplayer_leash_snap_teleport = (std::stoi(parts[9]) != 0);
      g_config->multiplayer_leash_snap_distance = std::stof(parts[10]);
      g_config->multiplayer_custom_checkpoints = (std::stoi(parts[11]) != 0);
      g_config->check_values();
    }
    catch (...) {}
  }
}

} // namespace

// ============================================================================
// NetworkManager
// ============================================================================

NetworkManager::NetworkManager() :
  m_http_server(),
  m_cloudflared(),
  m_http_client(),
  m_role(Role::NONE),
  m_state(ConnectionState::OFFLINE),
  m_local_player_id(0),
  m_status_message(_("Offline")),
  m_peers(),
  m_remote_states(),
  m_input_seq(0),
  m_snapshot_seq(0),
  m_next_event_id(1),
  m_received_event_ids(),
  m_state_send_timer(0.0f),
  m_input_send_timer(0.0f),
  m_last_pending_join_count(0),
  m_last_observed_slug(),
  m_ui_revision(1),
  m_current_levelfile(),
  m_current_worldmapfile(),
  m_any_retracting(false),
  m_current_effective_leash_length(320.0f),
  m_leash_hud_flash_timer(0.0f),
  m_has_custom_checkpoint(false),
  m_custom_checkpoint_sector(),
  m_custom_checkpoint_pos(0.0f, 0.0f),
  m_checkpoint_anim_time(0.0f)
{
}

NetworkManager::~NetworkManager()
{
  disconnect();
}

bool
NetworkManager::start_online_host()
{
  disconnect();

  // If local multiplayer had a 2nd local player, trim back to Player 1 so Online uses clean slots 0..3
  if (InputManager::current())
  {
    while (InputManager::current()->get_num_users() > 1)
    {
      int removed_id = InputManager::current()->get_num_users() - 1;
      if (GameSession::current())
        GameSession::current()->on_player_removed(removed_id);
      InputManager::current()->pop_user();
    }
  }

  if (!m_http_server.start(0))
  {
    m_status_message = _("Failed to start local tunnel server.");
    return false;
  }

  m_role = Role::HOST;
  m_state = ConnectionState::STARTING_TUNNEL;
  m_local_player_id = 0;
  m_state_send_timer = 0.0f;
  m_received_event_ids.clear();

  const char* wdir = PHYSFS_getWriteDir();
  std::string user_dir = wdir ? wdir : "";
  m_cloudflared.start(m_http_server.get_bound_port(), "", user_dir);

  m_status_message = _("Starting Cloudflare Try-Tunnel...");

  if (GameSession::current() && !GameSession::current()->get_level_file().empty())
    m_current_levelfile = GameSession::current()->get_level_file();
  else if (worldmap::WorldMap::current())
    m_current_worldmapfile = worldmap::WorldMap::current()->get_filename();

  m_http_server.set_latest_snapshot(build_host_snapshot_packet());
  return true;
}

bool
NetworkManager::connect_by_slug(const std::string& slug_input)
{
  std::string norm_slug = CloudflareTunnelHelper::normalize_slug(slug_input);
  if (norm_slug.empty())
  {
    m_status_message = _("Please enter the TryCloudflare code (e.g. myapp123).");
    return false;
  }

  disconnect();

  std::string nick = (g_config && !g_config->p2p_nickname.empty()) ? g_config->p2p_nickname : "Tux";
  if (!m_http_client.connect_to_slug(norm_slug, nick))
  {
    m_status_message = _("Invalid tunnel code.");
    return false;
  }

  if (g_config)
    g_config->p2p_last_room_code = norm_slug;

  m_role = Role::CLIENT;
  m_state = ConnectionState::WAITING_APPROVAL;
  m_local_player_id = 0;
  m_status_message = _("Connecting to ") + norm_slug + ".trycloudflare.com...";
  return true;
}

bool
NetworkManager::approve_join_pin(const std::string& pin_4digit, std::string* out_approved_nick)
{
  if (m_role != Role::HOST)
    return false;

  std::string nick;
  int pid = m_http_server.approve_by_pin(pin_4digit, nick);
  if (pid < 1 || pid >= MAX_ONLINE_PLAYERS)
    return false;

  while (InputManager::current() && InputManager::current()->get_num_users() <= pid)
  {
    InputManager::current()->push_user();
  }

  auto& slot = m_peers[static_cast<size_t>(pid)];
  slot.active = true;
  slot.player_id = pid;
  slot.nickname = nick.empty() ? ("Player " + std::to_string(pid + 1)) : nick;
  slot.last_heard = g_real_time;
  slot.remote_controller.reset();

  // Spawn player immediately beside Host if already in a level!
  if (auto* session = GameSession::current())
  {
    if (Sector::current() && !find_player_by_id(*Sector::current(), pid))
    {
      session->on_player_added(pid);
      if (Player* spawned = find_player_by_id(*Sector::current(), pid))
      {
        Player* host_p = find_player_by_id(*Sector::current(), 0);
        Vector spawn_pos = host_p ? (host_p->get_pos() + Vector(-24.0f, -6.0f)) : Vector(100.0f, 100.0f);
        spawned->p2p_revive_at(spawn_pos);
      }
    }
  }

  // Push initial rules & active level/worldmap to the newly approved player
  broadcast_rules();
  if (GameSession::current() && !GameSession::current()->get_level_file().empty())
  {
    queue_reliable_event(EVT_START_LEVEL, GameSession::current()->get_level_file(), "", 0.0f, 0.0f, 0, pid);
  }
  else if (worldmap::WorldMap::current() && worldmap::WorldMapSector::current())
  {
    queue_reliable_event(EVT_WORLDMAP_LOAD,
                         worldmap::WorldMap::current()->get_filename(),
                         worldmap::WorldMapSector::current()->get_name(),
                         0.0f, 0.0f, 0, pid);
  }
  m_http_server.set_latest_snapshot(build_host_snapshot_packet());

  if (SoundManager::current())
    SoundManager::current()->play("sounds/savebell2.wav");

  m_status_message = slot.nickname + _(" approved & connected (Player ") + std::to_string(pid + 1) + ")!";
  ++m_ui_revision;
  if (out_approved_nick)
    *out_approved_nick = slot.nickname;

  log_info << "[Online] Approved 4-digit PIN for '" << slot.nickname << "' -> Player " << (pid + 1) << std::endl;
  return true;
}

bool
NetworkManager::host_teleport_to_self(int target_player_id)
{
  if (m_role != Role::HOST)
    return false;

  Sector* sector = Sector::current();
  if (!sector)
    return false;

  Player* host_p = find_player_by_id(*sector, 0);
  if (!host_p || !host_p->is_alive())
    return false;

  const Vector host_pos = host_p->get_pos();
  bool any_teleported = false;

  for (Player* p : sector->get_players())
  {
    if (!p || p->get_id() == 0)
      continue;
    if (target_player_id >= 1 && p->get_id() != target_player_id)
      continue;

    Vector dest = host_pos + Vector(static_cast<float>(p->get_id()) * -14.0f, -4.0f);
    p->p2p_revive_at(dest);
    queue_reliable_event(EVT_FORCE_TELEPORT_TO_POS, sector->get_name(), "",
                         dest.x, dest.y, p->get_id(), p->get_id());
    any_teleported = true;
  }

  if (any_teleported)
  {
    if (SoundManager::current())
      SoundManager::current()->play("sounds/warp.wav", host_pos);
    m_http_server.set_latest_snapshot(build_host_snapshot_packet());
  }
  return any_teleported;
}

bool
NetworkManager::host_kick_player(int target_player_id)
{
  if (m_role != Role::HOST || target_player_id < 1 || target_player_id >= MAX_ONLINE_PLAYERS)
    return false;

  bool ok = m_http_server.kick_player(target_player_id);
  auto& slot = m_peers[static_cast<size_t>(target_player_id)];
  if (slot.active)
  {
    std::string kicked_name = slot.nickname;
    slot.clear();
    if (GameSession::current())
      GameSession::current()->on_player_removed(target_player_id);
    m_status_message = _("Kicked ") + kicked_name;
    ++m_ui_revision;
    ok = true;
  }
  return ok;
}

std::vector<NetworkManager::PeerInfo>
NetworkManager::get_connected_peers() const
{
  std::vector<PeerInfo> out;
  for (int i = 1; i < MAX_ONLINE_PLAYERS; ++i)
  {
    const auto& slot = m_peers[static_cast<size_t>(i)];
    if (slot.active)
      out.push_back(PeerInfo{ slot.player_id, slot.nickname, slot.ping_ms });
  }
  return out;
}

int
NetworkManager::get_ping_ms() const
{
  if (m_role == Role::CLIENT)
    return m_http_client.get_ping_ms();

  if (m_role == Role::HOST)
  {
    int sum = 0;
    int cnt = 0;
    for (int i = 1; i < MAX_ONLINE_PLAYERS; ++i)
    {
      if (m_peers[static_cast<size_t>(i)].active && m_peers[static_cast<size_t>(i)].ping_ms > 0)
      {
        sum += m_peers[static_cast<size_t>(i)].ping_ms;
        ++cnt;
      }
    }
    return (cnt > 0) ? (sum / cnt) : 0;
  }
  return 0;
}

int
NetworkManager::get_pending_join_count() const
{
  if (m_role != Role::HOST)
    return 0;
  return static_cast<int>(m_http_server.get_pending_joins().size());
}

std::string
NetworkManager::get_tunnel_slug() const
{
  if (m_role == Role::HOST)
  {
    std::string s = m_cloudflared.get_slug();
    if (!s.empty())
      return s;
    if (m_http_server.is_running())
      return "127.0.0.1:" + std::to_string(m_http_server.get_bound_port());
  }
  else if (m_role == Role::CLIENT)
  {
    return m_http_client.get_slug();
  }
  return "";
}

std::string
NetworkManager::get_tunnel_full_url() const
{
  return m_cloudflared.get_full_url();
}

void
NetworkManager::disconnect(const std::string& reason)
{
  m_http_client.disconnect();
  m_cloudflared.stop();
  m_http_server.stop();

  if (m_role != Role::NONE && InputManager::current())
  {
    while (InputManager::current()->get_num_users() > 1)
    {
      int removed_id = InputManager::current()->get_num_users() - 1;
      if (GameSession::current())
        GameSession::current()->on_player_removed(removed_id);
      InputManager::current()->pop_user();
    }
  }

  m_role = Role::NONE;
  m_state = ConnectionState::OFFLINE;
  m_local_player_id = 0;
  for (auto& peer : m_peers)
    peer.clear();
  for (auto& st : m_remote_states)
    st = RemotePlayerState{};
  m_received_event_ids.clear();
  m_last_pending_join_count = 0;
  m_last_observed_slug.clear();
  ++m_ui_revision;

  m_status_message = reason.empty() ? _("Offline") : reason;
}

int
NetworkManager::get_connected_player_count() const
{
  if (m_role == Role::NONE)
    return InputManager::current() ? std::min(InputManager::current()->get_num_users(), MAX_LOCAL_PLAYERS) : 1;

  if (m_role == Role::HOST)
  {
    int count = 1;
    for (int i = 1; i < MAX_ONLINE_PLAYERS; ++i)
    {
      if (m_peers[static_cast<size_t>(i)].active)
        ++count;
    }
    return count;
  }

  int count = 0;
  for (const auto& st : m_remote_states)
  {
    if (st.present)
      ++count;
  }
  return std::max(1, count);
}

void
NetworkManager::update(float dt_sec)
{
  m_checkpoint_anim_time += dt_sec;
  if (m_leash_hud_flash_timer > 0.0f)
    m_leash_hud_flash_timer = std::max(0.0f, m_leash_hud_flash_timer - dt_sec);

  if (m_role == Role::HOST)
  {
    auto cf_status = m_cloudflared.get_status();
    if (cf_status == CloudflaredProcess::Status::READY)
    {
      m_state = ConnectionState::HOSTING;
      std::string cur_slug = m_cloudflared.get_slug();
      if (cur_slug != m_last_observed_slug)
      {
        m_last_observed_slug = cur_slug;
        ++m_ui_revision;
      }

      int pending = get_pending_join_count();
      if (pending != m_last_pending_join_count)
      {
        if (pending > m_last_pending_join_count && SoundManager::current())
          SoundManager::current()->play("sounds/coin.wav");
        m_last_pending_join_count = pending;
        ++m_ui_revision;
      }

      if (pending > 0)
        m_status_message = _("Code: ") + cur_slug + _("  |  ") + std::to_string(pending) + _(" Join Request(s) waiting for 4-digit PIN!");
      else
        m_status_message = _("Hosting! Share Tunnel Code: ") + cur_slug;
    }
    else if (cf_status == CloudflaredProcess::Status::FAILED)
    {
      if (m_state != ConnectionState::HOSTING)
        ++m_ui_revision;
      m_state = ConnectionState::HOSTING;
      int pending = get_pending_join_count();
      if (pending != m_last_pending_join_count)
      {
        if (pending > m_last_pending_join_count && SoundManager::current())
          SoundManager::current()->play("sounds/coin.wav");
        m_last_pending_join_count = pending;
        ++m_ui_revision;
      }
      m_status_message = m_cloudflared.get_error_message() + " (Local fallback: 127.0.0.1:" + std::to_string(m_http_server.get_bound_port()) + ")";
    }

    process_host_tunnel_updates();

    m_state_send_timer -= dt_sec;
    if (m_state_send_timer <= 0.0f)
    {
      m_state_send_timer = 1.0f / 60.0f;
      m_http_server.set_latest_snapshot(build_host_snapshot_packet());
    }
  }
  else if (m_role == Role::CLIENT)
  {
    process_client_tunnel_updates();
    if (m_role == Role::NONE)
      return; // Disconnected/kicked inside update

    if (m_state == ConnectionState::CONNECTED)
    {
      m_input_send_timer -= dt_sec;
      if (m_input_send_timer <= 0.0f)
      {
        m_input_send_timer = 1.0f / 60.0f;
        m_http_client.set_outgoing_input(build_client_input_packet());
      }
    }
  }

  // Enforce Local Multiplayer cap of 2 players whenever offline!
  if (m_role == Role::NONE && InputManager::current())
  {
    while (InputManager::current()->get_num_users() > MAX_LOCAL_PLAYERS)
    {
      int removed_id = InputManager::current()->get_num_users() - 1;
      if (GameSession::current())
        GameSession::current()->on_player_removed(removed_id);
      InputManager::current()->pop_user();
    }
  }

  // Gameplay features (Physical Leash + Custom Checkpoints + Online Player Sync)
  if (auto* session = GameSession::current())
  {
    if (Sector* sector = Sector::current())
    {
      if (m_role == Role::HOST)
      {
        apply_host_peer_controllers(*sector);
      }
      else if (m_role == Role::CLIENT && m_state == ConnectionState::CONNECTED)
      {
        apply_client_player_states(*sector, dt_sec);
      }

      if (session->is_active())
      {
        update_gameplay_features(*session, *sector, dt_sec);
      }
    }
  }
}

void
NetworkManager::process_host_tunnel_updates()
{
  auto active_sessions = m_http_server.pull_client_updates();
  std::array<bool, MAX_ONLINE_PLAYERS> seen_active = { true, false, false, false };

  for (const auto& sess : active_sessions)
  {
    if (sess.player_id < 1 || sess.player_id >= MAX_ONLINE_PLAYERS)
      continue;
    seen_active[static_cast<size_t>(sess.player_id)] = true;
    auto& slot = m_peers[static_cast<size_t>(sess.player_id)];
    if (!slot.active)
    {
      slot.active = true;
      slot.player_id = sess.player_id;
      slot.nickname = sess.nickname;
    }
    slot.last_heard = g_real_time;

    if (!sess.latest_client_packet.empty())
    {
      ByteReader r(sess.latest_client_packet.data(), sess.latest_client_packet.size());
      uint32_t magic = r.read_u32();
      uint8_t ver = r.read_u8();
      uint8_t pkt_type = r.read_u8();
      if (r.ok() && magic == PROTOCOL_MAGIC && ver == PROTOCOL_VERSION)
      {
        if (pkt_type == PKT_CLIENT_INPUT)
        {
          uint32_t seq = r.read_u32();
          uint8_t pid = r.read_u8();
          uint32_t mask = r.read_u32();
          (void)pid;
          if (r.ok() && (seq >= slot.last_input_seq || (slot.last_input_seq - seq) > 100000U))
          {
            slot.last_input_seq = seq;
            slot.input_mask = mask;
          }
        }
        else if (pkt_type == PKT_RELIABLE_EVENT)
        {
          apply_reliable_bytes(sess.latest_client_packet);
        }
      }
    }
  }

  // Despawn peers that timed out or disconnected
  for (int pid = 1; pid < MAX_ONLINE_PLAYERS; ++pid)
  {
    auto& slot = m_peers[static_cast<size_t>(pid)];
    if (slot.active && !seen_active[static_cast<size_t>(pid)])
    {
      std::string left_name = slot.nickname;
      slot.clear();
      if (GameSession::current())
        GameSession::current()->on_player_removed(pid);
      m_status_message = left_name + _(" disconnected.");
    }
  }
}

void
NetworkManager::process_client_tunnel_updates()
{
  auto phase = m_http_client.get_phase();
  if (phase == TunnelHttpClient::Phase::REQUESTING_PIN)
  {
    m_state = ConnectionState::WAITING_APPROVAL;
    m_status_message = m_http_client.get_status_text();
  }
  else if (phase == TunnelHttpClient::Phase::WAITING_HOST_APPROVAL)
  {
    m_state = ConnectionState::WAITING_APPROVAL;
    m_status_message = _("Waiting for Host — Your 4-Digit Code: ") + m_http_client.get_4digit_pin();
  }
  else if (phase == TunnelHttpClient::Phase::KICKED)
  {
    disconnect(_("You were kicked by the Host."));
    return;
  }
  else if (phase == TunnelHttpClient::Phase::FAILED)
  {
    std::string err = m_http_client.get_status_text();
    disconnect(err.empty() ? _("Connection failed.") : err);
    return;
  }
  else if (phase == TunnelHttpClient::Phase::CONNECTED)
  {
    bool just_approved = (m_state != ConnectionState::CONNECTED);
    m_local_player_id = m_http_client.get_assigned_player_id();
    m_state = ConnectionState::CONNECTED;

    while (InputManager::current() && InputManager::current()->get_num_users() <= m_local_player_id)
    {
      InputManager::current()->push_user();
    }

    if (just_approved)
    {
      m_status_message = _("Approved! Connected as Player ") + std::to_string(m_local_player_id + 1);
      if (SoundManager::current())
        SoundManager::current()->play("sounds/savebell2.wav");
    }

    for (const auto& rel_pkt : m_http_client.pop_reliable_packets())
    {
      apply_reliable_bytes(rel_pkt);
    }

    std::vector<uint8_t> snap;
    if (m_http_client.pop_latest_snapshot(snap))
    {
      apply_snapshot_bytes(snap);
    }
  }
}

uint32_t
NetworkManager::pack_controller_mask(const Controller& controller) const
{
  uint32_t mask = 0;
  const int count = std::min(static_cast<int>(Control::CONTROLCOUNT), 31);
  for (int i = 0; i < count; ++i)
  {
    if (controller.hold(static_cast<Control>(i)))
      mask |= (1U << static_cast<uint32_t>(i));
  }
  return mask;
}

void
NetworkManager::unpack_controller_mask(uint32_t mask, Controller& controller) const
{
  controller.update();
  const int count = std::min(static_cast<int>(Control::CONTROLCOUNT), 31);
  for (int i = 0; i < count; ++i)
  {
    bool held = (mask & (1U << static_cast<uint32_t>(i))) != 0;
    controller.set_control(static_cast<Control>(i), held);
  }
}

std::vector<uint8_t>
NetworkManager::build_client_input_packet()
{
  ByteWriter w;
  write_header(w, PKT_CLIENT_INPUT);
  w.write_u32(++m_input_seq);
  w.write_u8(static_cast<uint8_t>(m_local_player_id));
  uint32_t mask = 0;
  if (InputManager::current())
    mask = pack_controller_mask(InputManager::current()->get_controller(0));
  w.write_u32(mask);
  return w.take();
}

std::vector<uint8_t>
NetworkManager::build_host_snapshot_packet()
{
  ByteWriter w;
  write_header(w, PKT_HOST_SNAPSHOT);
  w.write_u32(++m_snapshot_seq);

  std::string rules_str;
  write_full_leash_config_to_str(rules_str);
  w.write_str(rules_str);

  if (GameSession::current() && Sector::current())
  {
    w.write_u8(1); // Mode 1 = Level
    w.write_str(GameSession::current()->get_level_file());
    w.write_str(Sector::current()->get_name());

    int coins = 0;
    const auto& players = Sector::current()->get_players();
    if (!players.empty())
      coins = players[0]->get_coins();
    w.write_i32(coins);

    uint8_t flags = 0;
    if (m_any_retracting) flags |= 0x04U;
    if (m_has_custom_checkpoint) flags |= 0x08U;
    w.write_u8(flags);
    w.write_f32(m_current_effective_leash_length);
    if (m_has_custom_checkpoint)
    {
      w.write_str(m_custom_checkpoint_sector);
      w.write_f32(m_custom_checkpoint_pos.x);
      w.write_f32(m_custom_checkpoint_pos.y);
    }

    w.write_u8(static_cast<uint8_t>(players.size()));
    for (const Player* p : players)
    {
      w.write_u8(static_cast<uint8_t>(p->get_id()));
      w.write_f32(p->get_pos().x);
      w.write_f32(p->get_pos().y);
      w.write_f32(p->get_velocity().x);
      w.write_f32(p->get_velocity().y);
      w.write_u8(static_cast<uint8_t>(p->get_bonus()));
      w.write_u8(static_cast<uint8_t>(p->get_item_pocket()));

      uint8_t pflags = 0;
      if (p->is_dead()) pflags |= 0x01U;
      if (p->is_dying()) pflags |= 0x02U;
      if (p->is_winning()) pflags |= 0x04U;
      if (p->get_ghost_mode()) pflags |= 0x08U;
      if (p->is_ducked()) pflags |= 0x10U;
      if (p->get_visible()) pflags |= 0x20U;
      if (p->get_dir() != Direction::LEFT) pflags |= 0x40U;
      w.write_u8(pflags);
      w.write_str(p->get_action());
    }
  }
  else if (worldmap::WorldMap::current() && worldmap::WorldMapSector::current())
  {
    w.write_u8(2); // Mode 2 = WorldMap
    w.write_str(worldmap::WorldMap::current()->get_filename());
    w.write_str(worldmap::WorldMapSector::current()->get_name());
    Vector tile_pos = worldmap::WorldMapSector::current()->get_tux().get_tile_pos();
    w.write_f32(tile_pos.x);
    w.write_f32(tile_pos.y);
  }
  else
  {
    w.write_u8(0); // Menu
  }

  return w.take();
}

void
NetworkManager::apply_snapshot_bytes(const std::vector<uint8_t>& bytes)
{
  ByteReader r(bytes.data(), bytes.size());
  uint32_t magic = r.read_u32();
  uint8_t ver = r.read_u8();
  uint8_t pkt_type = r.read_u8();
  if (!r.ok() || magic != PROTOCOL_MAGIC || ver != PROTOCOL_VERSION || pkt_type != PKT_HOST_SNAPSHOT)
    return;

  uint32_t seq = r.read_u32();
  std::string rules_str = r.read_str();
  uint8_t mode = r.read_u8();
  if (!r.ok())
    return;

  if (seq < m_snapshot_seq && (m_snapshot_seq - seq) < 100000U)
    return;
  m_snapshot_seq = seq;

  apply_full_leash_config_from_str(rules_str);

  if (mode == 1) // Level
  {
    std::string lvl_file = r.read_str();
    std::string sec_name = r.read_str();
    int32_t coins = r.read_i32();
    uint8_t flags = r.read_u8();
    float eff_leash_len = r.read_f32();

    bool has_ckpt = (flags & 0x08U) != 0;
    std::string ckpt_sec;
    float ckpt_x = 0.0f, ckpt_y = 0.0f;
    if (has_ckpt)
    {
      ckpt_sec = r.read_str();
      ckpt_x = r.read_f32();
      ckpt_y = r.read_f32();
    }

    uint8_t pcount = r.read_u8();
    if (!r.ok())
      return;

    m_any_retracting = (flags & 0x04U) != 0;
    m_current_effective_leash_length = eff_leash_len;
    m_has_custom_checkpoint = has_ckpt;
    if (has_ckpt)
    {
      m_custom_checkpoint_sector = ckpt_sec;
      m_custom_checkpoint_pos = Vector(ckpt_x, ckpt_y);
    }

    for (auto& st : m_remote_states)
      st.present = false;

    for (uint8_t i = 0; i < pcount; ++i)
    {
      uint8_t pid = r.read_u8();
      std::string p_nick = r.read_str();
      float px = r.read_f32();
      float py = r.read_f32();
      float vx = r.read_f32();
      float vy = r.read_f32();
      uint8_t bonus = r.read_u8();
      uint8_t pocket = r.read_u8();
      uint8_t pflags = r.read_u8();
      std::string act = r.read_str();
      if (!r.ok())
        break;

      if (pid < m_remote_states.size())
      {
        auto& st = m_remote_states[pid];
        st.present = true;
        st.player_id = static_cast<int>(pid);
        st.nickname = p_nick;
        st.pos = Vector(px, py);
        st.velocity = Vector(vx, vy);
        st.snapshot_age = 0.0f;
        st.bonus = static_cast<BonusType>(bonus);
        st.pocket = static_cast<BonusType>(pocket);
        st.dead = (pflags & 0x01U) != 0;
        st.dying = (pflags & 0x02U) != 0;
        st.winning = (pflags & 0x04U) != 0;
        st.ghost = (pflags & 0x08U) != 0;
        st.duck = (pflags & 0x10U) != 0;
        st.visible = (pflags & 0x20U) != 0;
        st.dir = (pflags & 0x40U) ? 1 : -1;
        st.action = act;
      }
    }

    if (!lvl_file.empty() && (!GameSession::current() || GameSession::current()->get_level_file() != lvl_file))
    {
      MenuManager::instance().clear_menu_stack();
      Savegame& sg = ensure_client_savegame(lvl_file);
      while (sg.get_player_status().m_num_players <= m_local_player_id)
        sg.get_player_status().add_player();
      auto gs = std::make_unique<GameSession>(lvl_file, sg);
      gs->restart_level();
      gs->skip_intro();
      ScreenManager::current()->push_screen(std::move(gs));
    }
    else if (auto* gs = GameSession::current())
    {
      if (Sector::current() && Sector::current()->get_name() != sec_name && !sec_name.empty())
        gs->respawn(sec_name, DEFAULT_SPAWNPOINT_NAME);
      if (Sector::current() && !Sector::current()->get_players().empty())
        Sector::current()->get_players()[0]->get_status().coins = coins;
    }
  }
  else if (mode == 2) // Worldmap
  {
    std::string wm_file = r.read_str();
    std::string wm_sec = r.read_str();
    float tx = r.read_f32();
    float ty = r.read_f32();
    if (!r.ok())
      return;

    if (GameSession::current())
    {
      GameSession::current()->abort_level();
    }
    else if (!wm_file.empty() && (!worldmap::WorldMap::current() || worldmap::WorldMap::current()->get_filename() != wm_file))
    {
      MenuManager::instance().clear_menu_stack();
      Savegame& sg = ensure_client_savegame(wm_file);
      auto wm = std::make_unique<worldmap::WorldMap>(wm_file, sg, wm_sec);
      ScreenManager::current()->push_screen(std::move(wm));
    }
    else if (worldmap::WorldMapSector::current())
    {
      if (worldmap::WorldMapSector::current()->get_name() != wm_sec && !wm_sec.empty())
        worldmap::WorldMap::current()->set_sector(wm_sec);
      else
      {
        Vector cur = worldmap::WorldMapSector::current()->get_tux().get_tile_pos();
        if (glm::length(cur - Vector(tx, ty)) > 0.5f)
          worldmap::WorldMapSector::current()->get_tux().set_tile_pos(Vector(tx, ty));
      }
    }
  }
}

std::vector<uint8_t>
NetworkManager::serialize_reliable_event(const ReliableEvent& ev)
{
  ByteWriter w;
  write_header(w, PKT_RELIABLE_EVENT);
  w.write_u32(ev.event_id);
  w.write_u8(ev.type);
  w.write_str(ev.str_a);
  w.write_str(ev.str_b);
  w.write_f32(ev.float_a);
  w.write_f32(ev.float_b);
  w.write_i32(ev.int_a);
  return w.take();
}

void
NetworkManager::queue_reliable_event(uint8_t type, const std::string& str_a, const std::string& str_b,
                                     float fa, float fb, int32_t ia, int target_pid)
{
  if (m_role == Role::NONE)
    return;

  ReliableEvent ev;
  ev.event_id = m_next_event_id++;
  ev.type = type;
  ev.str_a = str_a;
  ev.str_b = str_b;
  ev.float_a = fa;
  ev.float_b = fb;
  ev.int_a = ia;

  auto bytes = serialize_reliable_event(ev);
  if (m_role == Role::HOST)
    m_http_server.queue_reliable_packet(bytes, target_pid);
  else if (m_role == Role::CLIENT)
    m_http_client.queue_outgoing_reliable(bytes);
}

void
NetworkManager::apply_reliable_bytes(const std::vector<uint8_t>& bytes)
{
  ByteReader r(bytes.data(), bytes.size());
  uint32_t magic = r.read_u32();
  uint8_t ver = r.read_u8();
  uint8_t pkt_type = r.read_u8();
  if (!r.ok() || magic != PROTOCOL_MAGIC || ver != PROTOCOL_VERSION || pkt_type != PKT_RELIABLE_EVENT)
    return;

  ReliableEvent ev;
  ev.event_id = r.read_u32();
  ev.type = r.read_u8();
  ev.str_a = r.read_str();
  ev.str_b = r.read_str();
  ev.float_a = r.read_f32();
  ev.float_b = r.read_f32();
  ev.int_a = r.read_i32();
  if (!r.ok())
    return;

  if (std::find(m_received_event_ids.begin(), m_received_event_ids.end(), ev.event_id) == m_received_event_ids.end())
  {
    m_received_event_ids.push_back(ev.event_id);
    if (m_received_event_ids.size() > 128)
      m_received_event_ids.pop_front();
    handle_reliable_event(ev);
  }
}

void
NetworkManager::handle_reliable_event(const ReliableEvent& ev)
{
  switch (ev.type)
  {
    case EVT_START_LEVEL:
    {
      if (m_role != Role::CLIENT || ev.str_a.empty())
        break;
      m_has_custom_checkpoint = false;
      if (!GameSession::current() || GameSession::current()->get_level_file() != ev.str_a)
      {
        if (GameSession::current())
          ScreenManager::current()->pop_screen();
        MenuManager::instance().clear_menu_stack();
        Savegame& sg = ensure_client_savegame(ev.str_a);
        while (sg.get_player_status().m_num_players <= m_local_player_id)
          sg.get_player_status().add_player();
        auto gs = std::make_unique<GameSession>(ev.str_a, sg);
        gs->restart_level();
        gs->skip_intro();
        ScreenManager::current()->push_screen(std::move(gs));
      }
      break;
    }

    case EVT_SECTOR_CHANGE:
    {
      if (m_role == Role::CLIENT && GameSession::current() && !ev.str_a.empty())
        GameSession::current()->respawn(ev.str_a, ev.str_b.empty() ? DEFAULT_SPAWNPOINT_NAME : ev.str_b);
      break;
    }

    case EVT_RESTART_LEVEL:
    {
      if (auto* gs = GameSession::current())
      {
        if (ev.int_a != 0)
        {
          gs->reset_button = true;
          m_has_custom_checkpoint = false;
        }
        else
        {
          gs->restart_level(true);
        }
      }
      break;
    }

    case EVT_ABORT_LEVEL:
    {
      if (m_role == Role::CLIENT && GameSession::current())
      {
        m_has_custom_checkpoint = false;
        GameSession::current()->abort_level();
      }
      break;
    }

    case EVT_CUSTOM_CHECKPOINT_SET:
    {
      if (!g_config || !g_config->multiplayer_custom_checkpoints)
        break;

      m_has_custom_checkpoint = true;
      m_custom_checkpoint_sector = ev.str_a;
      m_custom_checkpoint_pos = Vector(ev.float_a, ev.float_b);

      if (auto* gs = GameSession::current())
        gs->set_checkpoint_pos(m_custom_checkpoint_sector, m_custom_checkpoint_pos);
      if (SoundManager::current())
        SoundManager::current()->play("sounds/savebell2.wav");

      if (m_role == Role::HOST)
      {
        queue_reliable_event(EVT_CUSTOM_CHECKPOINT_SET, m_custom_checkpoint_sector, "",
                             m_custom_checkpoint_pos.x, m_custom_checkpoint_pos.y, 0);
      }
      break;
    }

    case EVT_CUSTOM_CHECKPOINT_TELEPORT:
    {
      if (m_has_custom_checkpoint)
      {
        if (m_role == Role::HOST)
        {
          teleport_to_custom_checkpoint();
        }
        else if (Sector::current() && Sector::current()->get_name() == m_custom_checkpoint_sector)
        {
          for (Player* p : Sector::current()->get_players())
          {
            p->p2p_revive_at(m_custom_checkpoint_pos + Vector(static_cast<float>(p->get_id()) * 16.0f, 0.0f));
          }
          if (SoundManager::current())
            SoundManager::current()->play("sounds/warp.wav");
        }
      }
      break;
    }

    case EVT_RULES_UPDATE:
    {
      if (m_role == Role::CLIENT)
      {
        apply_full_leash_config_from_str(ev.str_a);
        m_leash_hud_flash_timer = 2.5f;
      }
      break;
    }

    case EVT_WORLDMAP_LOAD:
    {
      if (m_role == Role::CLIENT && !ev.str_a.empty())
      {
        if (GameSession::current())
          GameSession::current()->abort_level();
        if (!worldmap::WorldMap::current() || worldmap::WorldMap::current()->get_filename() != ev.str_a)
        {
          MenuManager::instance().clear_menu_stack();
          Savegame& sg = ensure_client_savegame(ev.str_a);
          auto wm = std::make_unique<worldmap::WorldMap>(ev.str_a, sg, ev.str_b);
          ScreenManager::current()->push_screen(std::move(wm));
        }
      }
      break;
    }

    case EVT_FORCE_TELEPORT_TO_POS:
    {
      if (m_role == Role::CLIENT && Sector::current() && Sector::current()->get_name() == ev.str_a)
      {
        if (Player* p = find_player_by_id(*Sector::current(), ev.int_a))
        {
          p->p2p_revive_at(Vector(ev.float_a, ev.float_b));
          if (SoundManager::current())
            SoundManager::current()->play("sounds/warp.wav");
        }
      }
      break;
    }

    default:
      break;
  }
}

void
NetworkManager::ensure_player_exists(Sector& sector, int player_id)
{
  if (find_player_by_id(sector, player_id))
    return;

  while (InputManager::current() && InputManager::current()->get_num_users() <= player_id)
  {
    InputManager::current()->push_user();
  }

  if (auto* gs = GameSession::current())
  {
    gs->on_player_added(player_id);
    if (Player* spawned = find_player_by_id(sector, player_id))
    {
      Player* p0 = find_player_by_id(sector, 0);
      Vector sp = p0 ? p0->get_pos() : Vector(100.0f, 100.0f);
      spawned->p2p_revive_at(sp);
    }
  }
}

void
NetworkManager::apply_host_peer_controllers(Sector& sector)
{
  for (int pid = 1; pid < MAX_ONLINE_PLAYERS; ++pid)
  {
    auto& peer = m_peers[static_cast<size_t>(pid)];
    if (!peer.active)
      continue;

    ensure_player_exists(sector, peer.player_id);
    unpack_controller_mask(peer.input_mask, peer.remote_controller);

    if (Player* p = find_player_by_id(sector, peer.player_id))
    {
      p->set_controller(&peer.remote_controller);
    }
  }
}

void
NetworkManager::apply_client_player_states(Sector& sector, float dt_sec)
{
  ensure_player_exists(sector, m_local_player_id);

  if (InputManager::current())
  {
    Controller& local_hw_ctrl = InputManager::current()->get_controller(0);
    if (Player* local_p = find_player_by_id(sector, m_local_player_id))
    {
      local_p->set_controller(&local_hw_ctrl);
      local_p->p2p_force_action("");
    }
  }

  for (auto& st : m_remote_states)
  {
    if (!st.present)
      continue;

    st.snapshot_age = std::min(st.snapshot_age + dt_sec, 0.12f);

    ensure_player_exists(sector, st.player_id);
    Player* p = find_player_by_id(sector, st.player_id);
    if (!p)
      continue;

    if (p->get_bonus() != st.bonus)
      p->set_bonus(st.bonus, false, false);

    if (st.player_id == m_local_player_id)
    {
      if ((st.dead || st.dying) && p->is_alive())
      {
        p->kill(true);
      }
      else if (!st.dead && !st.dying && !p->is_alive())
      {
        p->p2p_revive_at(st.pos);
      }
      else if (p->is_alive())
      {
        Vector target_pos = st.pos + st.velocity * std::min(st.snapshot_age, 0.04f);
        Vector diff = target_pos - p->get_pos();
        float err = glm::length(diff);
        if (err > 110.0f)
        {
          p->set_pos(st.pos);
          p->set_velocity(st.velocity.x, st.velocity.y);
        }
        else if (err > 10.0f)
        {
          // Smooth exponential reconciliation without frame-rate dependent jitter
          float blend = 1.0f - std::exp(-14.0f * dt_sec);
          p->set_pos(p->get_pos() + diff * blend);
          if (m_any_retracting || (g_config && g_config->multiplayer_leash_enabled))
          {
            Vector blended_vel = p->get_velocity() * (1.0f - blend) + st.velocity * blend;
            p->set_velocity(blended_vel.x, blended_vel.y);
          }
        }
      }
    }
    else
    {
      static Controller s_dummy_controller;
      p->set_controller(&s_dummy_controller);

      if (!st.dead && !st.dying && !p->is_alive())
        p->p2p_revive_at(st.pos);
      else if ((st.dead || st.dying) && p->is_alive())
        p->kill(true);

      // Dead-reckoning target along velocity over snapshot_age (clamped to 80 ms) + exponential smoothing
      Vector extrapolated = st.pos + st.velocity * std::min(st.snapshot_age, 0.08f);
      Vector diff = extrapolated - p->get_pos();
      float dist = glm::length(diff);
      if (dist > 140.0f)
      {
        p->set_pos(st.pos);
      }
      else
      {
        float alpha = 1.0f - std::exp(-22.0f * dt_sec);
        p->set_pos(p->get_pos() + diff * alpha);
      }
      p->set_velocity(st.velocity.x, st.velocity.y);
      p->set_dir(st.dir >= 0);
      p->set_visible(st.visible);
      p->p2p_force_action(st.action);
    }
  }
}

void
NetworkManager::update_gameplay_features(GameSession& session, Sector& sector, float dt_sec)
{
  if (g_config && g_config->multiplayer_custom_checkpoints)
  {
    for (Player* p : sector.get_players())
    {
      if (!p || !p->is_alive())
        continue;

      const Controller& ctrl = p->get_controller();
      if (ctrl.pressed(Control::CUSTOM_CHECKPOINT))
      {
        if (ctrl.hold(Control::DOWN) && m_has_custom_checkpoint)
          teleport_to_custom_checkpoint();
        else
          place_custom_checkpoint(p);
        break;
      }
    }
  }

  if (g_config && g_config->multiplayer_leash_enabled)
  {
    update_leash_physics(sector, dt_sec);
  }
  else
  {
    m_any_retracting = false;
  }

  (void)session;
}

std::vector<std::pair<Player*, Player*>>
NetworkManager::build_leash_pairs(const std::vector<Player*>& alive_players) const
{
  std::vector<std::pair<Player*, Player*>> pairs;
  if (alive_players.size() < 2)
    return pairs;

  const int topo = g_config ? g_config->multiplayer_leash_topology : 0;
  if (topo == 1) // Star to Host / Player 1
  {
    Player* anchor = alive_players[0];
    for (Player* p : alive_players)
    {
      if (p->get_id() == 0)
      {
        anchor = p;
        break;
      }
    }
    for (Player* p : alive_players)
    {
      if (p != anchor)
        pairs.emplace_back(anchor, p);
    }
  }
  else if (topo == 2) // All-to-All Web
  {
    for (size_t i = 0; i < alive_players.size(); ++i)
    {
      for (size_t j = i + 1; j < alive_players.size(); ++j)
        pairs.emplace_back(alive_players[i], alive_players[j]);
    }
  }
  else // 0 = Chain (P1 <-> P2 <-> P3 <-> P4)
  {
    for (size_t i = 0; i + 1 < alive_players.size(); ++i)
      pairs.emplace_back(alive_players[i], alive_players[i + 1]);
  }
  return pairs;
}

void
NetworkManager::solve_leash_pair(Sector* sector_opt,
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
                                 bool b_reels)
{
  Vector center_a = a.get_bbox().get_middle();
  Vector center_b = b.get_bbox().get_middle();
  Vector delta = center_b - center_a;
  float dist = glm::length(delta);
  if (dist < 1.0f)
    return;

  // Optional Safety Snap-Teleport when separated across walls/chasms beyond snap_distance
  if (snap_teleport && dist > std::max(snap_distance, max_dist + 96.0f))
  {
    Player* target = &a;
    Player* mover = &b;
    if (!a.on_ground() && b.on_ground())
    {
      target = &b;
      mover = &a;
    }
    Vector safe_pos = target->get_pos() + Vector(-12.0f, -4.0f);
    mover->p2p_revive_at(safe_pos);
    return;
  }

  Vector dir = delta / dist;
  const bool reeling_in = a_reels || b_reels;

  // Determine pull-weight sharing: share_a + share_b == 1.0
  // Larger share means that player gets pulled MORE (lighter), smaller share means heavier anchor!
  float share_a = 0.5f;
  float share_b = 0.5f;
  if (pull_sharing_mode == 2) // Host / First player acts as heavy anchor
  {
    if (a.get_id() == 0 && b.get_id() != 0) { share_a = 0.15f; share_b = 0.85f; }
    else if (b.get_id() == 0 && a.get_id() != 0) { share_a = 0.85f; share_b = 0.15f; }
  }
  else if (pull_sharing_mode == 0) // Grounded player anchors airborne partner
  {
    if (a.on_ground() && !b.on_ground())
    {
      share_a = rescue_hang ? 0.08f : 0.25f;
      share_b = 1.0f - share_a;
    }
    else if (b.on_ground() && !a.on_ground())
    {
      share_b = rescue_hang ? 0.08f : 0.25f;
      share_a = 1.0f - share_b;
    }
  }

  // 1. Active Reel-In ("Leash einziehen") force
  if (reeling_in && dist > min_reel_len)
  {
    float rw_a = share_a;
    float rw_b = share_b;
    if (a_reels && !b_reels) { rw_a = 0.15f; rw_b = 0.85f; }
    else if (b_reels && !a_reels) { rw_a = 0.85f; rw_b = 0.15f; }

    Vector vel_a = a.get_velocity() + dir * (reel_force * rw_a * dt_sec);
    Vector vel_b = b.get_velocity() - dir * (reel_force * rw_b * dt_sec);

    // Upward hoist assist so reeling in lifts a dangling teammate over a cliff!
    if (dir.y < -0.2f)
      vel_a.y -= (reel_force * 0.35f) * rw_a * dt_sec;
    if (dir.y > 0.2f)
      vel_b.y -= (reel_force * 0.35f) * rw_b * dt_sec;

    vel_a.x = math::clamp(vel_a.x, -750.0f, 750.0f);
    vel_b.x = math::clamp(vel_b.x, -750.0f, 750.0f);
    vel_a.y = math::clamp(vel_a.y, -850.0f, 850.0f);
    vel_b.y = math::clamp(vel_b.y, -850.0f, 850.0f);

    a.set_velocity(vel_a.x, vel_a.y);
    b.set_velocity(vel_b.x, vel_b.y);
    a.override_velocity();
    b.override_velocity();
  }

  // 2. True Physical Tether Constraint when rope reaches or exceeds max_dist!
  if (dist > max_dist)
  {
    float stretch = dist - max_dist;
    Vector va = a.get_velocity();
    Vector vb = b.get_velocity();

    // Cancel outward separating velocity component immediately (inelastic/springy rope constraint)
    Vector rel_vel = vb - va;
    float outward_speed = rel_vel.x * dir.x + rel_vel.y * dir.y;
    if (outward_speed > 0.0f)
    {
      va += dir * (outward_speed * share_a);
      vb -= dir * (outward_speed * share_b);
    }

    // Spring pull-back proportional to stretch & configured stiffness
    float spring_pull = stretch * stiffness;
    va += dir * (spring_pull * share_a);
    vb -= dir * (spring_pull * share_b);

    // Rescue Hang / Pendulum Swing support: if one player hangs below an anchored partner, counteract downward fall
    if (rescue_hang)
    {
      if (a.on_ground() && !b.on_ground() && dir.y > 0.35f && vb.y > 0.0f)
        vb.y *= 0.25f;
      else if (b.on_ground() && !a.on_ground() && dir.y < -0.35f && va.y > 0.0f)
        va.y *= 0.25f;
    }

    va.x = math::clamp(va.x, -750.0f, 750.0f);
    vb.x = math::clamp(vb.x, -750.0f, 750.0f);
    va.y = math::clamp(va.y, -850.0f, 850.0f);
    vb.y = math::clamp(vb.y, -850.0f, 850.0f);

    a.set_velocity(va.x, va.y);
    b.set_velocity(vb.x, vb.y);
    // Crucial: prevent Player::handle_horizontal_input() from clobbering the horizontal tether impulse!
    a.override_velocity();
    b.override_velocity();

    // Direct collision-safe positional projection so players physically CANNOT walk past max_dist!
    const float slop = (stiffness >= 28.0f) ? 0.0f : 6.0f;
    if (stretch > slop)
    {
      float corr = (stretch - slop) * std::min(1.0f, stiffness / 24.0f);
      Vector move_a = dir * (corr * share_a);
      Vector move_b = -dir * (corr * share_b);

      auto can_move_to = [&](Player& pl, const Vector& offset) -> bool {
        if (!sector_opt)
          return true;
        Rectf target_box = pl.get_bbox().moved(offset);
        return sector_opt->is_free_of_statics(target_box, &pl, true);
      };

      if (glm::length(move_a) > 0.01f)
      {
        if (can_move_to(a, move_a))
          a.set_pos(a.get_pos() + move_a);
        else if (can_move_to(a, Vector(move_a.x, 0.0f)))
          a.set_pos(a.get_pos() + Vector(move_a.x, 0.0f));
        else if (can_move_to(a, Vector(0.0f, move_a.y)))
          a.set_pos(a.get_pos() + Vector(0.0f, move_a.y));
      }

      if (glm::length(move_b) > 0.01f)
      {
        if (can_move_to(b, move_b))
          b.set_pos(b.get_pos() + move_b);
        else if (can_move_to(b, Vector(move_b.x, 0.0f)))
          b.set_pos(b.get_pos() + Vector(move_b.x, 0.0f));
        else if (can_move_to(b, Vector(0.0f, move_b.y)))
          b.set_pos(b.get_pos() + Vector(0.0f, move_b.y));
      }
    }
  }
}

void
NetworkManager::update_leash_physics(Sector& sector, float dt_sec)
{
  std::vector<Player*> alive_players;
  for (Player* p : sector.get_players())
  {
    if (p && p->is_alive() && !p->get_ghost_mode())
      alive_players.push_back(p);
  }

  const float base_len = g_config ? math::clamp(g_config->multiplayer_leash_length, 64.0f, 2048.0f) : 320.0f;
  const float min_reel = g_config ? math::clamp(g_config->multiplayer_leash_min_reel_length, 24.0f, base_len) : 48.0f;
  const float stiffness = g_config ? math::clamp(g_config->multiplayer_leash_stiffness, 2.0f, 60.0f) : 16.0f;
  const float reel_force = g_config ? math::clamp(g_config->multiplayer_leash_reel_force, 200.0f, 4000.0f) : 1400.0f;
  const int sharing = g_config ? g_config->multiplayer_leash_pull_sharing : 0;
  const bool rescue_hang = g_config ? g_config->multiplayer_leash_rescue_hang : true;
  const bool snap_tp = g_config ? g_config->multiplayer_leash_snap_teleport : false;
  const float snap_dist = g_config ? g_config->multiplayer_leash_snap_distance : 900.0f;

  if (alive_players.size() < 2)
  {
    m_any_retracting = false;
    m_current_effective_leash_length = base_len;
    return;
  }

  bool reeling_in = false;
  for (Player* p : alive_players)
  {
    if (p->get_controller().hold(Control::LEASH_REEL))
    {
      reeling_in = true;
      break;
    }
  }
  m_any_retracting = reeling_in;

  const float reel_speed = reel_force * 0.35f;
  if (reeling_in)
  {
    m_current_effective_leash_length = std::max(min_reel,
      m_current_effective_leash_length - reel_speed * dt_sec);
  }
  else
  {
    m_current_effective_leash_length = std::min(base_len,
      m_current_effective_leash_length + 380.0f * dt_sec);
  }

  const float active_max_dist = reeling_in ? m_current_effective_leash_length : base_len;
  auto pairs = build_leash_pairs(alive_players);

  // Run 2 constraint solver sub-iterations for rock-solid multi-player chain/star stability
  for (int iter = 0; iter < 2; ++iter)
  {
    const float sub_dt = dt_sec * 0.5f;
    for (const auto& pr : pairs)
    {
      Player* a = pr.first;
      Player* b = pr.second;
      bool a_reels = a->get_controller().hold(Control::LEASH_REEL);
      bool b_reels = b->get_controller().hold(Control::LEASH_REEL);
      solve_leash_pair(&sector, *a, *b, sub_dt, active_max_dist, min_reel,
                       stiffness, reel_force, sharing, rescue_hang,
                       snap_tp && (iter == 0), snap_dist, a_reels, b_reels);
    }
  }
}

bool
NetworkManager::place_custom_checkpoint(Player* source_player)
{
  if (!g_config || !g_config->multiplayer_custom_checkpoints)
    return false;

  GameSession* session = GameSession::current();
  Sector* sector = Sector::current();
  if (!session || !sector)
    return false;

  if (!source_player)
  {
    int target_id = is_client() ? m_local_player_id : 0;
    source_player = find_player_by_id(*sector, target_id);
    if (!source_player && !sector->get_players().empty())
      source_player = sector->get_players()[0];
  }

  if (!source_player || !source_player->is_alive())
    return false;

  m_has_custom_checkpoint = true;
  m_custom_checkpoint_sector = sector->get_name();
  m_custom_checkpoint_pos = source_player->get_pos();

  session->set_checkpoint_pos(m_custom_checkpoint_sector, m_custom_checkpoint_pos);

  if (SoundManager::current())
    SoundManager::current()->play("sounds/savebell2.wav", m_custom_checkpoint_pos);

  for (int i = 0; i < 6; ++i)
  {
    float angle = static_cast<float>(i) * (math::TAU / 6.0f);
    Vector vel(std::cos(angle) * 90.0f, std::sin(angle) * 90.0f - 60.0f);
    sector->add<SpriteParticle>("images/particles/reset.sprite", "default",
                                source_player->get_bbox().get_middle(), ANCHOR_MIDDLE,
                                vel, Vector(0.0f, 180.0f), LAYER_OBJECTS + 5);
  }

  if (is_active())
  {
    queue_reliable_event(EVT_CUSTOM_CHECKPOINT_SET, m_custom_checkpoint_sector, "",
                         m_custom_checkpoint_pos.x, m_custom_checkpoint_pos.y, 0);
  }

  return true;
}

bool
NetworkManager::teleport_to_custom_checkpoint()
{
  GameSession* session = GameSession::current();
  Sector* sector = Sector::current();
  if (!session || !sector)
    return false;

  if (!m_has_custom_checkpoint)
  {
    if (session->get_active_checkpoint_spawnpoint())
    {
      session->reset_checkpoint_button = true;
      return true;
    }
    return false;
  }

  if (sector->get_name() != m_custom_checkpoint_sector)
  {
    session->restart_level(true);
    return true;
  }

  for (Player* p : sector->get_players())
  {
    if (p)
      p->p2p_revive_at(m_custom_checkpoint_pos + Vector(static_cast<float>(p->get_id()) * 14.0f, 0.0f));
  }

  if (SoundManager::current())
    SoundManager::current()->play("sounds/warp.wav", m_custom_checkpoint_pos);

  if (m_role == Role::HOST)
  {
    queue_reliable_event(EVT_CUSTOM_CHECKPOINT_TELEPORT, m_custom_checkpoint_sector, "",
                         m_custom_checkpoint_pos.x, m_custom_checkpoint_pos.y, 0);
  }
  return true;
}

void
NetworkManager::broadcast_rules()
{
  m_leash_hud_flash_timer = 2.5f;
  if (m_role == Role::HOST && g_config)
  {
    std::string serialized;
    write_full_leash_config_to_str(serialized);
    queue_reliable_event(EVT_RULES_UPDATE, serialized);
    m_http_server.set_latest_snapshot(build_host_snapshot_packet());
  }
}

void
NetworkManager::notify_level_started(const std::string& levelfile)
{
  m_has_custom_checkpoint = false;
  m_current_levelfile = levelfile;
  if (m_role == Role::HOST && !levelfile.empty())
    queue_reliable_event(EVT_START_LEVEL, levelfile);
}

void
NetworkManager::notify_sector_changed(const std::string& sector_name, const std::string& spawnpoint_name)
{
  if (m_role == Role::HOST && !sector_name.empty())
    queue_reliable_event(EVT_SECTOR_CHANGE, sector_name, spawnpoint_name);
}

void
NetworkManager::notify_level_restarted(bool reset_checkpoint)
{
  if (reset_checkpoint)
    m_has_custom_checkpoint = false;

  if (m_role == Role::HOST)
    queue_reliable_event(EVT_RESTART_LEVEL, "", "", 0.0f, 0.0f, reset_checkpoint ? 1 : 0);
}

void
NetworkManager::notify_level_aborted()
{
  m_has_custom_checkpoint = false;
  if (m_role == Role::HOST)
    queue_reliable_event(EVT_ABORT_LEVEL);
}

void
NetworkManager::notify_worldmap_loaded(const std::string& worldmap_file, const std::string& sector_name)
{
  m_current_worldmapfile = worldmap_file;
  if (m_role == Role::HOST && !worldmap_file.empty())
    queue_reliable_event(EVT_WORLDMAP_LOAD, worldmap_file, sector_name);
}

void
NetworkManager::draw_sector_overlay(DrawingContext& context)
{
  Sector* sector = Sector::current();
  if (!sector)
    return;

  Canvas& canvas = context.color();

  // 1. Custom Checkpoint Flag/Beacon
  if (m_has_custom_checkpoint && sector->get_name() == m_custom_checkpoint_sector)
  {
    const Vector base = m_custom_checkpoint_pos + Vector(16.0f, 32.0f);
    const Vector pole_top = base + Vector(0.0f, -44.0f);
    const float wave = std::sin(m_checkpoint_anim_time * 5.0f) * 4.0f;

    canvas.draw_filled_rect(Rectf(base.x - 12.0f, base.y - 4.0f, base.x + 12.0f, base.y),
                            Color(0.2f, 0.9f, 1.0f, 0.85f), 2.0f, LAYER_OBJECTS);
    canvas.draw_filled_rect(Rectf(pole_top.x - 2.0f, pole_top.y, base.x + 2.0f, base.y),
                            Color(0.92f, 0.95f, 1.0f, 0.95f), 1.0f, LAYER_OBJECTS);
    canvas.draw_triangle(pole_top,
                         pole_top + Vector(24.0f, 7.0f + wave),
                         pole_top + Vector(0.0f, 16.0f),
                         Color(0.15f, 0.85f, 0.45f, 0.95f),
                         LAYER_OBJECTS + 1);

    if (Resources::small_font)
    {
      canvas.draw_text(Resources::small_font, "CP",
                       pole_top + Vector(0.0f, -14.0f),
                       ALIGN_CENTER, LAYER_OBJECTS + 2,
                       Color(0.6f, 1.0f, 0.7f, 0.9f));
    }
  }

  // 2. Draw Physical Leash Rope / Chain / Energy Beam according to chosen topology & visual style
  if (g_config && g_config->multiplayer_leash_enabled)
  {
    std::vector<Player*> alive_players;
    for (Player* p : sector->get_players())
    {
      if (p && p->is_alive() && !p->get_ghost_mode())
        alive_players.push_back(p);
    }

    float max_len = math::clamp(g_config->multiplayer_leash_length, 64.0f, 2048.0f);
    const int style = g_config->multiplayer_leash_style;
    auto pairs = build_leash_pairs(alive_players);

    for (const auto& pr : pairs)
    {
      Vector p1 = pr.first->get_bbox().get_middle();
      Vector p2 = pr.second->get_bbox().get_middle();
      float dist = glm::length(p2 - p1);
      float ratio = math::clamp(dist / max_len, 0.0f, 1.4f);

      Color rope_color;
      if (style == 1) // Metallic Chain Links
      {
        rope_color = m_any_retracting
          ? Color(0.75f, 0.92f, 1.0f, 0.98f)
          : (ratio < 0.95f ? Color(0.78f, 0.80f, 0.86f, 0.95f) : Color(1.0f, 0.55f, 0.25f, 0.98f));
      }
      else if (style == 2) // Elastic Energy Beam
      {
        float pulse = 0.8f + 0.2f * std::sin(m_checkpoint_anim_time * 12.0f);
        rope_color = m_any_retracting
          ? Color(0.25f, 1.0f, 1.0f, 0.98f)
          : (ratio < 0.9f ? Color(0.35f * pulse, 0.85f, 1.0f, 0.92f) : Color(1.0f, 0.25f, 0.75f, 0.98f));
      }
      else // 0 = Classic Rope
      {
        rope_color = m_any_retracting
          ? Color(0.3f, 0.95f, 1.0f, 0.95f)
          : (ratio < 0.75f
              ? Color(0.4f, 0.9f, 0.55f, 0.85f)
              : (ratio < 1.0f
                  ? Color(1.0f, 0.82f, 0.25f, 0.92f)
                  : Color(1.0f, 0.30f, 0.25f, 0.98f)));
      }

      float sag = (m_any_retracting || style == 2) ? 0.0f : std::max(0.0f, (1.0f - ratio) * 26.0f);
      constexpr int SEGMENTS = 14;
      Vector prev = p1;
      for (int s = 1; s <= SEGMENTS; ++s)
      {
        float t = static_cast<float>(s) / static_cast<float>(SEGMENTS);
        float parabola = 4.0f * t * (1.0f - t);
        Vector cur = p1 + (p2 - p1) * t + Vector(0.0f, sag * parabola);

        if (style == 1 && (s % 2 == 0))
        {
          canvas.draw_filled_rect(Rectf(cur.x - 2.5f, cur.y - 2.5f, cur.x + 2.5f, cur.y + 2.5f),
                                  rope_color, 1.0f, LAYER_OBJECTS + 3);
        }
        canvas.draw_line(prev, cur, rope_color, LAYER_OBJECTS + 2);
        canvas.draw_line(prev + Vector(0.0f, 1.5f), cur + Vector(0.0f, 1.5f),
                         Color(rope_color.red * 0.7f, rope_color.green * 0.7f, rope_color.blue * 0.7f, rope_color.alpha),
                         LAYER_OBJECTS + 2);
        prev = cur;
      }
    }
  }

  // 3. Draw player tags (with real nicknames on BOTH Host and Clients!) above Online Multiplayer players
  if (is_active() && Resources::small_font)
  {
    const std::string local_nick = (g_config && !g_config->p2p_nickname.empty()) ? g_config->p2p_nickname : "";
    for (Player* p : sector->get_players())
    {
      if (!p || !p->is_alive())
        continue;
      const int pid = p->get_id();
      std::string nick;
      if (m_role == Role::HOST)
      {
        if (pid == 0)
          nick = local_nick.empty() ? "Host" : local_nick;
        else if (pid >= 1 && pid < MAX_ONLINE_PLAYERS && m_peers[static_cast<size_t>(pid)].active)
          nick = m_peers[static_cast<size_t>(pid)].nickname;
      }
      else if (m_role == Role::CLIENT && pid >= 0 && pid < MAX_ONLINE_PLAYERS && m_remote_states[static_cast<size_t>(pid)].present)
      {
        nick = m_remote_states[static_cast<size_t>(pid)].nickname;
      }

      std::string tag = "P" + std::to_string(pid + 1);
      if (!nick.empty())
        tag += " (" + nick + ")";
      if (pid == m_local_player_id)
        tag += _(" [You]");

      Vector head = Vector(p->get_bbox().get_middle().x, p->get_bbox().get_top() - 16.0f);
      canvas.draw_text(Resources::small_font, tag, head, ALIGN_CENTER, LAYER_OBJECTS + 3,
                       pid == m_local_player_id ? Color(0.5f, 1.0f, 0.6f, 0.92f) : Color(0.6f, 0.85f, 1.0f, 0.92f));
    }
  }
}

void
NetworkManager::draw_hud(DrawingContext& context)
{
  if (!Resources::small_font)
    return;

  bool show_badge = is_active() || m_leash_hud_flash_timer > 0.0f;
  if (!show_badge)
    return;

  context.push_transform();
  context.set_translation(Vector(0.0f, 0.0f));
  context.transform().scale = 1.0f;

  Canvas& canvas = context.color();
  std::ostringstream line;

  const int ping_ms = get_ping_ms();

  if (m_role == Role::HOST)
  {
    std::string slug = get_tunnel_slug();
    line << "Online Host [Code: " << (slug.empty() ? "starting..." : slug) << "] "
         << get_connected_player_count() << "/" << MAX_ONLINE_PLAYERS << "P";
    if (ping_ms > 0)
      line << "  |  Avg Ping: " << ping_ms << "ms";
    int pending = get_pending_join_count();
    if (pending > 0)
      line << "  |  [" << pending << " JOIN PIN WAITING!]";
  }
  else if (m_role == Role::CLIENT)
  {
    if (m_state == ConnectionState::CONNECTED)
    {
      line << "Online Connected (P" << (m_local_player_id + 1) << ") "
           << get_connected_player_count() << "/" << MAX_ONLINE_PLAYERS << "P";
      if (ping_ms > 0)
        line << "  |  Ping: " << ping_ms << "ms";
    }
    else
      line << m_status_message;
  }

  if (g_config && g_config->multiplayer_leash_enabled)
  {
    if (!line.str().empty()) line << "  |  ";
    line << "Leash: " << static_cast<int>(g_config->multiplayer_leash_length) << "px";
    if (m_any_retracting)
      line << " [REELING]";
  }

  std::string text = line.str();
  if (!text.empty())
  {
    float tw = Resources::small_font->get_text_width(text);
    float cx = static_cast<float>(context.get_width()) * 0.5f;
    Rectf bg(cx - tw * 0.5f - 8.0f, 6.0f, cx + tw * 0.5f + 8.0f, 24.0f);
    canvas.draw_filled_rect(bg, Color(0.0f, 0.0f, 0.0f, 0.55f), 6.0f, LAYER_HUD);
    canvas.draw_text(Resources::small_font, text, Vector(cx, 8.0f), ALIGN_CENTER, LAYER_HUD + 1,
                     Color(0.85f, 0.95f, 1.0f, 0.95f));
  }

  context.pop_transform();
}
