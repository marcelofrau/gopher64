<p align="center">
  <img src="docs/assets/social-preview.jpg" alt="Gopher64 UWP — Nintendo 64 for Xbox Series X|S & Windows" width="800"/>
</p>

<h1 align="center">Gopher64 UWP</h1>

<p align="center">
  <strong>Nintendo 64 on Xbox Series X|S (Dev Mode) and Windows 10/11 — no RetroArch, gamepad-first.</strong>
</p>

<p align="center">
  <img alt="Platform" src="https://img.shields.io/badge/Platform-Xbox%20Series%20X%7CS%20%7C%20Windows-107C10?style=for-the-badge&logo=xbox">
  <a href="https://github.com/marcelofrau/gopher64/releases"><img alt="Release" src="https://img.shields.io/github/v/release/marcelofrau/gopher64?style=for-the-badge"></a>
  <a href="https://github.com/marcelofrau/gopher64/actions/workflows/uwp.yml"><img alt="UWP Build" src="https://img.shields.io/github/actions/workflow/status/marcelofrau/gopher64/uwp.yml?label=UWP%20Build&style=for-the-badge"></a>
  <img alt="Arch" src="https://img.shields.io/badge/Arch-x64%20only-lightgrey?style=for-the-badge">
  <img alt="License" src="https://img.shields.io/badge/License-GPL--3.0-blue?style=for-the-badge">
</p>

<p align="center">
  <a href="#trailer">Trailer</a> ·
  <a href="#features">Features</a> ·
  <a href="#screenshots">Screenshots</a> ·
  <a href="#installation">Installation</a> ·
  <a href="#controls">Controls</a> ·
  <a href="#netplay">Netplay</a> ·
  <a href="#storage--usb-drives">Storage &amp; USB</a> ·
  <a href="#building-from-source">Building</a> ·
  <a href="#credits--license">Credits &amp; License</a>
</p>

---

## About

**Gopher64 UWP** is a standalone Xbox Series X|S (Dev Mode) and Windows UWP port of the [Gopher64](https://github.com/gopher64/gopher64) Nintendo 64 emulator.

It pairs Gopher64's accurate N64 core and **paraLLEl-RDP** renderer with a custom gamepad-first console shell, an **x86_64 VR4300 + RSP dynamic recompiler**, a native **XAudio2** audio backend, **Mesa Dozen** (Vulkan over Direct3D 12), and built-in **port-to-port Netplay** — all packaged into a single `.msix`.

> **Independent fork:** This project maintains its own release cycle, console frontend, and Xbox-specific stack on top of upstream [gopher64/gopher64](https://github.com/gopher64/gopher64). It is not affiliated with upstream — please report Xbox/UWP issues [here](https://github.com/marcelofrau/gopher64/issues), not upstream.

---

## Features

- **Gamepad-First Console Shell:** Browse your N64 library with region-matched cover art, game metadata, a first-run welcome guide, and full controller navigation — no keyboard or mouse required.
- **In-Game Pause Menu:** Save/load across 10 slots, toggle per-game cheats, inspect RetroAchievements progress, and adjust video settings (upscaling, scaling filter, CRT shader, SSAA, integer scaling, widescreen, VSync, FPS counter) without leaving your game.
- **paraLLEl-RDP on Direct3D 12:** Hardware-accurate Vulkan RDP running on Xbox Series via our custom [mesa-uwp](https://github.com/marcelofrau/mesa-uwp) Dozen build, with **Sharp Bilinear** (default), **Bilinear**, **Nearest**, and optional **CRT** scanout shaders.
- **x86_64 VR4300 + RSP Dynarec:** Dual-view RW/RX JIT verified on retail Xbox Series consoles for high-speed emulation without breaking accuracy.
- **Native XAudio2 Audio:** Low-latency audio with drift control and short-gap recovery.
- **Rollback Netplay (2–4 Players):** Host or join rooms on your local network or over the internet with short room codes and scannable QR invitations.
- **RetroAchievements:** Sign in directly from the shell to track trophies and earn achievements (softcore & hardcore).
- **ROM Formats:** `.z64`, `.v64`, `.n64`, `.zip`, and `.7z`. Save and savestate files stay compatible with desktop Gopher64.

---

## Trailer

<p align="center">
  <a href="https://www.youtube.com/watch?v=n8LKogU7Wpc">
    <img src="https://img.youtube.com/vi/n8LKogU7Wpc/maxresdefault.jpg" alt="Watch the Gopher64 UWP Trailer on YouTube" width="720"/>
  </a>
  <br/>
  <a href="https://www.youtube.com/watch?v=n8LKogU7Wpc">
    <img alt="Watch Trailer on YouTube" src="https://img.shields.io/badge/Watch%20Trailer-YouTube-FF0000?style=for-the-badge&logo=youtube&logoColor=white"/>
  </a>
</p>

---

## Screenshots

| | |
|---|---|
| ![Game library](docs/assets/screenshots/library.png)<br>**Game Library** | ![Pause menu over a running game](docs/assets/screenshots/pause-menu.png)<br>**In-Game Pause Menu** |
| ![Game details](docs/assets/screenshots/game-details.png)<br>**Game Details &amp; Covers** | ![Video settings](docs/assets/screenshots/settings.png)<br>**Video &amp; App Settings** |

<details>
  <summary>More screenshots (Cheats, RetroAchievements, Welcome Guide &amp; Netplay)</summary>

| | |
|---|---|
| ![Cheats in the pause menu](docs/assets/screenshots/pause-cheats.png)<br>**Per-Game Cheats** | ![Achievements in the pause menu](docs/assets/screenshots/pause-achievements.png)<br>**In-Game RetroAchievements** |
| ![Trophies of a game](docs/assets/screenshots/trophies.png)<br>**Game Trophies** | ![Welcome guide](docs/assets/screenshots/welcome.png)<br>**First-Run Welcome Guide** |

### Netplay Rooms (2–4 Players)

| | |
|---|---|
| ![Netplay start page](docs/assets/screenshots/netplay.png)<br>**Create or Join a Room** | ![Creating a room](docs/assets/screenshots/netplay-create.png)<br>**Pick Game &amp; Privacy** |
| ![Joining a room](docs/assets/screenshots/netplay-join.png)<br>**LAN Discovery or Room Code** | ![Looking for a room](docs/assets/screenshots/netplay-searching.png)<br>**Searching for Room** |
| ![Waiting for the host](docs/assets/screenshots/netplay-waiting.png)<br>**Waiting for Host Approval** | ![A player asks to join](docs/assets/screenshots/netplay-request.png)<br>**Host Accept / Decline** |
| ![Room ready to start](docs/assets/screenshots/netplay-room.png)<br>**Room Ready + QR Invite** | ![Room closed](docs/assets/screenshots/netplay-closed.png)<br>**Room Closed** |

*Rendered by the UI preview tests with placeholder games.*

</details>

---

## Installation

Download the latest **`gopher64-uwp_<version>_x64.zip`** from [**Releases**](https://github.com/marcelofrau/gopher64/releases).

### Xbox Series X|S (Dev Mode)

1. Extract `gopher64-uwp_<version>_x64.zip` on your PC.
2. Open the **Xbox Device Portal** in a browser: `https://<xbox-ip>:11443` (enable *Remote Access* in Xbox Dev Home).
3. Go to **Home** → **My games &amp; apps** → **Add** → choose `gopher64-uwp_<version>_x64.msix` → **Next**.
4. Under dependencies, add `Dependencies\x64\Microsoft.VCLibs.x64.14.00.appx` → click **Start**.
5. **Required:** On the Xbox in **Dev Home**, highlight **Gopher64** → press the **View** button → **View details** → set **App type: Game**.
   > Leaving the app in *App* mode severely limits available RAM and GPU resources on Xbox.
6. Launch **Gopher64** and follow the welcome guide to select your ROM folder.

### Windows 10/11 (PC)

1. Enable **Developer Mode** (*Settings* → *System* → *For developers*).
2. Extract `gopher64-uwp_<version>_x64.zip` to a folder.
3. Right-click **`Install.ps1`** → **Run with PowerShell**. It installs the signing certificate (prompts for elevation), `Microsoft.VCLibs`, and **Gopher64**.
4. Launch **Gopher64** from the Start menu.

---

## Controls

### Shell &amp; Menus

| Input | Action |
|---|---|
| **Left Stick / D-Pad** | Navigate library, menus, and settings |
| **A** | Select / Launch game |
| **B** | Back / Cancel / Parent folder |
| **X** *(Folder Browser)* | Add the current folder to the library and close the browser |
| **Right Stick** | Scroll long game descriptions |

### In-Game

Standard Xbox controllers are automatically mapped to the N64 controller layout.

| Input | Action |
|---|---|
| **Tap View (Back)** | Open the in-game **Pause Menu** (savestates, cheats, RetroAchievements, video settings, exit) |
| **Double-tap View** *(Hardcore RA)* | Leave the game (pausing is disabled in RetroAchievements Hardcore mode) |
| **Hold View + Hotkey** | Trigger quick save/load state combos without opening the pause menu |

---

## Netplay

Gopher64 UWP includes built-in **2–4 player rollback Netplay** designed for couch play between Xbox consoles and Windows UWP installs:

- **LAN &amp; Internet:** Discover rooms automatically on your local network or share a short room code / QR invitation to play over the internet.
- **Host Controls:** The host chooses the game and accepts or declines incoming join requests; the host's cheats and settings are shared across all players.
- **Version &amp; ROM Match:** Every player must run the **exact same Gopher64 UWP release** and the **exact same ROM file**. Netplay rooms are port-to-port (between copies of this UWP port).

---

## Storage &amp; USB Drives

- **External NTFS USB Drive (Recommended for ROMs):** On a Windows PC, grant UWP apps permission on your USB drive from an **Administrator PowerShell** window before connecting it to the Xbox:
  ```powershell
  icacls E:\ /grant "*S-1-15-2-1:(OI)(CI)F" /T
  ```
  *(Replace `E:` with your USB drive letter.)*
- **App Data (`LocalState`):** Config (`config.json`), saves, savestates, cover cache, and logs are stored in the app's `LocalState` folder — accessible through the Xbox Device Portal File Explorer under `LocalAppData\<PackageFamilyName>\LocalState\`.
- **Logs (for bug reports):**
  - `LocalState\gopher64-host.log`
  - `LocalState\gopher64-mesa.log`

---

## Building from Source

Requires Windows 10/11 (x64), Visual Studio 2022 or 2026 with UWP C++ tools, CMake, LLVM (`clang-cl`), and Rust (`rustup`, pinned by [rust-toolchain.toml](rust-toolchain.toml) with the `rust-src` component).

```powershell
git clone --recursive https://github.com/marcelofrau/gopher64.git
cd gopher64
rustup component add rust-src

# 1. Build SDL3-uwp + SDL3_ttf for WindowsStore (once)
pwsh scripts/uwp/build-deps.ps1 -Config Release

# 2. Fetch pinned Mesa Dozen (vulkan_dzn.dll + dxil.dll)
pwsh scripts/uwp/fetch-dozen.ps1

# 3. Build the Release x64 MSIX and run the UWP import audit
pwsh scripts/uwp/build-host.ps1 -Configuration Release -SkipDependencies -NoBump

# 4. Assemble the distributable ZIP under out/dist/
pwsh scripts/uwp/package.ps1 -Configuration Release
```

You can also open `Gopher64UWP.slnx` directly in Visual Studio to build and debug locally. For architecture notes, release workflow, and technical docs, see [docs/xbox-port/README.md](docs/xbox-port/README.md) and [docs/xbox-port/RELEASE.md](docs/xbox-port/RELEASE.md).

---

## Credits &amp; License

Gopher64 UWP is licensed under the **GNU General Public License v3.0 (GPL-3.0)** — see [LICENSE](LICENSE) and [docs/xbox-port/THIRD_PARTY_LICENSES.md](docs/xbox-port/THIRD_PARTY_LICENSES.md).

Built on the shoulders of:
- **[Gopher64](https://github.com/gopher64/gopher64)** — upstream N64 emulator core
- **[paraLLEl-RDP / Granite](https://github.com/Themaister/parallel-rdp-standalone)** — Vulkan RDP renderer
- **[Mesa Dozen](https://github.com/marcelofrau/mesa-uwp)** (fork of [SternXD/mesa-uwp](https://github.com/SternXD/mesa-uwp)) &amp; **[DirectXShaderCompiler](https://github.com/microsoft/DirectXShaderCompiler)** — Vulkan-on-D3D12 for Xbox UWP
- **[SDL3-uwp](https://github.com/SternXD/SDL3-uwp)** &amp; **[SDL_ttf](https://github.com/libsdl-org/SDL_ttf)** — UWP windowing, input, and text
- **[Dear ImGui](https://github.com/ocornut/imgui)** — console shell UI
- **[rcheevos](https://github.com/RetroAchievements/rcheevos)** — RetroAchievements integration
