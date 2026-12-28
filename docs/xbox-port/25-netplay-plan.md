# 25 — Netplay on UWP / Xbox (Post-Stabilization Plan)

> **Status:** Implemented in another way, see [D-46](03-decisions.md). This plan is kept as history: the official lobby server it describes is not used.
> **Date:** 2026-12-05 (investigated on `YODA`)
> **Related decision:** [D-09](03-decisions.md#d-09) (netplay currently gated out on UWP via `src/ui/uwp/netplay_stub.rs`)

---

## 1. Goal & Scope

Enable gopher64's P2P netplay on the Xbox Series / UWP port in a future release after the current core, rendering, and shell stabilization milestone is complete.

- Preserve upstream core compatibility (`src/netplay.rs`, CLI args in `src/lib.rs`, wire protocol in `src/ui/netplay.rs`).
- Keep desktop and Android behavior unchanged.
- Do not pull Slint into the UWP build (`--no-default-features` stays).

---

## 2. How Upstream Netplay Works

Upstream netplay is split into two cleanly separated layers:

```mermaid
flowchart LR
    subgraph LOBBY["Layer 2: Lobby (src/ui/netplay.rs, gui-only)"]
        WS["tokio-tungstenite 0.30<br/>Binary postcard over WSS"]
        PING["matchbox_socket 0.15<br/>Lobby room ping -> suggested delay"]
        ICE["Writes cache_dir/ice_config.json"]
    end
    subgraph GAME["Layer 1: In-game (src/netplay.rs)"]
        CLI["CLI args in src/lib.rs<br/>--netplay-server-addr<br/>--netplay-player-number<br/>--netplay-number-of-players<br/>--netplay-input-delay"]
        GGRS["ggrs 0.13 (lockstep / delay)"]
        MB["matchbox_socket 0.15 (WebRTC P2P)<br/>ch0 unreliable: GGRS inputs<br/>ch1 reliable: saves, RNG, RTC, delay, disconnect"]
    end
    LOBBY -- "ResponseBeginGame -> launches ROM with 4 CLI flags" --> GAME
```

### Layer 1 — In-game (`src/netplay.rs`, ~586 lines)
- Uses `ggrs 0.13` (`P2PSession`, lockstep/input-delay mode; rollback savestate calls are commented out upstream) over `matchbox_socket 0.15` (WebRTC DataChannels).
- Channel 0 (unreliable): GGRS input packets serialized with `postcard`.
- Channel 1 (reliable): player number handshake, initial saves (`eep`, `sra`, `fla`, `mpk`, `img`, `rom`), RNG seed, RTC timestamp, dynamic input delay updates (`player_number == 0`), and disconnect notifications.
- Reads ICE servers from `dirs.cache_dir.join("ice_config.json")` if present (`RtcIceServerConfig`).
- Already wired through `src/lib.rs:39-46,250-264` and `src/device.rs` (`Option<netplay::Netplay>`).

### Layer 2 — Lobby (`src/ui/netplay.rs`, ~1048 lines)
- Currently gated by `cfg(feature = "gui")` and tightly coupled to Slint's `AppWindow`.
- Connects via `tokio-tungstenite 0.30` (`rustls-tls-webpki-roots`) to `NETPLAY_SERVER_URL` (default `wss://netplay.gopher64.com`).
- Exchanges binary `postcard`-encoded `NetplayLobbyMessage` frames (`RequestCreateSession`, `RequestJoinSession`, `RequestListSessions`, `RequestUpdateSession`, `RequestBeginGame`, `ResponseBeginGame`, `ResponseSession`, `ResponseListSessions`, `SendChatMessage`, `ReceiveChatMessage`).
- Runs a lobby-room `matchbox_socket` ping loop (`server_address.lobby`) to recommend an `input_delay` in frames.
- Writes `ice_config.json` to `cache_dir` and launches the game with `server_address.game`, `player_number`, `number_of_players`, and `input_delay`.

---

## 3. Current UWP State

| Area | Current State | Location |
|------|---------------|----------|
| Crates | `tokio-tungstenite 0.30`, `matchbox_socket 0.15`, `ggrs 0.13` are in `[target.'cfg(not(target_vendor = "uwp"))'.dependencies]` (D-09) | `Cargo.toml:38-44` |
| Core hook | `src/lib.rs:8-12` swaps `mod netplay` for `src/ui/uwp/netplay_stub.rs` on UWP | `src/lib.rs`, `src/ui/uwp/netplay_stub.rs` |
| Manifest capabilities | `internetClient` and `privateNetworkClientServer` are **already present** | `uwp/Package.appxmanifest.in:30-31` |
| Host launcher | `run_rust()` currently only passes `[executable, rom]` to `gopher64_uwp_main` | `uwp/host/main.cpp:158-171` |
| Shell sidebar | `"Netplay"` menu entry exists but is hardcoded `enabled = false` | `uwp/shell/shell.cpp:67` |

---

## 4. Key Risks & Unknowns (De-Risk Before UI)

### R-NP-1: Official server authentication (`NETPLAY_ID` & `client_version`)
- `src/ui/netplay.rs:299-313` sends `Authorization: SHA256(NETPLAY_ID + timestamp_ms)_<timestamp_ms>`.
- `.github/workflows/build.yml:19` injects `secrets.NETPLAY_ID` only on official upstream tags; local/fork builds default to `"gopher64"` (`build.rs:377`).
- Session creation/join also sends `client_version = env!("GIT_DESCRIBE")`.
- **Risk:** `wss://netplay.gopher64.com` will likely reject fork builds lacking upstream's `NETPLAY_ID` secret or matching tag version.
- **Mitigation:** Test handshake early (Phase 0). Always support a configurable server URL (and optional self-hosted `gopher64-netplay-server` for LAN / private Xbox↔PC sessions).

### R-NP-2: WebRTC transitive crate compatibility in UWP AppContainer
- `ggrs 0.13` and `tokio-tungstenite 0.30` (using `rustls 0.23` + `ring` + `webpki-roots`, already proven on UWP for RetroAchievements) are low risk.
- `matchbox_socket 0.15` pulls `webrtc 0.21.1`, which depends on:
  - `quinn-udp 0.6.3` (`socket2` + `windows-sys`, `WSASendMsg`/`WSARecvMsg` UDP path),
  - `smol 2.0.2` → `async-io 2.6` → `polling 3.11` (AFD/IOCP via `windows-sys`) and `async-process 2.5` (transitively),
  - `rtc-mdns 0.21.1` (multicast UDP).
- **Risk:** Linker errors against `WindowsApp.lib`, blocked DLL imports flagged by `scripts/uwp/audit-imports.ps1`, or runtime socket/IOCP failures inside Xbox AppContainer.
- **Mitigation:** Compile + import-audit spike (Phase 1) before writing any lobby or shell UI.

### R-NP-3: Xbox NAT / UDP / ICE traversal
- WebRTC P2P relies on UDP + ICE/STUN/TURN. Local interface enumeration or mDNS may behave differently in Xbox Dev Mode AppContainer.
- **Mitigation:** Verify real PC ↔ Xbox P2P handshake in Phase 2 (both LAN and via STUN/TURN `ice_config.json`).

### R-NP-4: Gamepad UX & ROM matching
- Joining a session requires matching the host's SHA-256 `game_checksum` (`device::cart::rom::calculate_hash`) and typing session name / player name / optional password / optional server URL via the shell's on-screen keyboard (OSK).
- In-game dynamic input delay hotkeys (`src/ui/video.rs:327-335`) currently rely on desktop callbacks; decide if a gamepad shortcut or menu control is needed for `player_number == 0`.

---

## 5. Phased Implementation Plan

### Phase 0 — Server & Protocol Check (no UI, minimal effort)
1. Verify whether `wss://netplay.gopher64.com` accepts `NETPLAY_ID="gopher64"` and a fork `GIT_DESCRIBE`, or rejects them.
2. Confirm self-hosted `gopher64-netplay-server` interoperability on LAN (PC ↔ PC baseline).
3. Decide default server behavior for UWP (public server if accepted, or configurable server URL in Netplay settings with self-host docs).

### Phase 1 — UWP Build & Import Audit Spike
1. Move `ggrs`, `matchbox_socket`, and `tokio-tungstenite` into the shared dependencies (or add to the UWP target table) in `Cargo.toml`.
2. Re-enable `mod netplay;` on UWP in `src/lib.rs` (retiring `src/ui/uwp/netplay_stub.rs` once proven, or keeping behind a temporary flag during the spike).
3. Build UWP Release staticlib (`scripts/uwp/build.ps1`) and host MSIX (`scripts/uwp/build-host.ps1`).
4. Run `scripts/uwp/audit-imports.ps1` and verify zero blocked DLLs (`winmm`, `user32`, `gdi32`, `shell32`, `advapi32` non-ETW, etc.).
5. **Kill/pivot criterion:** If `webrtc 0.21` / `smol` / `quinn-udp` cannot link cleanly under UWP without patching upstream crates, document the exact failing symbol/crate and evaluate whether a small UWP patch or alternative transport is warranted.

### Phase 2 — Headless P2P Verification (PC ↔ Xbox)
1. Extend `run_rust()` in `uwp/host/main.cpp` to accept optional netplay parameters and pass `--netplay-server-addr`, `--netplay-player-number`, `--netplay-number-of-players`, and `--netplay-input-delay` to `gopher64_uwp_main`.
2. Add a temporary test trigger (e.g., via `env.txt` or the live HTTP probe) so the user can launch a 2-player session between PC and Xbox without building UI first.
3. Validate on real Xbox hardware: WebRTC peer connection, save/RNG/RTC sync, 60 VI/s lockstep gameplay, disconnect handling, and clean return to the shell (remembering `src/ui/uwp/resume.rs` already skips in-RAM resume capture when netplay is active).

### Phase 3 — UWP Lobby Backend & Shell UI
1. Create a port-owned Rust lobby module `src/ui/uwp/netplay_lobby.rs` implementing the exact `src/ui/netplay.rs` WebSocket (`postcard`) + ping (`matchbox_socket`) + `ice_config.json` protocol without Slint, exposed via a small C ABI in `src/ui/uwp/entry.rs` (following the existing `config`/`cheats` ABI pattern).
2. Add a `Netplay` page to `uwp/shell/` (enabling `kMenu` entry in `uwp/shell/shell.cpp:67`):
   - **Landing:** Player name, optional Server URL (persisted in config), Create Session, Join Session.
   - **Create Session:** Pick ROM from scanned library (compute SHA-256 via Rust ABI), session name, optional password, overclock / expansion pak / cheats flags.
   - **Join Session:** List active sessions, filter/auto-match local ROMs by `game_checksum`, password prompt via OSK.
   - **Wait Room:** Player list, MOTD, connected peers count, live ping & recommended `input_delay`, simple chat log/send, Start Game (host) / ready wait (client).
3. Update `docs/xbox-port/00-upstream-fidelity-rules.md` hook inventory and `docs/xbox-port/03-decisions.md` (supersede netplay portion of D-09).
