# 03 — Decision Records

Lightweight ADRs. Each record: **context → decision → alternatives → consequences**. Status values: `Proposed` (planned, not yet validated), `Accepted` (validated by a spike or implementation), `Superseded` (keep the record, link to the replacement).

| ID | Title | Status |
|----|-------|--------|
| [D-01](#d-01) | Scope: Xbox Series X\|S, x64, Dev Mode UWP | Proposed |
| [D-02](#d-02) | Integration: Rust staticlib + thin C++20 host exe | Proposed |
| [D-03](#d-03) | Toolchain: upstream-pinned rustc + `RUSTC_BOOTSTRAP=1` + `-Zbuild-std` | Proposed (spike ✔) |
| [D-04](#d-04) | Keep SDL3 (SDL3-uwp) for window, input, events, timers, TTF | Proposed |
| [D-05](#d-05) | Link a prebuilt SDL3-uwp DLL through Cargo `links` overrides | Proposed |
| [D-06](#d-06) | Run the emulator on the UI thread (initially) | Proposed |
| [D-07](#d-07) | Vulkan via Mesa Dozen, loaded directly as an ICD | Proposed (P0 gate) |
| [D-08](#d-08) | Audio via XAudio2 in the host, exposed to Rust via C ABI | Proposed |
| [D-09](#d-09) | Gate netplay, Discord, USB, update check with `cfg(target_vendor = "uwp")` | Proposed |
| [D-10](#d-10) | Storage root injected by the host; external drive first, LocalState fallback | Proposed |
| [D-11](#d-11) | TLS: rustls + ring + webpki-roots (the Android path) | Proposed |
| [D-12](#d-12) | Frontend: CLI-style boot first, then an ImGui gamepad shell in the host | Proposed |
| [D-13](#d-13) | Packaging with CMake's VS generator (WindowsStore), reusing Ymir | Proposed |
| [D-14](#d-14) | C/C++ in `build.rs`: clang-cl, no `-flto=thin` on UWP | Proposed |
| [D-15](#d-15) | Allocator: system heap on UWP (no mimalloc) | Proposed |
| [D-16](#d-16) | Branching: `uwp/main` on the fork, `main` mirrors upstream | Proposed |
| [D-17](#d-17) | Mesa base: SternXD mesa-uwp 26.2.2 + ported Xbox-hardening patch series | Proposed |
| [D-18](#d-18) | Presentation: Mesa CoreWindow WSI first, external-image D3D12 presenter as fallback | Proposed |
| [D-19](#d-19) | Review incremental upstream drift against a measured baseline | Accepted (process) |
| [D-20](#d-20) | Route bounded agent work to MAI models | Accepted (process) |

---

<a id="d-01"></a>
## D-01 — Scope: Xbox Series X|S, x64, Dev Mode UWP

**Context.** Xbox One (Jaguar + GCN) and Series (Zen 2 + RDNA2) both run Dev Mode. gopher64's interpreter needs strong single-thread performance and parallel-rdp needs a modern compute GPU. `.cargo/config.toml` already targets `x86-64-v3`, which Jaguar lacks (no AVX2).

**Decision.** Support Series X and Series S only, `x86_64` only, sideloaded via Dev Mode.

**Alternatives.** Xbox One support (would require dropping `x86-64-v3`, and Dozen performance on GCN would be poor). ARM64 Windows devices (out of scope).

**Consequences.** Keep `-C target-cpu=x86-64-v3` and `-march=x86-64-v3` (Ymir D16 confirms AVX2 on Series consoles).

---

<a id="d-02"></a>
## D-02 — Integration: Rust staticlib + thin C++20 host exe

**Context.** UWP apps need a CoreApplication entry point, an AppContainer link (`/APPCONTAINER`, `WindowsApp.lib`, App CRT), and an appx packaging step. gopher64 already supports being *called* instead of being `main`: Android exports `gopher64_sdl_main(argc, argv)` (`src/ui/android.rs:195-211`) which parses `Args` and calls `run()`.

**Decision.** Build gopher64 as a **staticlib** for `x86_64-uwp-windows-msvc` via `cargo rustc --lib --crate-type staticlib` (no `Cargo.toml` change). A ~50-line C++20 host (`uwp/src/main.cpp`) includes `<SDL3/SDL_main.h>` from SDL3-uwp, which supplies `WinMain → SDL_RunApp → CoreApplication`, and calls an exported `gopher64_uwp_main(argc, argv)`. The host is compiled without `/ZW` (SDL3-uwp waives the C++/CX requirement when `_MSVC_LANG >= 202002L`, as proven by Ymir decision D4).

**Alternatives.**

| Option | Why not |
|--------|---------|
| Pure Rust exe implementing `IFrameworkView` with `windows-rs` | Possible in theory, but no precedent anywhere in the workspace; it would duplicate what SDL3-uwp already does; packaging still needs MSBuild. |
| Rust `cdylib` loaded by the host via `LoadPackagedLibrary` | Two CRTs/allocators across a DLL boundary, more moving parts, no benefit. |
| Rewrite the frontend in C++ and call the Rust core | Throws away gopher64's working `run()` flow, input profiles, savestates UI glue. |

**Consequences.** The host owns: entry point, log redirection, storage root probe, XAudio2, later the launcher UI. Rust keeps everything else. The final link is done by MSBuild, so any native libraries Rust needs (`--print native-static-libs`) must be passed to the host's link line (see [05](05-rust-uwp-toolchain.md#final-link)).

---

<a id="d-03"></a>
## D-03 — Toolchain: upstream-pinned rustc + `RUSTC_BOOTSTRAP=1` + `-Zbuild-std`

**Context.** `x86_64-uwp-windows-msvc` is a Tier-3 target: rustup ships no prebuilt `std`, so `std` must be built from source with `-Zbuild-std`, a nightly-only flag. Upstream pins `channel = "1.99.1"` in `rust-toolchain.toml` and bumps it regularly.

**Decision.** Use the **same pinned toolchain as upstream** with `RUSTC_BOOTSTRAP=1` and the `rust-src` component, so the UWP build always uses exactly the compiler upstream tests with. Pinned nightly is the fallback.

**Evidence (2026-10-28).** A staticlib that spawns a thread with an 8 MiB stack and writes a file builds for `x86_64-uwp-windows-msvc`:

| Toolchain | Command | Result |
|-----------|---------|--------|
| `nightly-2026-09-08` (1.100.0) | `cargo +nightly build --release -Zbuild-std=std,panic_abort --target x86_64-uwp-windows-msvc` | ✔ 50 s |
| `1.99.1` + `rust-src` | `RUSTC_BOOTSTRAP=1 cargo +1.99.1 build …` (same flags) | ✔ 39 s |

`--print native-static-libs` → `kernel32.lib ntdll.lib userenv.lib ws2_32.lib dbghelp.lib /defaultlib:msvcrt`.

**Alternatives.** Pinned nightly (risk of nightly regressions; diverges from upstream's compiler). Stable `x86_64-pc-windows-msvc` std linked into an AppContainer exe (unsupported; pulls desktop-only imports).

**Consequences.** `RUSTC_BOOTSTRAP` is an escape hatch, not a supported configuration; it is scoped to the UWP build script only. When upstream bumps `rust-toolchain.toml`, CI must `rustup component add rust-src` for the new version.

---

<a id="d-04"></a>
## D-04 — Keep SDL3 (SDL3-uwp) for window, input, events, timers, TTF

**Context.** SDL is woven through gopher64: window creation (`src/ui/video.rs`), all input (`src/ui/input.rs`, `input_profile.rs`), the event watch with hotkeys, window events and lifecycle (`parallel-rdp/interface.cpp:160-322`), OSD timers (`SDL_AddTimer`), OSD text (SDL_ttf), `SDL_RunOnMainThread`. Upstream SDL3 removed WinRT; the SternXD fork **SDL3-uwp** (3.4.16) restores it and is proven by Ymir at 60 fps.

**Decision.** Keep SDL3 as-is and use SDL3-uwp. Replace only the SDL pieces known to be broken or missing on Xbox:

| SDL feature | Status on Xbox | Action |
|-------------|----------------|--------|
| Video (WinRT CoreWindow) | ✔ | Use; drop `SDL_WINDOW_VULKAN` flag |
| `SDL_Vulkan_*` | ✘ not implemented in `src/video/winrt/` | Bypass (D-07) |
| Joystick/Gamepad via WGI | ✔ with `SDL_HINT_JOYSTICK_WGI=1` | Set hint before `SDL_Init` |
| Audio (WASAPI WinRT) | ✘ deadlocks in `SDL_OpenAudioDeviceStream` | Replace (D-08) |
| Timers, events, `SDL_RunOnMainThread` | ✔ | Use |
| `SDL_SetCursor` / cursor | ✘ throws `0x80070714` | Avoid (gopher64 only hides the cursor — verify) |
| `SDL_GetPrefPath`, `SDL_GetCurrentDirectory` | may return NULL | Not used by gopher64; host computes paths |
| Dialogs | dummy in CMake build | Not used (gui feature off) |

**Alternatives.** Replace SDL with native CoreWindow + Windows.Gaming.Input + XAudio2 bindings in Rust (`windows-rs`). Large rewrite of `input.rs`, `input_profile.rs`, `interface.cpp`; diverges massively from upstream.

**Consequences.** Upstream merges stay trivial in input/video code. We inherit SDL3-uwp's quirks (documented in Ymir HANDOFF T-01..T-18).

---

<a id="d-05"></a>
## D-05 — Link a prebuilt SDL3-uwp DLL through Cargo `links` overrides

**Context.** `Cargo.toml` uses `sdl3-sys` with `build-from-source-static` and `sdl3-ttf-sys` with `build-static-vendored` on non-Android targets. Building SDL3-uwp statically would drag its internal C++/CX (`/ZW`) objects into our link (Ymir D3 avoided exactly this by building SDL3 as a DLL). `build.rs:77,80` reads `DEP_SDL3_OUT_DIR` / `DEP_SDL3_TTF_OUT_DIR` to locate headers.

**Decision.**

1. Build SDL3-uwp and SDL3_ttf as **DLLs** with CMake (`CMAKE_SYSTEM_NAME=WindowsStore`) into `out/uwp-deps` (Ymir `scripts/uwp/build-deps.ps1` recipe).
2. On the UWP target, depend on `sdl3-sys` / `sdl3-ttf-sys` **without** `build-from-source*` features (separate target-specific dependency table).
3. Override the build scripts via `.cargo/config.toml`:

```toml
[target.x86_64-uwp-windows-msvc.SDL3]
rustc-link-search = ["native=<repo>/out/uwp-deps/lib"]
rustc-link-lib = ["SDL3"]
OUT_DIR = "<repo>/out/uwp-deps"        # → DEP_SDL3_OUT_DIR, build.rs appends /include

[target.x86_64-uwp-windows-msvc.SDL3_ttf]
rustc-link-search = ["native=<repo>/out/uwp-deps/lib"]
rustc-link-lib = ["SDL3_ttf"]
OUT_DIR = "<repo>/out/uwp-deps"
```

(`<repo>` is the repository root. `scripts/uwp/build.ps1` resolves it at build time and writes this section into the git-ignored `.cargo/uwp-links.toml`. Cargo `links` overrides do not resolve relative paths, so the file is regenerated on every machine and never committed. Nothing machine-specific lands in git.)

**Alternatives.** `sdl3-sys` `build-from-source` pointed at the SDL3-uwp tree (would need CMake WindowsStore args passed through `cmake-rs`; fragile; static `/ZW` problem). `use-vcpkg` (no UWP SDL3 port).

**Consequences.** `SDL3.dll` + `SDL3_ttf.dll` ship in the package. Version skew: `sdl3-sys 0.7.2` targets SDL 3.4.18 headers, SDL3-uwp is 3.4.16 — we compile against SDL3-uwp's headers via `DEP_SDL3_OUT_DIR`, but the Rust bindings are generated for 3.4.18. Any symbol added between 3.4.16 and 3.4.18 and used by gopher64 would fail at link time (**R-08**; mitigation: rebase SDL3-uwp to 3.4.18 or pin `sdl3-sys` to a 3.4.16-matching release).

---

<a id="d-06"></a>
## D-06 — Run the emulator on the UI thread (initially)

**Context.** See [02 §3.1](02-architecture.md#31-threads). Mesa caches `CoreWindow::GetForCurrentThread()` on its first call; SDL3-uwp runs `SDL_main` on the UI thread; gopher64 pumps events every frame.

**Decision.** `gopher64_uwp_main` runs `run()` directly on the thread that receives `SDL_main`. The host exe links with `/STACK:8388608`.

**Alternatives.** Worker thread + patched Mesa (`MainView().CoreWindow()`); keep as fallback.

**Consequences.** Long blocking operations (ROM load from slow USB, shader compile on first boot) block CoreWindow event processing. Mitigate with an early "Loading…" frame and by keeping the CoreWindow activated before `run()` (SDL does this). Open question **Q-01**: is the main thread stack reserve honoured? If not → worker thread fallback.

---

<a id="d-07"></a>
## D-07 — Vulkan via Mesa Dozen, loaded directly as an ICD

**Context.** Xbox has no Vulkan driver. Every Xbox emulator in the workspace and on the EmulationRevival hub either uses native D3D11/D3D12 or OpenGL via Mesa's gallium d3d12. However, since October 2026 at least five public projects ship Vulkan-on-Dozen on Xbox (OnyxEMU, rpcs3-xbox, gow3_xbox, WWHD-UWP, a Bloodborne launcher — [11 §1](11-prior-art.md#1-headline-dozen-on-xbox-is-already-shipping-october-2026)), all loading `vulkan_dzn.dll` exactly as below. parallel-rdp is the core value of gopher64 and is Vulkan-only. Full analysis in [04](04-vulkan-dozen.md).

**Decision.** Ship `vulkan_dzn.dll` (built from our `mesa-uwp` fork with `meson-uwp`, `-D vulkan-drivers=microsoft-experimental`, `/D _XBOX_UWP`) and load it **without the Khronos loader**:

```cpp
HMODULE dzn = LoadPackagedLibrary(L"vulkan_dzn.dll", 0);
auto negotiate = (PFN_vkNegotiateLoaderICDInterfaceVersion)GetProcAddress(dzn, "vk_icdNegotiateLoaderICDInterfaceVersion");
uint32_t ver = 5; negotiate(&ver);
auto gipa = (PFN_vkGetInstanceProcAddr)GetProcAddress(dzn, "vk_icdGetInstanceProcAddr");
Vulkan::Context::init_loader(gipa);
```

Surface: `VK_KHR_surface` + `VK_KHR_win32_surface`, `vkCreateWin32SurfaceKHR` with a dummy HWND; Mesa's `_XBOX_UWP` WSI ignores the HWND and calls `CreateSwapChainForCoreWindow`.

**Alternatives.**

| Option | Verdict |
|--------|---------|
| **Ashes** (Vulkan → D3D11) | ✘ SM 5.0 via SPIRV-Cross, no timeline semaphores, `shaderInt16` forced off, D3D11 only; cannot run parallel-rdp. |
| Khronos Vulkan loader + ICD JSON manifest | ✘ loader needs registry/env discovery that does not exist in AppContainer; extra DLL; no benefit over direct ICD loading. |
| Port parallel-rdp to native D3D12 / HLSL | ✘ months of work; loses upstream parallel-rdp updates; fallback of last resort. |
| RT64 (D3D12, as Starfox64Recomp-uwp) | ✘ HLE renderer, different accuracy model; would be a different emulator. |
| angrylion software RDP | ✘ far too slow for full speed on Zen 2 at 3.6 GHz while the interpreter also runs. |

**Consequences.** P0 must prove correctness on Dozen on a PC. Dozen is "experimental"/non-conformant; we own any Mesa patches in our fork (D-17). The PC cannot reproduce Xbox-only driver behaviour (CPU-write visibility, DXIL validator strictness, device removal rules), so P3 starts with targeted smoke tests for exactly those.

---

<a id="d-08"></a>
## D-08 — Audio via XAudio2 in the host, exposed to Rust via C ABI

> **Implementation status (2026-11-05):** implemented and compiling. The backend lives in `uwp/audio/g64_xaudio2.{h,cpp}` (compiled into the Rust staticlib by `build.rs` under the `uwp` block, not in the host as originally sketched) and is reached through a Rust shim `src/ui/uwp/audio.rs` that mirrors the `sdl3_sys::audio` names/signatures; `audio.rs` selects it with a single gated `use … as aud` alias. The C ABI landed as `g64_audio_{open,put,queued,set_format,set_gain,get_gain,set_freq_ratio,get_freq_ratio,pause,resume,close,last_error}`. The staticlib links and exports the symbols on this PC, and desktop is unchanged (clippy/tests/fmt green). **Not yet proven on Xbox hardware** — the deadlock is avoided because the SDL audio path is no longer called on UWP, but real playback, drift control and underrun behavior need console validation (P4). Ymir runtime evidence: commit `071639c9`; see [16](16-p2-host-frontend-plan.md).

**Context.** SDL3-uwp's WASAPI path deadlocks on Xbox (`SDL_wasapi_winrt.cpp:306/317`, Ymir D20). gopher64's audio surface is small (`src/ui/audio.rs`): `init`, `init_game_audio` (`SDL_OpenAudioDeviceStream`, S16 stereo at the AI frequency), `update_freq` (`SDL_SetAudioStreamFrequencyRatio` for drift control), `play_audio`, `pause/resume/close`, volume up/down.

**Decision.** Implement `g64_audio_{init,set_freq,set_ratio,queue,queued_bytes,pause,resume,set_volume,close}` in `uwp/src/xaudio2_backend.cpp`, adapted from Ymir's 259-line `apps/ymir-sdl3/src/app/xaudio2_backend.cpp`, and call it from a `#[cfg(target_vendor = "uwp")]` branch of `audio.rs`. `IXAudio2SourceVoice::SetFrequencyRatio` maps 1:1 onto `SDL_SetAudioStreamFrequencyRatio`. Buffer ring: 4 × ~12 ms (the "Xbox stability floor" measured in dosbox-pure-uwp).

**Alternatives.** Patch SDL3-uwp WASAPI (async activation without blocking wait) — attractive long-term fix upstream in SDL3-uwp, but riskier now. XAudio2 from Rust via `windows-rs` (adds a large crate; Ymir code reuse is cheaper).

**Consequences.** Rust staticlib has unresolved `g64_audio_*` symbols resolved at the host's final link — fine for static linking. The desktop build is unaffected.

---

<a id="d-09"></a>
## D-09 — Gate netplay, Discord, USB, update check with `cfg(target_vendor = "uwp")`

**Context.** Always-compiled deps that are useless or harmful on Xbox: `matchbox_socket` (→ `webrtc` → DTLS/ICE/mDNS, `ring`, `rcgen`, rustls 0.21), `ggrs`, `tokio-tungstenite`, `discord-rich-presence` (named pipes), `tokio` `process` feature, `src/ui/usb.rs` (TCP server on `localhost:48646`).

**Decision.** Use **target cfg**, not new Cargo features: move those deps into `[target.'cfg(not(target_vendor = "uwp"))'.dependencies]` and stub the call sites with `#[cfg(not(target_vendor = "uwp"))]`. The core references netplay through `Option<Netplay>` in `device.rs`, `vi.rs`, `savestates.rs`, `video.rs`; on UWP `Netplay` becomes an uninhabited/empty stub type with the same method signatures so call sites compile unchanged.

**Alternatives.** New default features `netplay`, `discord` (cleaner, and upstreamable, but changes upstream's feature surface and `cargo build` defaults; we can propose it upstream later).

**Consequences.** Cargo's feature resolver v2+ (edition 2024 defaults to resolver 3, a superset of v2) does not activate features from dependency tables of targets that are not being built, so target-specific dependency tables with different feature sets (e.g. `reqwest` with/without `system-proxy`) are reliable.

---

<a id="d-10"></a>
## D-10 — Storage root injected by the host; external drive first, LocalState fallback

**Context.** `get_dirs()` (`src/ui.rs:210-235`) uses `dirs::{config,data,cache}_dir()` or a portable mode next to the exe. On UWP the exe directory is read-only and `dirs` returns desktop paths. `StorageFolder` is unreliable on Xbox for arbitrary paths; plain Win32/`std::fs` works under `broadFileSystemAccess` + `runFullTrust` (Ymir, dosbox-pure, scummvm, x-files all rely on this).

**Decision.** The host probes `D:` … `Z:` for a writable `X:\gopher64` (real write test), else uses `ApplicationData::Current().LocalFolder()\gopher64`, and passes it via `gopher64_uwp_set_root(const char* utf8)`. On UWP `get_dirs()` returns `{root}\config`, `{root}\data`, `{root}\cache`. Everything else (`std::fs`, `tokio::fs`) works unchanged.

**Alternatives.** `GOPHER64_ROOT` env var (works, but env vars in UWP are process-local and invisible to users; a C ABI setter is explicit). Always LocalState (users cannot easily copy saves/ROMs; Device Portal file explorer is clumsy).

**Consequences.** Saves live on the external drive when present → survive app reinstall. A config toggle can force LocalState.

---

<a id="d-11"></a>
## D-11 — TLS: rustls + ring + webpki-roots (the Android path)

**Context.** `WEB_CLIENT` (`src/ui.rs:33-56`) uses `rustls-no-provider` + `system-proxy` and the platform verifier on desktop; on Android it uses `webpki_roots::TLS_SERVER_ROOTS` (`src/ui.rs:44-55`). `system-proxy` pulls `windows-registry`; the platform verifier uses CryptoAPI chain building (partition availability on Xbox unverified). `ring 0.17.14` is the only crypto provider (no `aws-lc-rs` in `Cargo.lock`).

**Decision.** On UWP: same code path as Android (`cfg(any(target_os = "android", target_vendor = "uwp"))`), reqwest without `system-proxy`, `webpki-roots` bundled. Only used for RetroAchievements (P6).

**Consequences.** Need `internetClient` capability. If `ring` fails to build for the UWP target (its build script special-cases `target_os`/`target_env`, not `target_vendor`; **Q-05**), RA can be gated out for the first release.

---

<a id="d-12"></a>
## D-12 — Frontend: CLI-style boot first, then an ImGui gamepad shell in the host

> **P2 refinement:** [16](16-p2-host-frontend-plan.md) brings a minimal C++/ImGui status screen forward into P2. Full shell features stay in P5. The same-window/renderer hand-off and direct C++ writes to Rust configuration described below are historical proposals, not proven decisions; use the integration plan's ownership and persistence rules.

**Context.** The slint GUI cannot run (winit has no CoreWindow backend) and its game-launch model spawns processes. Ymir's UWP port has a proven gamepad-first ImGui "Shell" with a FromApp drive/folder browser (`apps/ymir-sdl3/src/platform/uwp/shell/`).

**Decision.**
- P2–P4: the host passes a ROM path in `argv` (hard-coded or from a text file `{root}\autoboot.txt`).
- P5: an ImGui shell in the host (C++), rendered with `SDL_Renderer` (SDL3-uwp's D3D11/D3D12 WinRT renderer) on the same SDL window **before** gopher64 creates its Vulkan swapchain, then torn down. It writes `config.json` through gopher64's own schema and calls `gopher64_uwp_main` with the selected ROM. Returning from the game returns to the shell.

**Alternatives.**

| Option | Notes |
|--------|-------|
| slint with a custom `Platform` + software renderer into an SDL texture | Reuses `appwindow.slint`, but `gui.rs` logic is desktop-bound (rfd, process spawn, update check); moderate work; keep as **future option**. |
| RmlUi (Starfox64Recomp) | Would need a renderer backend; no gopher64 synergy. |
| Draw the menu inside parallel-rdp's Vulkan output | Requires an ImGui Vulkan backend on Granite; complex; menu unavailable if Vulkan fails. |

**Consequences.** The shell keeps working even if Vulkan init fails (it can display the error). Transition shell → game requires destroying the SDL renderer before Dozen creates a swapchain on the same CoreWindow (**Q-06**).

---

<a id="d-13"></a>
## D-13 — Packaging with CMake's VS generator (WindowsStore), reusing Ymir

**Context.** Ymir already has `UWPPackaging.cmake`, `Package.appxmanifest.in`, `scripts/uwp/{common,build-deps,build,package,deploy-xbox}.ps1`, `xbox.env.example`, a CI workflow and a tag scheme `uwp-vX.Y.Z.R`.

**Decision.** Adapt the applicable build and packaging patterns into `uwp/` and `scripts/uwp/`. The VS generator builds the `.msix` directly; DLLs and assets use `VS_DEPLOYMENT_CONTENT`. Do not copy or run an automated Xbox deploy/launch script: only the user performs console deployment or F5.

**Consequences.** Requires the VS 18 BuildTools UWP workload (present on this PC). See [08](08-packaging-deploy.md).

---

<a id="d-14"></a>
## D-14 — C/C++ in `build.rs`: clang-cl, no `-flto=thin` on UWP

**Context.** `build.rs:156-159` adds `-flto=thin` to every C/C++ object (volk, parallel-rdp, rcheevos). Upstream can do this because it links with `rust-lld`, which understands LLVM bitcode. Our final link is MSVC `link.exe` inside MSBuild, which **cannot read bitcode objects** bundled in the staticlib. `build.rs:121-134` adds `-march=x86-64-v3` unconditionally (`.flag`, not `flag_if_supported`). Upstream Windows CI compiles with `clang-cl` (`.github/workflows/build.yml:112-131`).

**Decision.** For `target_vendor == "uwp"`: compile with `clang-cl` (keeps `-march`, C++20, matches upstream Windows CI), **skip `-flto=thin`**, add `-DGOPHER64_UWP -DWINAPI_FAMILY=WINAPI_FAMILY_APP -D_XBOX_UWP`, skip `winresource`. Rust-side `lto = "thin"` stays (rustc resolves Rust LTO before writing the archive).

**Alternatives.** Use `lld-link` as the final linker in MSBuild (possible via `UseLldLink` / `LinkToolExe`, keeps cross-language LTO; revisit if profiling shows a gain). Use `cl.exe` (ignores `-march` with warning D9002 → loses AVX2 in C++ code paths).

**Consequences.** Minor perf loss in C++ (parallel-rdp CPU side is mostly command translation; the heavy work is on the GPU).

---

<a id="d-15"></a>
## D-15 — Allocator: system heap on UWP (no mimalloc)

**Context.** `mimalloc` is the `#[global_allocator]` only in `src/main.rs:3-4`, which the staticlib does not use, but `libmimalloc-sys` still compiles as a dependency and its OS layer uses `VirtualAlloc` APIs that are restricted in the UWP partition.

**Decision.** Move `mimalloc` to `[target.'cfg(not(target_vendor = "uwp"))'.dependencies]`.

**Consequences.** None functionally; the Windows heap is fine for gopher64's allocation pattern (large long-lived buffers).

---

<a id="d-16"></a>
## D-16 — Branching: `uwp/main` on the fork, `main` mirrors upstream

**Decision.** `main` stays a pure fast-forward mirror of `upstream/main`. All port work lives on `uwp/main` (feature branches `uwp/<topic>` merge into it). Upstream syncs: `git fetch upstream && git checkout main && git merge --ff-only upstream/main && git checkout uwp/main && git merge main`. Details in [12](12-upstream-sync.md).

---

<a id="d-17"></a>
## D-17 — Mesa base: SternXD mesa-uwp 26.2.2 + ported Xbox-hardening patch series

**Context.** Three Mesa lineages exist for Dozen on Xbox:

| Lineage | Has CoreWindow WSI | Xbox hardening | Notes |
|---------|-------------------|----------------|-------|
| SternXD `mesa-uwp` 26.2.2 (workspace) | ✔ (`_XBOX_UWP` in `wsi_common_win32.cpp`) | minimal (`SetViewInstanceMask`, debugger wait) | Builds with `meson-uwp`; prebuilt dzn already shipped in RetroArch |
| OnyxEMU 34-patch series on Mesa `a4a47003a1` | ✘ (Win32 WSI stubbed; presents via external images) | **extensive** (WC memory, DXIL self-sign, device-removal avoidance, PSO library, logging) | GPL-3.0 repo; proven at 60 fps on Series S |
| rpcs3-xbox: Mesa 26.2.5 + own patches, zig cross-build | ✘ (readback) | PSO library, UBO arrays, copy fixes | GPL-2.0 |

**Decision.** Fork from SternXD `mesa-uwp` (keeps the CoreWindow WSI and the meson-uwp build), add a branch `gopher64/dzn-xbox` and port the OnyxEMU patches relevant to compute workloads as a numbered series (M-01…M-11 in [04 §3.6](04-vulkan-dozen.md#36-mesa-patch-plan-for-our-mesa-uwp-fork)). For the very first console bring-up, RetroArch's prebuilt mesa-uwp `vulkan_dzn.dll` may be used to get a first frame, accepting that it lacks M-01/M-02.

**Alternatives.** Use OnyxEMU's tree directly (most hardened, but no CoreWindow WSI → forces D-18 option B immediately, and a different Mesa base than the rest of our stack). Use upstream Mesa + our own patches only (re-discovers every Xbox problem).

**Consequences.** We maintain a Mesa patch series. When the stack is stable, upstream generic fixes (M-03, M-04, M-08) to Mesa and offer M-01 to SternXD's mesa-uwp.

---

<a id="d-18"></a>
## D-18 — Presentation: Mesa CoreWindow WSI first, external-image D3D12 presenter as fallback

**Context.** Shipped projects present three ways ([11 §1.2](11-prior-art.md#12-how-they-present)). Our mesa-uwp already implements `CreateSwapChainForCoreWindow` behind the standard Vulkan WSI, so Granite's normal WSI path works with no extra code. The trade-offs are thread affinity of the CoreWindow lookup (D-06) and less control over pacing.

**Decision.** Option A (Mesa WSI) for P3. If A fails (no swapchain, pacing problems, lifecycle issues, HDR later), switch to option B: Granite external swapchain + `VK_KHR_external_memory_win32` images + a host-side D3D12 CoreWindow presenter (the OnyxEMU/gow3 design). Option C (CPU readback to an SDL texture) is a bring-up/debug tool only.

**Consequences.** Keep `interface.cpp` WSI changes behind a small abstraction (`g64_present_mode`) so swapping A↔B touches one file.

---

<a id="d-19"></a>
## D-19 — Review incremental upstream drift against a measured baseline

**Context.** R10 originally capped the cumulative port diff at 20 upstream files and 400 changed lines. On 2026-12-11, `main...uwp/main` already had 18 files, 1,166 insertions and 104 deletions (1,270 changed lines). The old line limit cannot distinguish a new unsafe change from the already documented non-gated fixes and diagnostic hooks; the file limit leaves only two slots for the planned VR4300 work.

**Decision.** Keep the R10 upstream-owned path inventory and record both cumulative counts and each proposed incremental delta. Review every new upstream hunk for necessity, positive UWP gating, `UWP-PORT` marker, port-owned delegation, unchanged desktop/Android behavior, and merge risk. Prefer removing an obsolete hook or using an existing seam before adding a new one. Do not reject a change solely because the historical cumulative diff exceeds 20 files or 400 lines. Any new exception to the other fidelity rules still needs a specific decision record before code changes. Re-measure the baseline after each upstream sync.

**Alternatives.** Keep the 20/400 pass/fail ceiling (blocks all new work without reducing already committed and working code first); remove all diff measurement (hides merge risk); reset the baseline without recording incremental changes (silently grows the fork).

**Consequences.** No prior exception is retroactively approved. Reviewers report counts and violations separately. The inventory and sync checks stay mandatory; a dynarec hook is not approved by this process decision alone.

<a id="d-20"></a>
## D-20 — Route bounded agent work to MAI models

**Context.** Routine lookups, builds, log extraction, handoff updates, and git commits need not use the main session's more costly model. They still require exact evidence, safe staging, and the project's fidelity checks.

**Decision.** Pin bounded agents to MAI Code 2 Flash and prior-art agents to MAI Code 2 as listed in [doc 24](24-opencode-agents-and-models.md). The main agent writes port code, checks agent claims, runs or reviews the pre-commit fidelity gate, and stages exact approved paths before the Flash committer verifies and commits them. Retain the high-effort fidelity and upstream-sync models. For Xbox HTTP probing, keep connections in the main session until a separate decision changes the existing live-probe skill's restriction; cheap agents may analyze saved output.

**Alternatives.** Keep all routine work in the main session (higher cost); delegate all actions without checks (unsafe for console access and git state).

**Consequences.** No blind staging, pushing, deployment, or console launches. Model availability and cost can change; confirm the catalog when a configured model fails. This decision changes agent routing only, not UWP code or the 0b retail gate.

<a id="d-21"></a>
## D-21 — Run temporary Xbox diagnostics without LocalState activation files

**Context.** Retail testing already runs through one VS F5 and the live HTTP probe. Uploading marker files before a run or restarting to arm a test makes evidence slower to collect and easier to misidentify by package.

**Decision.** Compile temporary 0b/0c diagnostics directly into the targeted UWP build. Run the fixed W^X arithmetic smoke at startup and collect RSP/pacing counters through the existing `/perf` endpoint. Keep every hook gated by `target_vendor = "uwp"`, delegate counters to `src/ui/uwp/diag.rs`, and do not add runtime files, environment toggles, marker endpoints, or changes to desktop/Android behavior. Remove the temporary timing hooks after 0c evidence is captured.

**Alternatives.** LocalState marker files or a live marker API (more operational steps, stale state and package ambiguity); permanent production timing (unnecessary overhead and telemetry surface).

**Consequences.** The UWP diagnostic build records the intended evidence on its first F5. A later production cleanup must remove the RSP/pacing hooks and retain the startup smoke only while executable-memory capability remains a shipping requirement.

<a id="d-22"></a>
## D-22 — Prove VR4300 equivalence with a PC-only interpreter oracle before native code

**Context.** 0c Xbox telemetry established a CPU-plus-unmeasured bottleneck but did not isolate VR4300 execution. A native backend must have a deterministic correctness oracle before its first instruction.

**Decision.** Implement 1a as test-only, port-owned code under `src/ui/uwp/dynarec/`. Reuse the real interpreter dispatch and `Device::clone_state`; compare canonical serialized state plus focused CPU fields. Do not add executable memory, native emission, production hooks, dependencies, runtime configuration or savestate changes.

**Specific R3 exception.** `src/ui.rs` has one `#[cfg(all(test, not(target_vendor = "uwp"), not(target_os = "android")))]` desktop seam that exposes the port-owned oracle module only to PC tests. This is intentionally not a UWP-positive production gate; it contains no behavior outside tests and is required because the UWP module itself is production-gated. Remove this seam if the oracle moves into a standalone test target.

**Alternatives.** Start native emission without an oracle (cannot localize first divergence); keep all oracle code inside an upstream file (larger merge churn).

**Consequences.** 1a can fail deterministically on PC and name the first divergent field. 1b remains separately gated and must add an explicit interpreter fallback plus differential checks.

<a id="d-23"></a>
## D-23 — 1b: execute one native `ori` with unconditional interpreter fallback

**Context.** D-22 proved the PC differential oracle, and 0c Xbox telemetry supports investigating VR4300 cost. No block JIT, cache reuse or native control-flow implementation exists yet.

**Decision.** Compile one x86_64 `ori` instruction handler in test-only PC code and UWP-only production code. Enable it by default on UWP and keep a live kill switch. The handler performs strict RW -> RX -> flush W^X and validates generated behavior through the D-22 oracle. If allocation, protection, flushing, dispatch or verification fails, call the original interpreter `ori` before any partial native side effect. Add one positively gated delegation in `cpu::map_instructions`; do not alter `cpu::run`, Device layout, savestates, caches, events or exception semantics.

**Alternatives.** Start with blocks or multiple opcodes (larger first divergence); call the interpreter from generated code (does not prove a native instruction); enable permanently (unsafe rollback and unmeasured regressions).

**Consequences.** 1b proves only one arithmetic instruction and Win64 W^X/ABI plumbing. It does not prove blocks, TLB, delay slots, memory, FPU, SMC, savestate restoration or compatibility. Any next opcode requires a separate verified increment.

<a id="d-24"></a>
## D-24 — Prove interpreter exit paths before expanding native opcode coverage

**Context.** 1b installs a native handler for only `ori`; every other opcode must continue through the original interpreter tables. Fetch faults and event deadlines occur around instruction dispatch, so they must remain unchanged.

**Decision.** Keep 1c test-only under `src/ui/uwp/dynarec/`. Verify reserved opcodes, cached and uncached dispatch, fetch faults and an event becoming due after one retirement. The fallback must perform exactly the original interpreter instruction and produce the same canonical state. Add no production CPU hook, no opcode, no block and no native path in 1c.

**Alternatives.** Expand opcode coverage immediately (hides exit-path defects); test only the generated instruction (misses cache/fault/event boundaries).

**Consequences.** Passing 1c preserves the safe exit contract needed before adding one more opcode or moving to block compilation. Any mismatch blocks Phase 1 growth.

<a id="d-25"></a>
## D-25 — Profile opcode execution before expanding 1d coverage

**Context.** `ori` proves one native path but its frequency and speed impact are unknown. Picking the next integer opcode from intuition would add W^X/ABI complexity without evidence of coverage.

**Decision.** Add temporary UWP-only relaxed-atomic counters for 64 primary opcode classes plus 64 `SPECIAL` functions. Count at the execution points for cached and uncached CPU instructions, not at decode/fill time. Reset with `/perf?reset=1`, report the top classes in `/perf`, and remove the counters after one representative capture per target workload. Do not alter the selected handler, `Device`, timing or dispatch semantics.

**Alternatives.** Count decode/fill events (measures code layout, not execution); permanently keep a profiler (unnecessary per-instruction overhead); choose a common opcode by assumption.

**Consequences.** The profile is explicitly short-lived and perturbs timing through one atomic update per instruction, so it is used only to choose opcode coverage, never to claim speedup.

<a id="d-26"></a>
## D-26 — Add one frequent safe integer opcode: `addiu`

**Context.** A fresh Cruis'n USA profile found `p09 addiu` at 223,751,396 executions, behind only `lw` and `SPECIAL s00`. `lw/sw` add memory/cache/exception risk; `addiu` is nontrapping, wraps 32-bit sign-extended results and needs no TLB access.

**Decision.** Expand the same x64 handler mechanism to one high-frequency nontrapping integer family: `addiu`, `sll`, `addu`, `subu`, `and`, `or`, `xor` and `nor`, alongside `ori`. Keep one handler per opcode, no blocks, reuse, linking or new CPU hook. Reuse D-23 strict W^X, disabled-PC/live-UWP enable model and unconditional interpreter fallback. Validate 32-bit sign extension/wrap, 64-bit bit operations, shift edges, zero destination and the following read of zero through the interpreter oracle.

**Alternatives.** Compile `lw/sw` first (higher memory/exception complexity); compile all `SPECIAL` (too broad); begin block formation (not yet justified).

**Consequences.** 1d expands arithmetic coverage only. Memory, TLB, branches, delay slots, block scheduling and FPU remain interpreted. The first batch covers the hot `addiu`/`sll` classes plus six safe SPECIAL ALU operations. D-25 profiler code is removed before shipping.

<a id="d-27"></a>
## D-27 — Fuse straight-line cached ALU instructions before adding control flow

**Context.** D-26 covers hot safe ALU handlers but still exits through `cpu::run` after every instruction. Before native memory or branches, the smallest useful block is a consecutive cached i-cache slice containing only supported ALU handlers.

**Decision.** Add a UWP-gated `run_cached_block` delegation. It may run two or more consecutive cached ALU instructions from one 32-byte i-cache line, reset GPR0 before each retirement, advance PC/cycles identically, trigger events after each instruction with the original strict boundary, and stop before unsupported opcodes or any state that is not `Step`. No uncached or cross-line block runs. Validate the i-cache through its normal fill/hit path before execution.

**Alternatives.** Compile arbitrary cached lines (could bypass decode/event semantics); block across cache/branch/memory boundaries (unsafe as a second step); keep only per-instruction dispatch (does not test block scheduling).

**Consequences.** This is a straight-line ALU fusion only. Branches, loads/stores, TLB, uncached execution, SMC invalidation, linking and cross-line blocks remain interpreter-owned. Any stale cache, event, PC or branch mismatch blocks later stages.

<a id="d-28"></a>
## D-28 — Cache real x64 basic blocks, keep memory/control semantics authoritative

**Context.** D-27 fused ALU by calling one generated handler per instruction from Rust. Xbox evidence showed 34.5 VI/s, about the prior 34–37 VI/s baseline, so per-instruction native code alone did not remove the CPU bottleneck.

**Decision.** Compile one W^X x64 function per hot physical i-cache block. Inline immediate shifts/logic/arithmetic/comparisons and preserve authoritative Rust/COP0/memory semantics for `lw`, `sw`, `mfc0` and `mtc0` through guarded helper calls. Include `j`, `jal`, `beq`, `bne`, `jr` and `jalr` with one same-line delay slot. Stop before unsupported instructions, nested control flow or a new i-cache line. Cache entries by physical PC and recompile when the eight-word i-cache signature changes. Bound cache at 4,096 entries and generated code at one page. Check strict event timing after every retirement and preserve TLB/exception exits. Expose block execution/compile counters through `/perf`.

**Alternatives.** Translate memory/CP0 fully into x64 (larger TLB/cache risk before differential proof); link target blocks now (requires cache validation and indirect target handling); continue only per-instruction handlers (already measured no useful gain).

**Consequences.** Generated blocks remove the Rust CPU dispatch loop for 2–8 supported instructions. `lw/sw` and COP0 still call authoritative existing logic, so this is a block-dispatch gain rather than a complete memory recompiler. Cross-line compilation, block linking, FPU/COP1 and unrelated CP0 operations remain interpreted. Invalid cache words replace the old block; unknown opcodes fall back without partial native state.

---

<a id="d-29"></a>
## D-29 — Dual-view RW/RX arena, direct RW block linking, and RSP x86_64 block dynarec

**Context.** Retail Xbox testing of D-28 exposed three concrete limits on Cruis'n USA: (1) AppContainer HVCI blocks single-view RWX and retail Xbox rejects `VirtualProtectFromApp(PAGE_EXECUTE_READ -> PAGE_READWRITE)`, so chunked W^X arenas hit capacity flushes; (2) VR4300 superloop transitions still paid Rust return/hash/prologue overhead on static branches and `jr $ra`; and (3) `rsp_cpu::run` spent `9.37 ms/frame` (~55% of CPU+RSP time) in its function-pointer interpreter across ~6,000 DMA bursts/frame.

**Decision.**
1. **Dual-view RW/RX code arena (`src/ui/uwp/dynarec/arena.rs`):** adopt the proven `../dosbox-pure-uwp` (`a2fdf8d`) dual-mapping pattern under `rescap:codeGeneration`: create one `PAGE_EXECUTE_READWRITE | SEC_COMMIT` file mapping (`128 MiB` for VR4300, `32 MiB` for RSP) and map separate RW (`FILE_MAP_ALL_ACCESS`, omitting `SECTION_MAP_EXECUTE_EXPLICIT`) and RX (`FILE_MAP_EXECUTE | FILE_MAP_READ`) views, retaining chunked W^X as an automatic fallback.
2. **VR4300 expansion + direct RW linking (`emit_x64.rs`, `jit.rs`, `src/device/cache.rs`):** expand inline x86_64 coverage (64-bit ALU/shifts, inline KSEG0 DCache loads/stores, inline single-precision COP1 SSE2, inline `mfc0`/`mtc0 Status`, register-pinned `COP0_COUNT`, multi-line blocks with `epoch`-guarded 1-line/multi-line slots), patch static/conditional/fallthrough `jmp rel32` edges in-place through the RW view (`patch_rel32`) with same-line zero-load entry and a 1-branch cross-line signature guard (`notify_icache_line` in `cache.rs`), and add a 1,024-entry KSEG0 `jr_cache` for native `jr`/`jalr` dispatch.
3. **RSP x86_64 basic-block dynarec (`rsp_jit.rs`, `src/device/rsp_cpu.rs`, `src/device/rsp_interface.rs`):** add a UWP-gated `rsp_jit::try_run` fast path over the fixed 4 KiB RSP IMEM (1,024 slots, 4-way per-PC opcode-span cache guarded by `notify_imem_write`, compile-time 2-bit dual-issue cycle table, inline x86_64 scalar SU/DMEM/branches, and inline SSE2/SSSE3/SSE4.1 hot LWC2/SWC2 and VU vector instructions), controlled by the same live `/mode?dynarec=0|1` kill switch.
4. **Test-only PC oracle seam extension (extends D-22):** `cache.rs`, `rsp_cpu.rs`, and `rsp_interface.rs` mirror their UWP hooks with `#[cfg(all(test, not(target_vendor = "uwp"), not(target_os = "android")))]` calls into `crate::ui::dynarec_tests` so desktop `cargo test` locksteps both VR4300 and RSP dynarecs simultaneously against the pure interpreters without affecting non-test desktop/Android builds.

**Consequences.** Verified across 47 unit tests and 300M+ instructions of 6-ROM differential lockstep with zero divergences. On retail Xbox (`Cruis'n USA` main track), `dynarec_rx_to_rw=3` and `arena_flushes=0` are confirmed, `rsp_ms` dropped from `9.37 ms/frame` to `4.64 ms/frame`, and speed rose from `35.2-40.5 VI/s` to `48.5-55.1 VI/s` (`19.57 ms` avg frame).

<a id="d-30"></a>
## D-30 - Mirror cached TLB pages for native blocks (2026-12-19, YODA)

Keep separate read and write mirrors outside serialized state. Synchronize map and unmap changes and rebuild on demand. Uncached and unmapped pages retain the slow path. Desktop headless unit tests omit RDRAM renderer waits because no renderer exists there.

**R3 exception for the D-30/D-31 oracle.** Compile the TLB mirror (`device.rs`, `cop0.rs`, `tlb.rs`) and the event and DMEM hooks (`events.rs`, `rsp_interface.rs`) in non-Android desktop unit tests as well as UWP. Otherwise the six-ROM oracle would exercise different memory and scheduling paths from the console. In `ui/video.rs` only the desktop unit-test build bypasses the two renderer waits. This limits lockstep evidence to headless execution; verify renderer synchronization separately with the offscreen and Xbox runs. No desktop production or Android behavior changes. Revisit these hooks if the unit tests acquire a live renderer.

<a id="d-31"></a>
## D-31 — Event selection and contiguous SP DMA (2026-12-19, YODA)

**Context.** The earlier Xbox race trace averaged 5,915 SPDMA callbacks per frame. Their inclusive time includes resumed RSP work. In the PC headless measurement, 72,419 of 107,272 Cruis'n USA transfers were single-row 8-byte DMEM writes to RDRAM.

**Decision.** Reuse the cached minimum on relative event insertion when it still points to an enabled event at the cached deadline. Compare `(count, index)` to preserve tie order and exclude the `u64::MAX` sentinel. Dispatch disables its winner before calling the handler. A valid winner on return means a nested operation has already selected it. Keep the full scan on invalidation, removal, absolute scheduling and clock translation. Copy contiguous single-row DMEM transfers in either direction with per-word endian conversion after the existing RDP conflict check. Preserve upstream handling of IMEM, wrapping, out-of-range and multi-row transfers. Both paths share FIFO, register updates and emulated cycle timing.

**Evidence.** Release `sp_dma_bench` medians in ms for 500,000 queued pairs, 20 samples per mode. Modes 0–3 enable neither optimization, event selection only, DMA only, or both. The desktop oracle keeps the reference device on the original paths.

| Bytes and direction | Original | Events | DMA | Both |
|---|---:|---:|---:|---:|
| 8 to RDRAM | 26.90 | 24.06 | 25.46 | 22.12 |
| 96 to RDRAM | 40.74 | 37.19 | 26.39 | 23.41 |
| 72 to DMEM | 34.28 | 31.47 | 26.54 | 23.58 |
| 320 to DMEM | 61.21 | 57.95 | 28.21 | 25.55 |

In six alternating headless runs per mode (`GOPHER64_STOCK_DMA=1` and `GOPHER64_STOCK_EVENTS=1` versus both unset), Cruis'n USA took 875.9 vs 880.9 ms and GoldenEye 3,458.4 vs 3,414.2 ms. Both distributions overlapped. Retained for the isolated improvements; overall gameplay impact remains unproven. Desktop Release with `CXXFLAGS=-fno-lto`: 54 passed, four ignored by default. Separate lockstep checked next event and deadline across 500M instructions each on Cruis'n USA, Cruis'n World, GoldenEye, Mario Kart 64, Perfect Dark and Super Mario 64. UWP Release `0.2543.1389.53394` passed module checks. No Xbox run of this build.

<a id="d-32"></a>
## D-32 — Reuse VI AA and Divot targets after frame retirement (2026-12-19, YODA)

**Decision.** The UWP build redirects two image allocations in a generated copy of `video_interface.cpp` to `uwp/compat/vi_cache.h`. Each of three Granite frame contexts owns one image per pass. `WSI::begin_frame` calls `Device::next_frame_context`, whose `PerFrame::begin` waits for prior submissions. Only a successful begin permits another use. Probes outside normal scanout and repeated calls within one frame bypass reuse. The passes discard previous contents with `UNDEFINED` barriers. The cache releases handles at watchdog shutdown before `rdp_close` destroys the device. The VRAM fetch and final output remain separate, including the previous frame used for blending.

Eligible images have the original RGBA8 UINT array descriptor, at most 1024×768 and two layers. Pixel storage is bounded at 36 MiB across six slots, excluding allocation padding and deferred destruction. Larger targets use the existing allocator. The live probe reports `video_avg.reused_images` per frame alongside `scanout_images` and `create_bind_ms`.

**Validation.** After a Release build, run `pwsh -NoProfile -File scripts/uwp/tests/vi-cache.tests.ps1` on a Windows GPU host with x64 VCLibs. This links the UWP renderer and Volk and loads the same Dozen DLL without a window. On YODA (RTX 4070 SUPER, Dozen `9FFA84CF`, package `0.2543.1413.41925`), four runs per mode gave these medians:

| Synthetic VI workload | Original | Reuse |
|---|---:|---:|
| Synchronous GPU readback, 60 measured frames per run | 1.3942 ms | 0.9233 ms |
| Offscreen with previous-frame blending, 120 measured frames per run including final drain | 1.7664 ms | 1.0922 ms |

The steady workload created two images instead of four per frame. Compared bytes against six reference patterns over 528 synchronous frames, followed by 96 frames with three pending readbacks and 24 double-scanout cases varying dimensions, layer count and Divot. Cold shader compilation produced successful stalls up to 16.3 ms. This test excludes WSI presentation, game execution and Xbox hardware.

**Concurrency.** The probe observed distinct graphics and compute queues. The original command ring rejected `set_texture_load_snapshot_filter` on an isolated processor. Single-threaded command processing accepted it. Keep that contract: the ring only transfers words, while texture snapshots and later staging uploads read mutable host RDRAM. Three frames in flight validated GPU resource reuse. No new CPU command worker was enabled. Xbox gameplay, memory use and scanout timing are pending.

<a id="d-33"></a>
## D-33 — Static delay-slot links and frame recycling (2026-12-19, YODA)

**Xbox baseline before D-33.** Release `0.2544.979.40709` recorded 1,474 frames in 29.82 s (49.4 VI/s) on the Cruis'n USA track. It reused two images per frame. WSI begin averaged 1.338 ms, including 0.0057 ms acquisition and 0.0013 ms explicit waits. This run used Sharp Bilinear and SSAA on. The next comparison uses 1×, Nearest, SSAA off and VSync on, matching the earlier 42.3 VI/s baseline. The scenes and settings must be checked before attributing a gain.

**VR4300.** Local profiling found about eight million returns to Rust from five JAL + LW/SW pairs over 300 million instructions. Static jumps and known-taken likely branches can now link after a DCache hit. Misses materialize the pending slot and retire only the branch. Keep branch events ahead of the slot and charge the extra cycle for LW. BLTZL and BGEZL now annul the slot directly on fallthrough. The first benchmark exceeded the allowed overshoot: a superloop can execute multiple native chains. The test now checks the remaining budget between chains and retains the original overshoot assertion. Production and lockstep use unrestricted dispatch.

**Evidence.** Same Release test executable, `GOPHER64_OLD_DELAY_LINK=1` vs unset, eight alternating samples each. Cruis'n USA headless median 1,000.55 vs 512.75 ms; ranges 873.0–1,688.1 vs 468.8–853.4 ms. The instruction budget covers boot and synthetic MMIO, not the live track. Six 500M-instruction locksteps passed; a separate 2B Cruis'n USA run passed. Desktop used `CXXFLAGS=-fno-lto`; 55 tests passed, four ignored by default.

**Video.** `/perf` now exposes `video_avg.context_ms` including `recycle_ms`, and `input_ms` for SDL event pumping. Reuse the per-context VRAM fetch image with its original concurrent graphics/compute sharing, GENERAL layout and discard barrier. Retain the semaphore between compute and graphics. Bound cached pixel storage to 45 MiB across three contexts, excluding allocation padding and deferred destruction. The previous output remains uncached. In `vi-cache.tests.ps1`, offscreen runs toggle only fetch reuse over D-32: final median 1.3383 vs 0.8863 ms and recycling 0.3309 vs 0.1834 ms. Synchronous comparisons, three pending readbacks and changing dimensions/layers passed. Release `0.2544.998.33249` passed import checks. Xbox performance and actual SDL input time remain untested.

## D-34 - Retire scale targets after their last reader (2026-12-19, YODA)

Keep the previous scanout live through blending and invalid input. Reuse compatible 1x scale images after the last reader's frame context retires. Preserve the branch condition across cached load/store delay slots. See [doc 26](26-dynarec-checklist.md) for parity tests and the 52.8 VI/s Xbox baseline.

## D-35 - Dispatch directly from the indirect argument buffer (2026-12-19, YODA)

Pair this revision with `marcelofrau/mesa-uwp` commit `00b0f45aeb90ca158894f6c0b32be35eb5e655a3`. Shaders that read `NumWorkGroups` still need the full command signature. Other shaders can use the original dispatch arguments without allocating a temporary buffer. Preserve this distinction on cache reload. The Xbox race reached 59.81 VI/s. Rare audible skips remain unresolved.

## D-36 - Pace offline fields individually and avoid false audio recovery (2026-12-19, YODA)

**Evidence.** The D-35 race recorded 498 timed waits across 1,685 fields. The last 362 fields had 121 waits totaling 731.15 ms. The adaptive limiter can group three fields, concentrating several milliseconds of waiting in one frame. Use one deadline per offline UWP field at the guest's computed rate. Preserve phase on short overruns and restart the schedule after missing a full interval. Keep netplay, rollback, limiter toggles, guest cycles and graphics settings unchanged.

**Audio.** At 22,047 Hz input, 33,600 Hz output and ratio 1.0003, 336 stereo input frames can fill all 512 output frames while draining the input ring. D-35 reported zero available, so the next 336-frame DMA at 16.72 ms per VI would receive 401 frames of silence despite a full refill. Count that output block as playable until the next refill. Keep the input queue measurement for drift control, and allow recovery after a short refill, clear or failed submit. No buffer growth. Record the minimum input depth, exact drains, cleared frames, playback position, voice queue, engine glitch count and voice errors in the existing five-second report. The repro demonstrates a possible gap; its occurrence on Xbox remains unconfirmed.

**Local checks.** The XAudio2 test now uses the production ring capacity and checks the existing fade, overflow, exact drains, real starvation and clearing. The deterministic test in `time.rs` gave 40 vs zero frames above 20 ms in 120 fields at equal elapsed time. A separate Windows timer harness alternated three-field and single-field deadlines in ABBA order with synthetic work of 14.12, 15.32 and 14.72 ms. The first run during a build had single-field p95 up to 49.42 ms. Three subsequent runs measured p95 20.119 vs 16.720–16.724 ms at a mean of 16.72 ms. This isolates cadence, excluding emulator and GPU work. Compare D-35's 18.5% over 20 ms, 59.81 VI/s and audible skips on the same Xbox track before accepting the change.

## D-38 - Keep TLB-mapped code native across jumps and events (2026-12-25, YODA)

Cache jump targets in TLB-mapped pages by virtual address and drop them after any TLB write, because block line guards check physical tags only. Continue the superloop after events, running a pending ALU or load delay slot with the interpreter handler. Any slot that could change mappings, load a savestate or need a refill returns to `cpu::run` before side effects. Raise the VR4300 code arena to 256 MiB, with a 128 MiB fallback, after GoldenEye and Perfect Dark filled 128 MiB on Xbox. Guest timing is unchanged in seven 500M locksteps. Measurements and rejected experiments are in doc 26. Xbox behavior is untested.

## D-39 - Keep evicted lines and memory delay slots in the superloop (2026-12-25, YODA)

Refill an evicted I-cache line inside the superloop instead of returning to `cpu::run`, but do not relink that edge: blocks that evict each other would relink and bail on every pass. Inline `blezl`, `bgtzl` and integer memory delay slots, including under `jr` and `jalr`. Misses and faults still finish in the interpreter. Guest timing is unchanged in seven 500M locksteps. Measurements are in doc 26. Xbox behavior is untested.

## D-40 - Service the RSP semaphore wait from native VR4300 code (2026-12-25, YODA)

Match only the exact Perfect Dark wait loop and compute each pass without entering RSP code. Let VR4300 blocks service that SP event and continue, instead of skipping passes, so COUNT, the timeout counter and event order stay identical to the interpreter. Measurements are in doc 26. Xbox behavior is untested.

## D-41 - Stretch audio before the queue runs dry (2026-12-25, YODA)

When emulation runs below real time, repeat correlated waveform periods from the queued audio instead of playing silence. This keeps pitch and avoids a larger permanent buffer. It hides a slowdown, it does not fix one: audio plays slower along with the game. Measurements are in doc 26. Xbox sound is untested.

## D-42 - Remote control through the live probe (2026-12-26, YODA)

The probe can list, launch, resume and exit games, inject player 1 input, show a message and report state (`uwp/host/remote_control.cpp`, `scripts/uwp/probe.ps1`). State-changing routes need POST and `X-G64-Control: 1`, which blocks web pages through CORS preflight. There is no password: any device on the LAN that knows the routes can control a running app. Local stick input overrides the remote stick.

## D-43 - Compute repeated RSP register waits (2026-12-26, YODA)

A burst that ends in the state where it started, inside a loop limited to scalar operations and SP/DPC polling reads, repeats until a polled register changes. `spin_poll` returns the learned cycles without entering native code, and `event_tick` services such events from VR4300 blocks. Loops with counters, stores or other side effects run normally. Passes are computed, never skipped. The host log reports dominant bursts as `rsp-bursts:`.

## D-44 - Separate hot and cold VR4300 code (2026-12-26, YODA, Xbox result pending)

Generated cold stubs go to the second half of the dual-view arena so that code that normally runs is dense. The hypothesis is that instruction cache and TLB misses dominate on Xbox. Desktop boot traces showed no measurable gain. Probe mode `dynarec=2` restores the mixed layout for a live A/B run and flushes the block cache on each switch. Keep the split only if Xbox evidence supports it.

## D-45 - Pause menu over the live frame, and a first-run guide (2026-12-27, YODA, Xbox untested)

Tapping View used to leave the emulator, keep an in-RAM snapshot and rebuild the launcher. It now stops the emulator thread at the VI boundary, after pending savestates, and keeps presenting the last frame with a menu above it. The window, Vulkan device and guest state stay alive.

**Structure.** `src/ui/uwp/pause.rs` owns the loop. `uwp/shell/pause_menu.cpp` owns navigation and drawing: ImGui draw lists are rasterised on the CPU only when something changes, and `uwp/compat/pause_overlay.h` blends the image in `render_frame`. This avoids a second renderer on the CoreWindow swapchain and an ImGui Vulkan backend inside Granite.

**Actions.** Save, load, slot and reset are sent as the existing hotkey events and handled at the next field, so the dynarec sees the same path as before. Savestate files are unchanged. Exit to Library keeps the D-14 snapshot.

**Settings.** Filter, CRT, integer scaling, widescreen and FPS apply at once. Resolution, SSAA and VSync need a new renderer: the host runs the same ROM again and restores the snapshot. If the new renderer cannot start, the snapshot is kept for Resume. Until then the in-memory config must keep the live values, because loading a state rebuilds `GFX_INFO` from it.

**Cheats.** The menu lists the entries of upstream's `data/cheats.json` for the running ROM, matched by header CRC and country. The CRC is read from the ROM file because compatibility patches rewrite the header in memory. Changes are saved to the user's `cheats.json` and replace `device.cheats` when the menu closes. Loading a state or resuming keeps the current cheats instead of the ones stored in the state; netplay rollback is unchanged. Turning a cheat off stops its writes but does not undo values already in RAM.

**Achievements.** `uwp/compat/pause_achievements.c` reads the core list from the live rcheevos client, with points and measured progress. The page filters by all, to do and unlocked.

**Hardcore.** Upstream forbids pausing in RetroAchievements hardcore mode. View shows a warning and a second press within four seconds leaves the game.

**First run.** With no ROM folder and no `shell-welcome.txt`, the shell shows a guide for ROM folders, picture options and controls. Settings > Library & System opens it again.

## D-46 - Netplay rooms without a server of ours (2026-12-28, YODA)

Supersedes the netplay part of D-09. The port runs upstream's `src/netplay.rs`, `ggrs` and an unmodified `matchbox_socket`. Only the way players find each other is ours, in `src/ui/uwp/netplay/`. Nothing is hosted by us and upstream's netplay server is not used.

**Finding a room.** The host shows an 8-character code. On a local network the room is announced by UDP broadcast on port 45063, on every network of the device, and the host listens on the first free TCP port from 45064 to 45071. Over the internet, eight public Nostr relays carry the first messages, encrypted with the room code, and STUN (two Google servers and Cloudflare) finds the public addresses. The game itself goes directly between the players. There is no TURN and no port mapping, so two strict networks may fail to connect.

**Rules.** Two to four players, one per device. The host approves each player. Everyone needs the same app version, which is the `git describe` text, and the same ROM content. The game cannot be paused; View twice leaves.

**Input delay.** Automatic from the measured ping, or chosen by the host.

**Savestate cost.** Rollback saves often, and on Xbox one save took 39 ms because the CPU read hidden RDRAM directly. `uwp/compat/gpu_memory_read.h` times that read against a GPU copy in the first saves, compares the data, uses the faster one and compares again at save 60. On PC it chose the GPU copy with equal data. The Xbox gain is not measured.

**Interface.** `uwp/shell/netplay_page.cpp` keeps its own focus order, because ImGui's directional search skipped rows and jumped to the sidebar. The sidebar is reachable only with Left. A join request is a dialog that ignores input for its first 500 ms. `uwp/shell/pad_glyphs.h` draws `{A}`, `{View}` and similar marks in a text as controller glyphs; `uwp/compat/notice_text.h` does it for View in in-game notices.

**Related fixes.** The app stack is 8 MB (`StackReserveSize`), because loading a savestate overflowed 1 MB. The barriers trimmed for Xbox in Dozen `533a26e1dd8` corrupted 3D on NVIDIA, so PC sets `DZN_DEBUG=legacycaps,fullbarriers` (Dozen `f73a118f147`) and Xbox keeps the trimmed ones.
