# Gopher64 UWP 1.2.6.925 (x64)

First public release of the **Gopher64** Nintendo 64 emulator port for **Xbox Series X|S (Dev Mode)** and **Windows 10/11 (UWP)**, based on upstream [gopher64](https://github.com/gopher64/gopher64) `1.2.6`.

> **Independent Xbox/UWP fork:** This port is not affiliated with upstream Gopher64. Please report Xbox/UWP issues on [marcelofrau/gopher64](https://github.com/marcelofrau/gopher64/issues) — do not report port issues upstream.

<p align="center">
  <a href="https://www.youtube.com/watch?v=n8LKogU7Wpc">
    <img src="https://img.youtube.com/vi/n8LKogU7Wpc/maxresdefault.jpg" alt="Watch the Gopher64 UWP Trailer on YouTube" width="720"/>
  </a>
  <br/>
  <a href="https://www.youtube.com/watch?v=n8LKogU7Wpc">
    <img alt="Watch Trailer on YouTube" src="https://img.shields.io/badge/Watch%20Trailer-YouTube-FF0000?style=for-the-badge&logo=youtube&logoColor=white"/>
  </a>
</p>

| | |
|---|---|
| ![Game Library](https://raw.githubusercontent.com/marcelofrau/gopher64/uwp-v1.2.6.925/docs/assets/screenshots/library.png)<br>**Game Library** | ![Pause Menu](https://raw.githubusercontent.com/marcelofrau/gopher64/uwp-v1.2.6.925/docs/assets/screenshots/pause-menu.png)<br>**In-Game Pause Menu** |
| ![Game Details](https://raw.githubusercontent.com/marcelofrau/gopher64/uwp-v1.2.6.925/docs/assets/screenshots/game-details.png)<br>**Game Details & Covers** | ![Netplay Rooms](https://raw.githubusercontent.com/marcelofrau/gopher64/uwp-v1.2.6.925/docs/assets/screenshots/netplay-room.png)<br>**Netplay Rooms (2–4 Players)** |

---

## Highlights

- **Gamepad-First Console Shell:** Game library with region-matched box art, game details, first-run welcome guide, and an in-game pause menu (tap **View**) for savestates, cheats, RetroAchievements progress, and video/audio settings without leaving the game.
- **Fast Folder Browser for Library Setup:** Entering a folder automatically scrolls to the top and highlights **Add this folder to the library**, ascending remembers the previous subfolder's position, and pressing **X** anywhere inside a folder adds it to the library and closes the browser immediately.
- **paraLLEl-RDP on Xbox via Mesa Dozen:** Hardware-accurate Vulkan RDP running on Direct3D 12 via our custom [mesa-uwp](https://github.com/marcelofrau/mesa-uwp) Dozen build, with **Sharp Bilinear** (default), **Bilinear**, **Nearest**, and optional **CRT** scanout shaders.
- **x86_64 VR4300 + RSP Dynarec:** Dual-view RW/RX JIT verified on retail Xbox Series hardware with multi-game differential lockstep testing.
- **XAudio2 Audio Backend:** Low-latency Xbox/UWP audio with drift control and short-gap recovery.
- **Port-to-Port Rollback Netplay (2–4 Players):** Local network discovery and short-code rooms with QR invitations and host approval (compatible between copies of this UWP port running the exact same release and ROM).
- **RetroAchievements:** Login, trophy list, and in-game achievement progress directly from the shell and pause menu.

---

## Installation

Download **`gopher64-uwp_1.2.6.925_x64.zip`** below and follow `INSTALL.md` inside the archive.

### Xbox Series X|S (Dev Mode)

1. Open the Xbox Device Portal in a browser: `https://<xbox-ip>:11443` (enable *Remote Access* in Dev Home).
2. Go to **Home** -> **My games & apps** -> **Add** -> select `gopher64-uwp_1.2.6.925_x64.msix` -> **Next**.
3. Under dependencies, add `Dependencies\x64\Microsoft.VCLibs.x64.14.00.appx` -> click **Start**.
4. **Required:** In Dev Home, highlight **Gopher64** -> press **View** -> **View details** -> set **App type: Game**.
   *(The default `App` mode severely limits RAM and GPU resources.)*
5. Launch **Gopher64** and follow the first-run guide to choose your ROM folder (press **X** inside any folder to add it directly).
   - For external NTFS USB drives, grant UWP permissions from an Administrator PowerShell prompt on PC:
     ```powershell
     icacls E:\ /grant "*S-1-15-2-1:(OI)(CI)F" /T
     ```
     *(Replace `E:` with your USB drive letter.)*

### Windows 10/11 (PC)

1. Enable **Developer Mode** (*Settings* -> *System* -> *For developers*).
2. Extract `gopher64-uwp_1.2.6.925_x64.zip` to a folder.
3. Right-click **`Install.ps1`** -> **Run with PowerShell** (installs the signing certificate, `Microsoft.VCLibs`, and the app).
4. Launch **Gopher64** from the Start menu.

---

## Known Limitations & Untested Scenarios

The following scenarios have **not** yet been verified end-to-end on Xbox hardware in this release:

- The redesigned Netplay pages and newly updated menu/netplay/player icons on Xbox (verified on PC; Xbox-to-PC Netplay was previously verified with 0 desyncs on an earlier UI layout).
- A complete Netplay session using the new UI, Player 2 input from PC to Xbox, 3- or 4-player rooms, Xbox-to-Xbox sessions, cross-device LAN room listing, and scanning the QR code invitation.
- GPU direct hidden-RDRAM savestate copy speedup measurement on Xbox (verified faster and data-identical on PC).
- Netplay requires **every player to run the exact same Gopher64 UWP release** and the exact same ROM file.

---

## Package Contents & Licenses

- `gopher64-uwp_1.2.6.925_x64.msix` + `.cer` (package identity `Gopher64.UWP`)
- `Dependencies\x64\Microsoft.VCLibs.x64.14.00.appx`
- `Install.ps1`, `Add-AppDevPackage.ps1`, `INSTALL.md`
- `LICENSE` (GPL-3.0) and `THIRD_PARTY_LICENSES.md` (Mesa Dozen, DirectXShaderCompiler/DXIL, SDL3-uwp, SDL3_ttf, Dear ImGui, paraLLEl-RDP/Granite, rcheevos)
- `gopher64-uwp_1.2.6.925_x64_symbols.zip` (optional debug symbols for crash analysis)
