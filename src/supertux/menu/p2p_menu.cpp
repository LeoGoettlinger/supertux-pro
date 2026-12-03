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

#include "supertux/menu/p2p_menu.hpp"

#include <array>
#include <cmath>
#include <SDL3/SDL.h>

#include "gui/dialog.hpp"
#include "gui/item_action.hpp"
#include "gui/item_floatfield.hpp"
#include "gui/item_goto.hpp"
#include "gui/item_inactive.hpp"
#include "gui/item_stringselect.hpp"
#include "gui/item_textfield.hpp"
#include "gui/item_toggle.hpp"
#include "gui/menu_item.hpp"
#include "gui/menu_manager.hpp"
#include "network/network_manager.hpp"
#include "supertux/colorscheme.hpp"
#include "supertux/gameconfig.hpp"
#include "supertux/globals.hpp"
#include "supertux/menu/menu_storage.hpp"
#include "util/gettext.hpp"

namespace {

constexpr std::array<float, 6> LEASH_PRESETS = { 128.0f, 192.0f, 256.0f, 320.0f, 480.0f, 640.0f };

int closest_leash_preset(float len)
{
  int best = 3;
  float best_diff = 1e9f;
  for (size_t i = 0; i < LEASH_PRESETS.size(); ++i)
  {
    float d = std::fabs(len - LEASH_PRESETS[i]);
    if (d < best_diff)
    {
      best_diff = d;
      best = static_cast<int>(i);
    }
  }
  return best;
}

} // namespace

// ============================================================================
// P2PMenu (Online Multiplayer up to 4 Players via TryCloudflare + 4-Digit PIN)
// ============================================================================

P2PMenu::P2PMenu() :
  m_join_slug_input(g_config ? g_config->p2p_last_room_code : ""),
  m_host_pin_input(""),
  m_seen_ui_revision(0)
{
  rebuild_menu();
}

P2PMenu::~P2PMenu()
{
}

void
P2PMenu::process_action(const MenuAction& action)
{
  if (NetworkManager* net = NetworkManager::current())
  {
    const uint32_t rev = net->get_ui_revision();
    if (rev != m_seen_ui_revision)
    {
      int prev_id = -1;
      if (get_active_item() >= 0 && static_cast<size_t>(get_active_item()) < m_items.size())
        prev_id = get_active_item_id();
      rebuild_menu();
      if (prev_id > 0)
        set_active_item_id(prev_id);
    }
  }
  Menu::process_action(action);
}

void
P2PMenu::refresh()
{
  rebuild_menu();
}

void
P2PMenu::rebuild_menu()
{
  clear();

  add_label(_("Online Multiplayer (Max 4 Players)"));
  add_hl();

  NetworkManager* net = NetworkManager::current();
  if (!net)
  {
    add_inactive(_("Network subsystem unavailable"));
    add_hl();
    add_back(_("Back"));
    return;
  }

  m_seen_ui_revision = net->get_ui_revision();
  add_inactive(net->get_status_message());

  if (net->is_host())
  {
    std::string slug = net->get_tunnel_slug();
    add_entry(MNID_COPY_SLUG, _("Tunnel Code (click to copy): ") + (slug.empty() ? std::string("starting...") : slug))
      .set_help(_("Share ONLY this short TryCloudflare code (from https://<code>.trycloudflare.com) with your friends!"));

    add_hl();
    int pending = net->get_pending_join_count();
    if (pending > 0)
    {
      add_inactive(std::to_string(pending) + _(" player(s) waiting! Enter their 4-Digit Code below:"));
    }
    add_textfield(_("Player 4-Digit Code"), &m_host_pin_input, MNID_APPROVE_PIN_INPUT)
      .set_help(_("Ask the connecting player for the 4-digit code shown on their screen and type it here"));

    add_entry(MNID_APPROVE_PIN_SUBMIT, _("Confirm 4-Digit Code & Connect Player"))
      .set_help(_("Approves the player with this 4-digit PIN and adds them into your session (up to 4 players)"));

    add_hl();
    add_entry(MNID_OPEN_HOST_ADMIN, _("Host Management (TP Players / Settings / Kick)"))
      .set_help(_("Teleport players to you, adjust Leash & Checkpoint rules live, or kick players"));

    add_entry(MNID_REFRESH_STATUS, _("Refresh Tunnel / Join Requests"));
    add_entry(MNID_DISCONNECT, _("Stop Hosting"));
  }
  else if (net->is_client())
  {
    if (net->get_state() == NetworkManager::ConnectionState::WAITING_APPROVAL)
    {
      std::string pin = net->get_client_4digit_pin();
      add_hl();
      add_inactive(_("Connected to Tunnel! Waiting for Host approval..."));
      add_inactive(_("YOUR 4-DIGIT CODE:  ") + (pin.empty() ? std::string("....") : pin), true);
      add_inactive(_("Tell the Host to enter this 4-digit code in their Host Menu!"));
      add_hl();
      add_entry(MNID_REFRESH_STATUS, _("Refresh Connection Status"));
    }
    else
    {
      int ping = net->get_ping_ms();
      std::string info = _("Connected to Host! Rules & Leash settings are controlled by the Host.");
      if (ping > 0)
        info += "  [Ping: " + std::to_string(ping) + " ms]";
      add_inactive(info);
    }
    add_entry(MNID_DISCONNECT, _("Disconnect from Online Session"));
  }
  else
  {
    if (g_config)
    {
      add_textfield(_("Your Nickname"), &g_config->p2p_nickname, MNID_NICKNAME)
        .set_help(_("Name displayed above your Tux and in the Host's management menu"));
    }

    add_entry(MNID_HOST_START, _("Host Online Game (Start Cloudflare Try-Tunnel)"))
      .set_help(_("Automatically launches bundled cloudflared and gives you the short tunnel code (up to 4 players)"));

    add_hl();

    add_textfield(_("Connect Code (<slug>)"), &m_join_slug_input, MNID_JOIN_SLUG_INPUT)
      .set_help(_("Enter ONLY the <slug> part of https://<slug>.trycloudflare.com (e.g. myapp123)"));

    add_entry(MNID_PASTE_AND_CONNECT, _("Paste Code from Clipboard & Connect"))
      .set_help(_("Pastes a copied TryCloudflare code or URL straight from your clipboard and connects immediately"));

    add_entry(MNID_JOIN_CONNECT, _("Connect & Get 4-Digit Code"))
      .set_help(_("Connects to https://<slug>.trycloudflare.com and shows you a 4-digit code for the Host"));
  }

  add_hl();

  const bool can_edit_rules = !net->is_client();
  if (g_config && can_edit_rules)
  {
    add_entry(MNID_OPEN_LEASH_SETTINGS,
              std::string(_("Leash Settings... ")) + (g_config->multiplayer_leash_enabled ? _("[ON]") : _("[OFF]")))
      .set_help(_("Configure physical Leash tether: length, stiffness, reel-in force, topology, rescue hang & style"));

    add_toggle(MNID_CUSTOM_CHECKPOINTS_TOGGLE, _("Checkpoints Anywhere"), &g_config->multiplayer_custom_checkpoints)
      .set_help(_("Place custom checkpoints anywhere via Hotkey (default: C) or the Pause Menu"));
  }

  add_submenu(_("Local Multiplayer (Max 2 Players)"), MenuStorage::MULTIPLAYER_MENU)
    .set_help(_("Switch to or configure Local Couch Co-Op on one device (up to 2 local players)"));

  add_submenu(_("Configure Keybinds (Keyboard)"), MenuStorage::KEYBOARD_MENU);

  add_hl();
  add_back(_("Back"));
}

void
P2PMenu::menu_action(MenuItem& item)
{
  NetworkManager* net = NetworkManager::current();
  if (!net)
    return;

  switch (item.get_id())
  {
    case MNID_HOST_START:
      net->start_online_host();
      rebuild_menu();
      break;

    case MNID_COPY_SLUG:
    {
      std::string slug = net->get_tunnel_slug();
      if (!slug.empty())
      {
        SDL_SetClipboardText(slug.c_str());
        Dialog::show_message(_("Tunnel Code copied to clipboard:\n\n") + slug +
                             _("\n\nYour friends only need to type '") + slug +
                             _("' under Connect, then tell you their 4-digit code!"));
      }
      else
      {
        rebuild_menu();
      }
      break;
    }

    case MNID_APPROVE_PIN_SUBMIT:
    {
      std::string approved_nick;
      if (net->approve_join_pin(m_host_pin_input, &approved_nick))
      {
        m_host_pin_input.clear();
        Dialog::show_message(_("Boom! Player '") + approved_nick + _("' verified & connected!"));
      }
      else
      {
        Dialog::show_message(_("No waiting player found with 4-digit code '") + m_host_pin_input +
                             _("', or the 4-player online lobby is already full."));
      }
      rebuild_menu();
      break;
    }

    case MNID_OPEN_HOST_ADMIN:
      MenuManager::instance().push_menu(std::make_unique<HostAdminMenu>());
      break;

    case MNID_OPEN_LEASH_SETTINGS:
      MenuManager::instance().push_menu(std::make_unique<LeashSettingsMenu>());
      break;

    case MNID_PASTE_AND_CONNECT:
    {
      char* clip = SDL_GetClipboardText();
      if (clip && clip[0] != '\0')
      {
        m_join_slug_input = CloudflareTunnelHelper::normalize_slug(clip);
        SDL_free(clip);
        if (!net->connect_by_slug(m_join_slug_input))
          Dialog::show_message(net->get_status_message());
      }
      else
      {
        if (clip)
          SDL_free(clip);
        Dialog::show_message(_("Clipboard is empty. Copy the Host's tunnel code first!"));
      }
      rebuild_menu();
      break;
    }

    case MNID_JOIN_CONNECT:
      if (!net->connect_by_slug(m_join_slug_input))
      {
        Dialog::show_message(net->get_status_message());
      }
      rebuild_menu();
      break;

    case MNID_REFRESH_STATUS:
      rebuild_menu();
      break;

    case MNID_DISCONNECT:
      net->disconnect();
      rebuild_menu();
      break;

    case MNID_CUSTOM_CHECKPOINTS_TOGGLE:
      if (g_config)
      {
        g_config->check_values();
        g_config->save();
      }
      net->broadcast_rules();
      break;

    default:
      break;
  }
}

// ============================================================================
// HostAdminMenu (TP Players to Self, Approve 4-Digit PIN, Live Settings, Kick)
// ============================================================================

HostAdminMenu::HostAdminMenu() :
  m_pin_input(""),
  m_seen_ui_revision(0)
{
  rebuild_menu();
}

void
HostAdminMenu::process_action(const MenuAction& action)
{
  if (NetworkManager* net = NetworkManager::current())
  {
    const uint32_t rev = net->get_ui_revision();
    if (rev != m_seen_ui_revision)
    {
      int prev_id = -1;
      if (get_active_item() >= 0 && static_cast<size_t>(get_active_item()) < m_items.size())
        prev_id = get_active_item_id();
      rebuild_menu();
      if (prev_id > 0)
        set_active_item_id(prev_id);
    }
  }
  Menu::process_action(action);
}

void
HostAdminMenu::refresh()
{
  rebuild_menu();
}

void
HostAdminMenu::rebuild_menu()
{
  clear();

  add_label(_("Host Administration"));
  add_hl();

  NetworkManager* net = NetworkManager::current();
  if (!net || !net->is_host())
  {
    add_inactive(_("You are not currently hosting an online session."));
    add_hl();
    add_back(_("Back"));
    return;
  }

  m_seen_ui_revision = net->get_ui_revision();
  add_inactive(_("Tunnel Code: ") + net->get_tunnel_slug() +
               "  (" + std::to_string(net->get_connected_player_count()) + "/4 Players)");

  // 1. 4-digit PIN approval right inside Host Admin as well
  int pending = net->get_pending_join_count();
  if (pending > 0)
    add_inactive(std::to_string(pending) + _(" Join Request(s) waiting for 4-digit PIN:"));
  add_textfield(_("Enter 4-Digit Code"), &m_pin_input, MNID_PIN_INPUT);
  add_entry(MNID_PIN_APPROVE, _("Approve & Connect Player"));

  add_hl();

  // 2. Teleport controls
  add_entry(MNID_TP_ALL_TO_HOST, _("Teleport ALL Players to Me (Host)"))
    .set_help(_("Instantly teleports all connected online players to your current position"));

  // Per-player TP & Kick entries
  auto peers = net->get_connected_peers();
  if (peers.empty())
  {
    add_inactive(_("No remote players connected yet."));
  }
  else
  {
    add_hl();
    add_inactive(_("Connected Online Players:"));
    for (const auto& peer : peers)
    {
      int pid = peer.player_id;
      std::string ptitle = "P" + std::to_string(pid + 1) + " (" + peer.nickname;
      if (peer.ping_ms > 0)
        ptitle += ", " + std::to_string(peer.ping_ms) + " ms";
      ptitle += ")";

      add_entry(_("TP ") + ptitle + _(" to Me"), [this, pid]() {
        if (NetworkManager::current())
        {
          if (!NetworkManager::current()->host_teleport_to_self(pid))
            Dialog::show_message(_("Start a level first to teleport players to your position."));
        }
        rebuild_menu();
      });

      add_entry(_("Kick ") + ptitle, [this, pid, ptitle]() {
        Dialog::show_confirmation(_("Kick ") + ptitle + _(" from the online session?"), [this, pid]() {
          if (NetworkManager::current())
            NetworkManager::current()->host_kick_player(pid);
          rebuild_menu();
        });
      });
    }
  }

  add_hl();

  // 3. Live Settings
  add_entry(MNID_OPEN_LEASH_SETTINGS, _("Change Leash Settings (Synced Live)..."));
  if (g_config)
  {
    add_toggle(MNID_CHECKPOINTS_TOGGLE, _("Allow Checkpoints Anywhere"), &g_config->multiplayer_custom_checkpoints);
  }
  add_entry(MNID_REFRESH, _("Refresh Player List"));

  add_hl();
  add_back(_("Back"));
}

void
HostAdminMenu::menu_action(MenuItem& item)
{
  NetworkManager* net = NetworkManager::current();
  if (!net || !net->is_host())
    return;

  switch (item.get_id())
  {
    case MNID_PIN_APPROVE:
    {
      std::string nick;
      if (net->approve_join_pin(m_pin_input, &nick))
      {
        m_pin_input.clear();
        Dialog::show_message(_("Player '") + nick + _("' approved & connected!"));
      }
      else
      {
        Dialog::show_message(_("Invalid 4-digit code or lobby full (max 4 players)."));
      }
      rebuild_menu();
      break;
    }

    case MNID_TP_ALL_TO_HOST:
      if (!net->host_teleport_to_self(-1))
        Dialog::show_message(_("Make sure you are inside a level and at least one other player is connected."));
      break;

    case MNID_OPEN_LEASH_SETTINGS:
      MenuManager::instance().push_menu(std::make_unique<LeashSettingsMenu>());
      break;

    case MNID_CHECKPOINTS_TOGGLE:
      if (g_config)
      {
        g_config->check_values();
        g_config->save();
      }
      net->broadcast_rules();
      break;

    case MNID_REFRESH:
      rebuild_menu();
      break;

    default:
      break;
  }
}

// ============================================================================
// LeashSettingsMenu (Expanded Physical Leash Configuration)
// ============================================================================

LeashSettingsMenu::LeashSettingsMenu() :
  m_length_preset_idx(closest_leash_preset(g_config ? g_config->multiplayer_leash_length : 320.0f))
{
  add_label(_("Leash Settings"));
  add_hl();

  if (!g_config)
  {
    add_back(_("Back"));
    return;
  }

  add_toggle(MNID_LEASH_ENABLE, _("Enable Physical Leash"), &g_config->multiplayer_leash_enabled)
    .set_help(_("Physically connects players together so they pull, anchor, and swing on each other"));

  std::vector<std::string> preset_labels = {
    _("Very Tight (128 px)"),
    _("Short (192 px)"),
    _("Medium-Short (256 px)"),
    _("Standard (320 px)"),
    _("Long (480 px)"),
    _("Extra Long (640 px)")
  };
  add_string_select(MNID_LEASH_PRESET, _("Length Preset"), &m_length_preset_idx, preset_labels)
    .set_help(_("Quickly pick a comfortable rope distance"));

  add_floatfield(_("Exact Max Length (px)"), &g_config->multiplayer_leash_length, MNID_LEASH_LENGTH, true)
    .set_help(_("Maximum distance (64 - 2048 px) before the leash pulls players together"));

  add_floatfield(_("Min Reel-In Distance (px)"), &g_config->multiplayer_leash_min_reel_length, MNID_LEASH_MIN_REEL, true)
    .set_help(_("Closest distance when holding the 'Reel In Leash' keybind (default: 48 px)"));

  add_floatfield(_("Rope Stiffness / Elasticity"), &g_config->multiplayer_leash_stiffness, MNID_LEASH_STIFFNESS, true)
    .set_help(_("Low (4-10) = stretchy bungee cord; Medium (16) = taut rope; High (30-60) = rigid steel chain"));

  add_floatfield(_("Reel-In Pull Strength"), &g_config->multiplayer_leash_reel_force, MNID_LEASH_REEL_FORCE, true)
    .set_help(_("Acceleration applied when holding the 'Reel In Leash' keybind (default: 1400)"));

  std::vector<std::string> topo_labels = {
    _("Chain (P1-P2-P3-P4)"),
    _("Star to Host (All -> P1)"),
    _("All-to-All Web")
  };
  add_string_select(MNID_LEASH_TOPOLOGY, _("Multi-Player Tether Mode"), &g_config->multiplayer_leash_topology, topo_labels)
    .set_help(_("How 3 or 4 online players are wired together by the leash"));

  std::vector<std::string> share_labels = {
    _("Grounded Player Anchors"),
    _("Equal 50/50 Pull"),
    _("Host / P1 Heavy Anchor")
  };
  add_string_select(MNID_LEASH_PULL_SHARING, _("Weight & Anchor Balance"), &g_config->multiplayer_leash_pull_sharing, share_labels)
    .set_help(_("Controls whether a player standing on solid ground acts as a sturdy anchor for falling teammates"));

  add_toggle(MNID_LEASH_RESCUE_HANG, _("Cliff Rescue Hang & Swing"), &g_config->multiplayer_leash_rescue_hang)
    .set_help(_("Allows an airborne player to dangle safely from a grounded teammate without dragging them off ledges"));

  add_toggle(MNID_LEASH_SNAP_TP, _("Emergency Teleport if Stuck Apart"), &g_config->multiplayer_leash_snap_teleport)
    .set_help(_("Automatically warps a trapped player back if separated by walls beyond the snap distance"));

  add_floatfield(_("Emergency Snap Distance (px)"), &g_config->multiplayer_leash_snap_distance, MNID_LEASH_SNAP_DIST, true)
    .set_help(_("Distance threshold (px) for Emergency Teleport when enabled (default: 900)"));

  std::vector<std::string> style_labels = {
    _("Classic Climbing Rope"),
    _("Heavy Iron Chain"),
    _("Glowing Energy Tether")
  };
  add_string_select(MNID_LEASH_STYLE, _("Visual Rope Style"), &g_config->multiplayer_leash_style, style_labels)
    .set_help(_("Visual appearance of the leash in-game"));

  add_hl();
  add_entry(MNID_RESET_DEFAULTS, _("Reset Leash Settings to Defaults"));
  add_submenu(_("Configure 'Reel In Leash' Keybind"), MenuStorage::KEYBOARD_MENU);
  add_hl();
  add_back(_("Back"));
}

void
LeashSettingsMenu::menu_action(MenuItem& item)
{
  if (!g_config)
    return;

  if (item.get_id() == MNID_LEASH_PRESET)
  {
    if (m_length_preset_idx >= 0 && m_length_preset_idx < static_cast<int>(LEASH_PRESETS.size()))
      g_config->multiplayer_leash_length = LEASH_PRESETS[static_cast<size_t>(m_length_preset_idx)];
  }
  else if (item.get_id() == MNID_RESET_DEFAULTS)
  {
    g_config->multiplayer_leash_length = 320.0f;
    g_config->multiplayer_leash_min_reel_length = 48.0f;
    g_config->multiplayer_leash_stiffness = 16.0f;
    g_config->multiplayer_leash_reel_force = 1400.0f;
    g_config->multiplayer_leash_topology = 0;
    g_config->multiplayer_leash_pull_sharing = 0;
    g_config->multiplayer_leash_rescue_hang = true;
    g_config->multiplayer_leash_snap_teleport = false;
    g_config->multiplayer_leash_snap_distance = 900.0f;
    g_config->multiplayer_leash_style = 0;
    m_length_preset_idx = closest_leash_preset(g_config->multiplayer_leash_length);
  }

  g_config->check_values();
  g_config->save();
  if (NetworkManager::current())
    NetworkManager::current()->broadcast_rules();

  if (item.get_id() == MNID_LEASH_PRESET || item.get_id() == MNID_RESET_DEFAULTS)
  {
    MenuManager::instance().set_menu(std::make_unique<LeashSettingsMenu>());
  }
}
