# gopher64
Gopher64 is a cross-platform N64 emulator. Some notable features:
* Rollback netplay
* Homebrew support
* Upscaling
* CRT shader
* Emulate CPU overclocking
* Cheats
* Savestates
* RetroAchievements

## xbox / uwp port (this fork)

This fork adds an experimental port for Xbox Series consoles in Dev Mode, with an interface made for the gamepad. It is not affiliated with the upstream project: please do not report problems with the port to upstream. The downloads below are upstream's and do not include it. Netplay in the port uses its own rooms, on the local network or by code, and works only between copies of the port. See the [port documentation](docs/xbox-port/README.md).

| | |
|---|---|
| ![Game library](docs/assets/screenshots/library.png)<br>Game library | ![Pause menu over a running game](docs/assets/screenshots/pause-menu.png)<br>Pause menu: save, load and settings without leaving the game |
| ![Cheats in the pause menu](docs/assets/screenshots/pause-cheats.png)<br>Cheats matched to the game, switched while you play | ![Achievements in the pause menu](docs/assets/screenshots/pause-achievements.png)<br>RetroAchievements progress during the game |
| ![Game details](docs/assets/screenshots/game-details.png)<br>Game details and covers | ![Trophies of a game](docs/assets/screenshots/trophies.png)<br>Trophies for each game |
| ![Video settings](docs/assets/screenshots/settings.png)<br>Settings | ![Welcome guide](docs/assets/screenshots/welcome.png)<br>First-run guide |

Netplay in the port, for two to four players:

| | |
|---|---|
| ![Netplay start page](docs/assets/screenshots/netplay.png)<br>Create a room or join one | ![Creating a room](docs/assets/screenshots/netplay-create.png)<br>Pick the game and who can join |
| ![Joining a room](docs/assets/screenshots/netplay-join.png)<br>Rooms on your network, or a code from a friend | ![Looking for a room](docs/assets/screenshots/netplay-searching.png)<br>Looking for the room |
| ![Waiting for the host](docs/assets/screenshots/netplay-waiting.png)<br>Knocking on the door | ![A player asks to join](docs/assets/screenshots/netplay-request.png)<br>The host accepts or declines each player |
| ![Room ready to start](docs/assets/screenshots/netplay-room.png)<br>The room, with an invitation to scan | ![Room closed](docs/assets/screenshots/netplay-closed.png)<br>The host closed the room |

Rendered by the interface tests with made-up games.

## download

<a href="https://loganmc10.itch.io/gopher64"><img src="https://static.itch.io/images/badge.svg" width="200" ></a>

Windows:
* Standalone executable: [gopher64-windows-x86_64.exe](https://github.com/gopher64/gopher64/releases/latest/download/gopher64-windows-x86_64.exe)

MacOS:
* App Bundle: [gopher64-macos-aarch64.zip](https://github.com/gopher64/gopher64/releases/latest/download/gopher64-macos-aarch64.zip)
* Homebrew: `brew install --cask gopher64`

Linux:
* Standalone executable: [gopher64-linux-x86_64](https://github.com/gopher64/gopher64/releases/latest/download/gopher64-linux-x86_64)
* Flatpak: `flatpak install flathub io.github.gopher64.gopher64`

Android:
* APK: [gopher64-android.apk](https://github.com/gopher64/gopher64/releases/latest/download/gopher64-android.apk)
* [Play Store](https://play.google.com/store/apps/details?id=io.github.gopher64.gopher64)

## wiki

https://github.com/gopher64/gopher64/wiki

## discord

[Discord invite link](https://discord.gg/9RGXq8W8JQ)

## controls

Keys are mapped according to [these defaults](https://github.com/gopher64/gopher64/wiki/Default-Keyboard-Setup). Xbox-style controllers also have a [default mapping applied](https://github.com/gopher64/gopher64/wiki/Default-Gamepad-Setup).

## netplay

Gopher64 supports P2P rollback netplay (online play with others).

Please read the [guide](https://github.com/gopher64/gopher64/wiki/Netplay-Guide) before trying out netplay.

## portable mode

If you would like to keep all the game data in the same folder as the executable, you just need to create a file called "portable.txt" in the same directory as the executable.

## flatpak

If you want to run the flatpak from the command line, you need to add the `--filesystem=host:ro` option, for example:

```
flatpak run --filesystem=host:ro io.github.gopher64.gopher64 /path/to/rom.z64
```

## building and usage

1. [Install dependencies (Linux)](#linux-build-dependencies)
2. [Install rust](https://www.rust-lang.org/tools/install)
3. `git clone --recursive https://github.com/gopher64/gopher64.git`
4. `cd gopher64`
5. `git submodule update --init --recursive`
6. `cargo build --release`
7. `./target/release/gopher64 /path/to/rom.z64`

### Linux build dependencies
1. [Install the SDL3 dependencies](https://wiki.libsdl.org/SDL3/README-linux#build-dependencies)
2. ```
   sudo apt install clang llvm
   ```

### android environment
ANDROID_HOME needs to be set before building, for example:
```
export ANDROID_HOME=~/Android/Sdk
```

## contributing

PRs that are vibe coded and/or co-authored by AI agents (Plan/Agent mode) are not permitted. If you are going to submit a PR, it should be scoped to a single feature/improvement.

Please contact me via a GitHub issue or Discord (loganmc10) before doing substantial work on a PR.

## license

Gopher64 is licensed under the GPLv3 license. Many portions of gopher64 have been adapted from mupen64plus and/or ares. The license for mupen64plus can be found [here](https://github.com/mupen64plus/mupen64plus-core/blob/master/LICENSES). The license for ares can be found [here](https://github.com/ares-emulator/ares/blob/master/LICENSE).

## privacy and code signing policy

Free code signing for the Windows release is provided by [SignPath.io](https://about.signpath.io), certificate by [SignPath Foundation](https://signpath.org).

During online netplay sessions, the server logs your IP address and basic session information (game title and session name) for operational purposes. No additional personal data is collected or stored.

If you enable the RetroAchievements feature, some data is sent to their systems. Please see their terms [here](https://retroachievements.org/terms).
