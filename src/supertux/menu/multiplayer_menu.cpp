//  SuperTux
//  Copyright (C) 2021 A. Semphris <semphris@protonmail.com>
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

#include "supertux/menu/multiplayer_menu.hpp"

#include "control/input_manager.hpp"
#include "gui/item_action.hpp"
#include "gui/item_floatfield.hpp"
#include "gui/item_goto.hpp"
#include "gui/item_inactive.hpp"
#include "gui/item_toggle.hpp"
#include "gui/menu_manager.hpp"
#include "network/network_manager.hpp"
#include "supertux/gameconfig.hpp"
#include "supertux/globals.hpp"
#include "supertux/menu/menu_storage.hpp"
#include "supertux/menu/p2p_menu.hpp"
#include "util/gettext.hpp"

MultiplayerMenu::MultiplayerMenu()
{
  add_label(_("Local Multiplayer (Max 2 Players)"));
  add_hl();

  if (NetworkManager::current() && NetworkManager::current()->is_active())
  {
    add_inactive(_("Online Session Active — Disconnect in Online Menu for Local 2P"));
  }
  else
  {
    int cur_local = InputManager::current() ? InputManager::current()->get_num_users() : 1;
    add_inactive(_("Active Local Players: ") + std::to_string(cur_local) + " / 2");
    add_submenu(_("Manage Local Players (1 - 2 Players)"), MenuStorage::MULTIPLAYER_PLAYERS_MENU)
      .set_help(_("Add or configure Player 1 & Player 2 on this device (Keyboard / Controller)"));
  }

  add_hl();

  add_entry(10, std::string(_("Leash Settings... ")) + (g_config->multiplayer_leash_enabled ? _("[ON]") : _("[OFF]")))
    .set_help(_("Configure physical Leash tether: length, stiffness, reel-in force, anchor mode, rescue hang & style"));

  add_toggle(3, _("Checkpoints Anywhere"), &g_config->multiplayer_custom_checkpoints)
    .set_help(_("Place custom checkpoints anywhere via Hotkey (C) or the Pause Menu"));

  add_hl();

  add_toggle(-1, _("Auto-manage Local Players"), &g_config->multiplayer_auto_manage_players)
    .set_help(_("Automatically add/remove local Player 2 when a controller is plugged or unplugged"));

  add_toggle(-2, _("Allow Multibind"), &g_config->multiplayer_multibind)
    .set_help(_("Allow binding multiple joysticks to a single player"));

  add_hl();

  add_submenu(_("Switch to Online Multiplayer (Max 4 Players)"), MenuStorage::P2P_MENU)
    .set_help(_("Host or join up to 4 players online via Cloudflare Try-Tunnel + 4-Digit Code"));

  add_hl();
  add_back(_("Back"));
}

void
MultiplayerMenu::menu_action(MenuItem& item)
{
  if (item.get_id() == 10)
  {
    MenuManager::instance().push_menu(std::make_unique<LeashSettingsMenu>());
    return;
  }

  if (item.get_id() >= 1 && item.get_id() <= 3)
  {
    g_config->check_values();
    g_config->save();
    if (NetworkManager::current())
      NetworkManager::current()->broadcast_rules();
  }
}
