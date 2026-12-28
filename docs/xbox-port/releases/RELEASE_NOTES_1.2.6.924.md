## Gopher64 UWP 1.2.6.924 (x64)

First public release of the **Gopher64** Nintendo 64 emulator port for **Xbox Series X|S (Dev Mode)** and **Windows 10/11 (UWP)**, based on upstream [gopher64](https://github.com/gopher64/gopher64) `1.2.6`.

> **Independent fork:** This Xbox/UWP port is not affiliated with upstream Gopher64. Please report UWP/Xbox issues on [marcelofrau/gopher64](https://github.com/marcelofrau/gopher64), not upstream.

### Highlights

- **Gamepad-first Xbox UI:** Game library with region-matched cover art, game details, first-run welcome guide, in-game pause menu with cheats, savestates, RetroAchievements trophies/progress, and video/audio settings without leaving the game.
- **paraLLEl-RDP on Xbox via Mesa Dozen:** Hardware-accurate Vulkan RDP running over Direct3D 12 using our custom [mesa-uwp](https://github.com/marcelofrau/mesa-uwp) Dozen fork, with Sharp Bilinear (default), Bilinear, Nearest, and optional CRT scanout shaders.
- **x86_64 VR4300 + RSP Dynarec:** Dual-view RW/RX JIT verified on retail Xbox Series hardware with differential lockstep testing.
- **XAudio2 audio backend:** Clean low-latency audio with drift control and short-gap recovery.
- **Port-to-port Netplay (2–4 players):** Local network and short-code rooms with QR invitations, host approval, and rollback netplay (compatible between copies of this UWP port running the exact same version and ROM).

### Installation

Download `gopher64-uwp_1.2.6.924_x64.zip` and follow `INSTALL.md` inside the archive:

1. **Xbox Series (Dev Mode):** Open Xbox Device Portal (`https://<xbox-ip>:11443`) -> *My games & apps* -> **Add** -> select `gopher64-uwp_1.2.6.924_x64.msix` -> **Next** -> add `Dependencies\x64\Microsoft.VCLibs.x64.14.00.appx` -> **Start**.
2. **Important:** In Xbox Dev Home, highlight **Gopher64** -> press **View** -> *View details* -> set **App type: Game** (App mode restricts RAM and GPU resources).
3. **Windows 10/11 (PC):** Enable Developer Mode, extract the ZIP, and run `Install.ps1` with PowerShell (installs the signing certificate, VCLibs dependency, and app).

### Known Limitations & Untested Scenarios

The following scenarios have **not** yet been verified on Xbox hardware in this release and may need follow-up fixes:

- The redesigned Netplay pages and newly updated menu/netplay/player icons on Xbox (verified on PC; Xbox-to-PC Netplay was previously verified on an earlier UI layout).
- A complete end-to-end Netplay match using the new Netplay pages, Player 2 input from PC to Xbox, 3- or 4-player rooms, Xbox-to-Xbox sessions, cross-device LAN room discovery, and scanning the QR code invitation.
- GPU direct hidden-RDRAM savestate copy speedup measurement on Xbox (verified data-identical and faster on PC).
- Netplay requires **all players to run the exact same Gopher64 UWP release** and the exact same ROM file.

### Credits & Licenses

Licensed under **GPL-3.0**. Includes third-party components (Mesa Dozen, DirectXShaderCompiler/DXIL, SDL3-uwp, SDL3_ttf, Dear ImGui, paraLLEl-RDP/Granite, rcheevos). See `LICENSE` and `THIRD_PARTY_LICENSES.md` inside the release archive.
