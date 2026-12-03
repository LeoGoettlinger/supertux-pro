<div align="center">

<img src="data/images/engine/menu/logo.png" alt="SuperTux Pro Logo" width="420" />

# SuperTux Pro — Couch & Online Co-Op Edition

**The classic open-source 2D jump'n'run platformer — supercharged with Zero-Setup Online 4-Player Co-Op, Local 2-Player Couch Co-Op, Physical Co-Op Rope ("Leash") Physics, Custom Checkpoints Anywhere & Pre-Bundled Multi-Platform Installers.**

[![Build Downloadable Packages](https://github.com/LeoGoettlinger/supertux-pro/actions/workflows/build-packages.yml/badge.svg?branch=master)](https://github.com/LeoGoettlinger/supertux-pro/actions/workflows/build-packages.yml)
[![License: GPL v3+](https://img.shields.io/badge/License-GPL%20v3%2B-blue.svg)](LICENSE.txt)
[![Local Co-Op](https://img.shields.io/badge/Local%20Co--Op-Max%202%20Players-2ea44f)](#1-local-couch-co-op-max-2-players)
[![Online Co-Op](https://img.shields.io/badge/Online%20Co--Op-Up%20to%204%20Players-0969da)](#2-zero-setup-online-multiplayer-up-to-4-players)
[![Tunnel](https://img.shields.io/badge/NAT%20Traversal-Cloudflare%20Quick%20Tunnel-f38020)](#how-online-hosting--4-digit-pin-approval-works)

[**Download Packages**](#-ready-to-play-downloads-no-setup-needed) •
[**Online Multiplayer Guide**](#2-zero-setup-online-multiplayer-up-to-4-players) •
[**Physical Leash & Checkpoints**](#-physical-leash-system--custom-checkpoints) •
[**Controls**](#-controls--keybindings) •
[**Build from Source**](#-building-from-source)

![SuperTux Preview](https://www.supertux.org/images/0_7_0/github_preview.png)

</div>

---

## What Makes **SuperTux Pro** Special?

**SuperTux Pro** builds on SuperTux 0.7 and turns it into a seamless **Couch + Online Co-Op platformer** that works across **Windows, macOS (Apple Silicon & Intel), and Linux** right out of the box — **no router port-forwarding, no VPNs, no accounts, and no terminal commands required.**

| Feature | Classic SuperTux | **SuperTux Pro** |
| :--- | :---: | :---: |
| **Local Couch Co-Op** | Basic local players | Dedicated **Local Multiplayer (strictly 2 Players)** for clean screen & camera focus |
| **Online Co-Op over the Internet** | None | **Up to 4 Players** (Host + 3 Friends) worldwide |
| **Router / Firewall / NAT Setup** | — | **Zero Setup** — built-in Cloudflare Quick Tunnel (`trycloudflare.com`) + pure C++ `libcurl` client |
| **Join Security** | — | **Short Tunnel Code + 4-Digit Host Approval PIN (`0000`–`9999`)** |
| **Networking Engine** | — | Persistent **HTTP/2 & Keep-Alive TLS**, `TCP_NODELAY`, **~60 Hz** snapshots, Dead-Reckoning smoothing & Live Ping (`ms`) |
| **Co-Op Rope ("Leash")** | None | **Rigid Physical Rope Constraint** (Cliff Rescue Hang, Reel-In, Chain/Star/Web topologies, 3 visual styles) |
| **Custom Checkpoints** | Map-only | Optional **Custom Checkpoints Anywhere** (place/teleport synced across all players) |
| **Host Admin Tools** | — | In-game **Approve PINs, Teleport All / Individual Players to Host, Kick & Live Rule Sync** |

---

## Ready-to-Play Downloads (No Setup Needed)

Every downloadable installer/bundle in **[GitHub Actions → Build Downloadable Packages](https://github.com/LeoGoettlinger/supertux-pro/actions/workflows/build-packages.yml)** (and **[GitHub Releases](https://github.com/LeoGoettlinger/supertux-pro/releases)**) comes **100% self-contained** — including `cloudflared` pre-bundled inside the app so anyone can immediately host or join online games:

| Operating System | Architecture | Available Package Formats |
| :--- | :--- | :--- |
| **Windows 10 / 11** | `x64` | `.exe` (NSIS Setup Installer) & `.msi` (Windows Installer) |
| **macOS** | `arm64` (Apple Silicon M1–M4) | `.dmg` (`SuperTux.app` Drag-and-Drop Bundle, ad-hoc signed) |
| **macOS** | `x86_64` (Intel) | `.dmg` (`SuperTux.app` Drag-and-Drop Bundle, ad-hoc signed) |
| **Linux** | `x86_64` | `.AppImage` (Portable), `.deb` (Ubuntu/Debian), `.flatpak` (Sandboxed Bundle) |

> **macOS Gatekeeper Tip:** Because community builds are ad-hoc signed rather than notarized with a paid Apple Developer ID, right-click (or `Ctrl` + click) `SuperTux.app` and choose **Open** on first launch, or run `xattr -cr /Applications/SuperTux.app`.

---

## Multiplayer Modes

SuperTux Pro cleanly separates **Local** and **Online** play under **Main Menu → Multiplayer** (and from the in-game **Pause Menu**):

### 1. Local Couch Co-Op (Max 2 Players)
* Designed specifically for **2 players on one device** (Keyboard + Keyboard, Keyboard + Gamepad, or 2 Gamepads).
* Capped at **2 local players** so camera framing, HUD, and platforming stay crisp and readable.

### 2. Zero-Setup Online Multiplayer (Up to 4 Players)
Play full Worldmaps and Levels together with **up to 4 players online** (1 Host + up to 3 joining friends).

#### How Online Hosting & 4-Digit PIN Approval Works

```mermaid
sequenceDiagram
    autonumber
    participant H as Host (Player 1)
    participant CF as Cloudflare Quick Tunnel
    participant J as Friend / Joiner (P2–P4)

    H->>CF: Click "Host Online Session" (spawns bundled cloudflared)
    CF-->>H: Assigns short code <slug> (https://<slug>.trycloudflare.com)
    H->>J: Shares short <slug> (1-Click Copy to Clipboard)
    J->>CF: Clicks "Paste Code from Clipboard & Connect"
    CF->>H: Persistent HTTPS Keep-Alive Poll (~60 Hz, TCP_NODELAY)
    H-->>J: Displays matching 4-Digit Approval PIN (e.g. 4829) + Sound Cue
    H->>H: Clicks "Approve P2 [PIN: 4829]" in Host Admin Menu
    H-->>J: Syncs Worldmap / Level, Nicknames, Leash & Checkpoints!
```

1. **Host starts a room:**
   * Open **Multiplayer → Online Multiplayer (Max 4 Players) → Host Online Session**.
   * SuperTux automatically starts its bundled `cloudflared` tunnel in the background and displays a short **Tunnel Code** (e.g. `happy-penguin-snow-fox`) — click **Copy Tunnel Code** to copy it.
2. **Friends join with 1 click:**
   * Friends open **Online Multiplayer**, set their **Nickname**, and click **Paste Code from Clipboard & Connect** (pasting either the short code or the full `https://...trycloudflare.com` link works).
   * Friends don't even need `cloudflared` — joining uses SuperTux's native C++ `libcurl` HTTPS client with persistent Keep-Alive connections.
3. **4-Digit PIN Verification:**
   * As soon as a friend connects, they see a **4-digit numeric PIN** (e.g. `7314`) on screen.
   * The Host hears a coin chime and sees the request appear live in the menu (`Approve Max [PIN: 7314]`). One click approves them into the session!
4. **Host Admin Menu (anytime via Pause Menu → Host Administration):**
   * **Approve** incoming 4-digit PIN requests live without leaving the level.
   * View every player's **Nickname** and live **RTT Ping (`ms`)**.
   * **Teleport ALL Players to Host** or **Teleport individual players (`P2` / `P3` / `P4`)** to your position if someone gets stuck.
   * **Kick** any remote player (`P2`–`P4`) and free their slot immediately.

---

## Physical Leash System & Custom Checkpoints

### Physical Co-Op Leash (Rope Constraint)
Instead of harsh screen-edge deaths or floaty rubberbanding, SuperTux Pro features a **true rigid position + velocity rope solver**:

* **Zero Bouncy Oscillation:** Players move completely freely inside the rope radius. Once taut, outward velocity is cleanly cancelled along the rope normal so nobody bounces endlessly.
* **Cliff Rescue Hang:** If a teammate slips off an edge, grounded players act as a physical anchor while the falling player hangs safely on the taut rope — climb back up or get reeled in!
* **Active Reel-In (`R`):** Hold the **Reel Leash** key/button to actively pull your tethered teammates toward you.
* **Fully Configurable (Live-Synced by Host):**
  * **Leash Length:** `128 px` up to `800 px` (default `288 px`)
  * **Rope Feel / Stiffness:** Soft (`40%`) to Rigid (`100%`)
  * **Topology Modes:**
    * *Chain (`P1–P2–P3–P4`)* — classic climbing party chain
    * *Star (`Host → All`)* — everyone tethered directly to Player 1
    * *All-Pairs Web* — full squad formation
  * **Pull-Sharing Modes:** *Grounded Anchors* (standing players hold firm), *Equal 50/50 Tug-of-War*, or *Host Priority Anchor*
  * **Visual Styles:** *Classic Rope* (with natural catenary sag), *Metallic Chain Links*, or *Glowing Energy Beam*
  * **Emergency Snap-Teleport:** Optional auto-regroup if players get separated across walls beyond a safety distance.

### Custom Checkpoints Anywhere
Enable **Custom Checkpoints Anywhere** in the Multiplayer / Leash menu for tricky co-op platforming sections:
* **Place Shared Checkpoint:** Press **`Down + C`** (or tap **`C`** when none is placed yet) to drop a glowing flag marker for the whole team.
* **Instant Recall:** Tap **`C`** at any time to warp back to your team's active custom checkpoint.
* Automatically synchronized across all connected online players!

---

## Controls & Keybindings

All controls for Keyboard and Gamepads/Joysticks can be customized under **Options → Controls**.

| Action | Default Keyboard (Player 1) | Description |
| :--- | :--- | :--- |
| **Move Left / Right** | `Left` / `Right` Arrow | Run across the level |
| **Jump** | `Space` | Jump (hold longer for higher jump) |
| **Duck / Crouch** | `Down` Arrow | Duck, slide, or combine with `C` |
| **Action (Run / Grab / Shoot)** | `Left Ctrl` | Pick up objects, use Fire/Ice power-ups |
| **Item Pocket** | `Left Shift` | Swap/drop stored backup power-up |
| **Reel In Leash** | `R` | Pull tethered co-op teammates toward you |
| **Custom Checkpoint** | `C` *(Recall)* / `Down + C` *(Place New)* | Place or warp to a shared team checkpoint |
| **Pause / Host Admin Menu** | `Escape` or `P` | Open in-game menu, Leash settings & Host Admin |

---

## Story: Penny Gets Captured!

Tux and Penny were out having a nice picnic on the ice fields of Antarctica. Suddenly, a creature jumped from behind an ice bush, there was a flash, and Tux fell asleep!

When Tux wakes up, he finds that Penny is missing. Where she lay before now lies a letter:

> *"Tux, my arch enemy! I have captured your beautiful Penny and have taken her to my fortress. The path to my fortress is littered with my minions. Give up on the thought of trying to reclaim her, you haven't got a chance!*
> *— Nolok"*

Tux looks and sees Nolok's fortress in the distance. Determined to save his beloved Penny — now with up to three friends at his side — he begins his journey!

---

## Building from Source

SuperTux Pro uses **CMake (3.15+)**, a **C++17** compiler (`GCC`, `Clang`, or `MSVC`), **SDL3** (`SDL3`, `SDL3_image`, `SDL3_ttf`), **OpenAL**, **libvorbis/ogg**, **PhysFS**, **GLM**, **fmt**, **Freetype/Raqm**, and **libcurl** (for Online Multiplayer).

```bash
# 1. Clone with submodules
git clone --recursive https://github.com/LeoGoettlinger/supertux-pro.git
cd supertux-pro

# 2. Configure (AUTO_FETCH_CLOUDFLARED=ON automatically downloads & bundles cloudflared for your OS/CPU)
cmake -B build \
  -DCMAKE_BUILD_TYPE=Release \
  -DENABLE_NETWORKING=ON \
  -DAUTO_FETCH_CLOUDFLARED=ON \
  -DBUILD_TESTING=ON

# 3. Compile
cmake --build build --config Release --parallel

# 4. Run unit & tunnel integration tests
ctest --test-dir build --output-on-failure
```

For detailed platform-specific dependency instructions, see [`INSTALL.md`](INSTALL.md).

---

## Project Architecture Highlights

* `src/network/cloudflare_tunnel.{hpp,cpp}` — Cross-platform `cloudflared` process manager (POSIX pipes / Win32 `CreateProcessA` without console window), concurrent Keep-Alive local HTTP/1.1 server (`TCP_NODELAY`), 4-digit PIN approval session state machine, and persistent `libcurl` HTTPS client (`~60 Hz` adaptive polling + EMA RTT ping).
* `src/network/network_manager.{hpp,cpp}` — Authoritative 4-player online snapshot & reliable event sync (level/worldmap transitions, nicknames, checkpoints, teleports, leash rules) + velocity dead-reckoning interpolation.
* `src/supertux/menu/p2p_menu.{hpp,cpp}` — Live auto-refreshing **Online Multiplayer**, **Host Administration**, and **Leash & Co-Op Settings** menus with 1-click clipboard paste/copy.
* `src/supertux/sector.cpp` & `src/object/player.{hpp,cpp}` — Multi-topology physical rope constraint solver, cliff rescue hang, active reel-in, and custom checkpoint placement/recall.
* `.github/workflows/build-packages.yml` & `mk/cmake/SuperTux/BuildInstall.cmake` — Automated multi-OS packaging for `.exe`, `.msi`, `.dmg` (`arm64` & `x86_64`), `.AppImage`, `.deb`, and `.flatpak` with `cloudflared` bundled.

---

## License & Credits

* **Code:** Licensed under the **[GNU General Public License v3.0 or later](LICENSE.txt)** (`GPL-3.0-or-later`).
* **Game Assets (`data/`):** Licensed under **CC-BY-SA** / GPL as detailed in `LICENSE.txt` and [`data/credits.stxt`](data/credits.stxt).
* Built upon the awesome work of the **[SuperTux Team & Contributors](https://www.supertux.org/)**.
