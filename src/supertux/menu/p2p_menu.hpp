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

#include "gui/menu.hpp"

/** Online Multiplayer Menu (max 4 players via Cloudflare Try-Tunnel `trycloudflare.com`
    + 4-digit PIN Host approval), Host Management Submenu, and Extensive Leash Settings Submenu. */
class P2PMenu final : public Menu
{
public:
  P2PMenu();
  ~P2PMenu() override;

  void menu_action(MenuItem& item) override;
  void process_action(const MenuAction& action) override;
  void refresh() override;

private:
  void rebuild_menu();

private:
  enum MenuIDs {
    MNID_HOST_START = 1,
    MNID_COPY_SLUG,
    MNID_APPROVE_PIN_INPUT,
    MNID_APPROVE_PIN_SUBMIT,
    MNID_OPEN_HOST_ADMIN,
    MNID_OPEN_LEASH_SETTINGS,
    MNID_JOIN_SLUG_INPUT,
    MNID_PASTE_AND_CONNECT,
    MNID_JOIN_CONNECT,
    MNID_REFRESH_STATUS,
    MNID_DISCONNECT,
    MNID_CUSTOM_CHECKPOINTS_TOGGLE,
    MNID_NICKNAME
  };

  std::string m_join_slug_input;
  std::string m_host_pin_input;
  uint32_t m_seen_ui_revision;

private:
  P2PMenu(const P2PMenu&) = delete;
  P2PMenu& operator=(const P2PMenu&) = delete;
};

/** Host Administration / Management Menu:
    - Approve 4-digit PIN join requests
    - Teleport (TP) all players or individual players to the Host
    - Open live-synced Leash & Checkpoint settings
    - Kick connected players */
class HostAdminMenu final : public Menu
{
public:
  HostAdminMenu();
  ~HostAdminMenu() override = default;

  void menu_action(MenuItem& item) override;
  void process_action(const MenuAction& action) override;
  void refresh() override;

private:
  void rebuild_menu();

private:
  enum MenuIDs {
    MNID_PIN_INPUT = 1,
    MNID_PIN_APPROVE,
    MNID_TP_ALL_TO_HOST,
    MNID_OPEN_LEASH_SETTINGS,
    MNID_CHECKPOINTS_TOGGLE,
    MNID_REFRESH
  };

  std::string m_pin_input;
  uint32_t m_seen_ui_revision;

private:
  HostAdminMenu(const HostAdminMenu&) = delete;
  HostAdminMenu& operator=(const HostAdminMenu&) = delete;
};

/** Expanded Physical Leash Settings Menu (usable in both Local 2P and Online 4P). */
class LeashSettingsMenu final : public Menu
{
public:
  LeashSettingsMenu();
  ~LeashSettingsMenu() override = default;

  void menu_action(MenuItem& item) override;

private:
  enum MenuIDs {
    MNID_LEASH_ENABLE = 1,
    MNID_LEASH_PRESET,
    MNID_LEASH_LENGTH,
    MNID_LEASH_MIN_REEL,
    MNID_LEASH_STIFFNESS,
    MNID_LEASH_REEL_FORCE,
    MNID_LEASH_TOPOLOGY,
    MNID_LEASH_PULL_SHARING,
    MNID_LEASH_RESCUE_HANG,
    MNID_LEASH_SNAP_TP,
    MNID_LEASH_SNAP_DIST,
    MNID_LEASH_STYLE,
    MNID_RESET_DEFAULTS
  };

  int m_length_preset_idx;

private:
  LeashSettingsMenu(const LeashSettingsMenu&) = delete;
  LeashSettingsMenu& operator=(const LeashSettingsMenu&) = delete;
};
