# Cross-machine work journal

This is the shared handoff for agents working on the Xbox port. Read this file,
`README.md`, and the detailed [P2 implementation handoff](17-p2-implementation-handoff.md)
before continuing. Append an English dated entry after **each interaction**, including the machine
name from `$env:COMPUTERNAME` (PowerShell) or `hostname` (elsewhere): intent, changes or
decisions, evidence and failed attempts, tests with actual outcomes, and remaining work. Do not
include credentials, console addresses, commercial ROMs, or machine-specific absolute paths.
Commit the agent's own work in logical increments; do not stage unrelated user files or push
unless requested.

**Non-negotiable:** agents never deploy to, install on, or launch on the user's Xbox. Only the
user performs console deployment or VS F5. Once the user confirms the app is running on the Xbox,
the agent may connect to the app's local HTTP probe endpoint (via `$env:GOPHER64_XBOX_PROBE_URL`,
never committing console IPs) to read logs/state, run GPU probes, and toggle live test modes.
Never uninstall the existing app merely to refresh a package: its `LocalState` can contain data.

## Machines and evidence

Identify the current host at the start of work with `$env:COMPUTERNAME` in PowerShell, or
`hostname` elsewhere. Use that name in new machine-specific notes, memories and handoff entries;
if it cannot be determined, say **unknown**. A separate `.env` is unnecessary for identification.
Tool availability and test results are dated observations, not guarantees; recheck when needed.
Agent/model names are not machine names and do not determine their abilities or access.

- **YODA:** current host identified by `COMPUTERNAME` on 2026-11-05. VS 2026 host builds were
  verified here; the user identifies it as the Xbox-access environment. Only the user may deploy
  to or launch the Xbox, including VS F5.
- **YODA storage, 2026-11-05:** repository `out` and `target` are junctions to H:. Full pre-switch
  originals remain in the `gopher64-build-backup-20261105` directory on F:. Do not delete them
  without user approval; they still occupy F: space. H: must be available to build.
- **W11-4NSYSB4** (the user calls it "Opus"; identified by `hostname` on 2026-11-09): the 2026-11-05
  Opus entries below were written here. VS 18 Build Tools with the WindowsStore v180 toolset,
  meson-uwp and Python 3.14 are present; on 2026-11-09 it configured and built Mesa Dozen. The
  ImGui download failed on 2026-11-05 and a complete host MSIX build has not been established here.
  No Xbox access. The `../mesa-uwp` checkout here has `origin` = `marcelofrau/mesa-uwp` (the fork).

Older entries using "this PC", "Opus machine", "console machine" or agent labels are historical
context, not reliable host names. Do not assign them to YODA or another name without evidence.
Record future checks with the host name and distinguish PC evidence from user-performed Xbox tests.

**Compaction policy (2026-11-12).** Keep this file short. Once it grows past about 400 lines, move
entries older than the two most recent working days into `handoff-archive/`. Move them verbatim and
replace absolute paths with relative descriptions. Then update **Current state** and **History**
below. Never delete history.

## Current state (2026-12-11)

- Dynarec design reviewed; [execution checklist](26-dynarec-checklist.md) is ready for approval, starting at 0a. No JIT implementation or hardware gate has passed. OpenCode project agents now use the OpenAI assignments in [doc 24](24-opencode-agents-and-models.md).

- **Xbox (`SraKmd_arden`, UWP Release | x64, `Gopher64UWP.slnx`):** **stabilization phase — pixel-perfect and fast.**
  - Visual distortion is **CLOSED / FIXED** (Mesa `0dba19b733d` DXIL `atomicBinOp`/`atomicCompareExchange` `readnone` fix + `G64_UBERSHADER=0`).
  - Live-verified on retail Xbox (`pkg=0.2531.1413.16783`, `vulkan_dzn.dll` `9FFA84CF...`):
    - **Boot probes:** `R-02` ok (16384 words), `ssbo16_plain` 0/64, `ssbo16` 0/64/0/64/0/64.
    - **SM64 `2x` (`Sharp Bilinear`, `VSync=On`, busy Bob-omb Battlefield):** **60.0 VI/s**, 0/120 slow frames > 20 ms (`rdp_cmd=0.43 ms`, `rdp_sync=0.00 ms`).
    - **Readback stalls eliminated:** Mesa `533a26e1dd8` (`HOST_CACHED` `WRITE_BACK` + `_mm_clflush`) dropped `rdp_sync` to `0.04 ms` avg (`0.28 ms` p95).
    - **Audio & shell verified by user on console:** XAudio2 clean (`env.txt` ignored, zero BMP dumps, shutdown deadlock fixed, power-of-2 ring + underrun drift fix), Sharp Bilinear (`0.09 ms`, default for new configs), CRT option right below Scaling Filter, MRC & Star Fox 64 covers, description vertical marquee + R-Stick scroll, D-pad grid single-tile focus fix, in-RAM menu Resume.
  - **Known external ceiling:** CPU-extreme games (GoldenEye 007 ~43 VI/s, Cruis'n USA ~37.5 VI/s) hit single-core Zen 2 pure-interpreter limits (`GPU/Dozen` is only ~4–7 ms). Deferred to post-stabilization VR4300 dynarec ([26 — Dynarec plan](26-dynarec-plan.md)).
- **Mesa fork (`../mesa-uwp`, `marcelofrau/mesa-uwp`, branch `gopher64/dzn-xbox`):**
  - Active `out/uwp-dozen/vulkan_dzn.dll` SHA-256: `9FFA84CF0A3ABD1DF4F78E8D95B37C136A5B3988965D54F634D34158CDA3C2F8` (commit `533a26e1dd8`, local ahead 1 of `origin`, not pushed; local safety tag `gopher64-pre-perf-batch-20261206` at `0dba19b733d`; previous `282DC5F2...` backed up at `out/uwp-dozen/vulkan_dzn.282DC5F2.bak`).
  - Verified with `scripts/uwp/tests/dozen-storage.tests.ps1` (`no16bit,nobindless,legacycaps`) PASS and live Xbox `R-02` PASS.
- **gopher64 (`uwp/main`):**
  - Clean working tree, local commits ahead of `origin/uwp/main` (not pushed; local safety tag `uwp-pre-perf-batch-20261206` at `cae2b6b`).
  - Live HTTP probe (port 8765) supports `/status`, `/config`, `/perf[?reset=1]`, `/logs`, `/mode` (including `scaling_filter`), `/analyze`, `/dump`, `/mem`, `/probe`, plus `scripts/uwp/probe.ps1 diag`.
- **Next session roadmap:**
  1. Complete stabilization QA across more N64 games and polish any remaining issues before cutting the stable release (and push when user approves).
  2. Post-stabilization features (documented & parked): [25 — Netplay plan](25-netplay-plan.md) and [26 — x86_64 VR4300 Dynarec plan](26-dynarec-plan.md).
- **Machine rules:**
  - W11-4NSYSB4 is corporate. Never launch the emulator, a ROM or any game window there; only builds
    and headless checks.
  - Only the user deploys to or runs anything on the Xbox.

## History (summaries; full entries in `handoff-archive/`)

- **2026-11-04 to 2026-11-05** ([archive](handoff-archive/2026-11-04-05.md)):
  - P2 host built: C++/SDL3/ImGui UWP host, MSIX, VS solution, LocalState, ROM picker.
  - CRT mismatch `0xc0000135` fixed.
  - Audio hang in `SDL_OpenAudioDeviceStream` solved with the XAudio2 backend (D-08).
  - DXIL A/B experiments; the ubershader improved the SM64 image on PC.
  - Gamepad investigation; the root `Gopher64UWP.slnx` was consolidated.
  - Rendering research, cited by [19](19-rendering-bringup-xbox.md).
- **2026-11-06** ([archive](handoff-archive/2026-11-06.md)):
  - First Xbox runs. RDP refused to start (`16-bit storage for SSBOs is not supported`). D3D12
    `OPTIONS4 native16=0` confirmed on Xbox.
  - YODA wrote a local 25.3.3 storage-emulation Dozen.
  - Fixed DXIL validation (PSV wave size); selected the non-subgroup RDP variant.
  - The day ended with an Xbox black screen / hang after two compute compiles.
- **2026-11-09, W11-4NSYSB4** ([archive](handoff-archive/2026-11-09.md)):
  - Created the Mesa fork series on 26.2.2: logger, `no16bit`, narrow storage, PSV guard, M-01.
  - Added gopher64 diagnostics: R-02 self-test, heartbeat, watchdog.
  - Unified `gopher64-host.log`: stdio capture, crash filter, `env.txt`.
- **2026-11-11, YODA** ([archive](handoff-archive/2026-11-11.md)):
  - Root-caused and fixed three Dozen bugs:
    - an MSVC `/O2` miscompile of `nir_remove_dead_variables`;
    - `merge_ubos_and_ssbos` aliasing and a null `var`;
    - an `optimize_nir` infinite loop from `support_16bit_alu` (this was the Xbox black-screen
      hang).
  - Added the Xbox UMA `WRITE_COMBINE` / `DISCRETE_GPU` change; it had no effect on the distortion.
  - First Xbox audio and 60 VI/s. The distortion remained, pixel-identical across DLLs.
  - The headless `rdp_scanout_probe` and the `sm64.rdp` trace are on YODA scratch storage.

## Recent entries

## 2026-11-12 - W11-4NSYSB4: review of YODA's 2026-11-11 work, Xbox distortion triage

- Read-only review on `W11-4NSYSB4` of commits `62ffa30..d34e03c` and the YODA entries above.
  Fetched `marcelofrau/mesa-uwp`; `origin/gopher64/dzn-xbox` is at `797c123548e` (the local
  checkout here is still at `364c8b1e0a9`; not updated). `out/uwp-dozen/` does not exist here.
- Gaps found in the 2026-11-11 evidence:
  - The headless `rdp_scanout_probe` used two flat colours (`top`/`bot` samples). A flat image
    cannot reveal horizontal scrambling, so it does not clear the VI path. Rerun it with a
    per-pixel X/Y gradient and compare every pixel.
  - `DZN_DEBUG=no16bit,nobindless` (`1b6d9c4`, DLL `3F06E897...`) has only run on Xbox. The PC
    success used bindless + subgroups. PC F5 with the current build is still the first
    discriminator.
- Triage notes for the next run:
  - The screenshots show correct vertical placement and per-scanline horizontal smearing. That
    fits `vi_scale.frag` reading wrong `x_start`/`x_add` from `uHorizontalInfo` (an
    `R32G32B32A32_SINT` texel buffer). Non-bindless Dozen binds that as a typed SRV buffer,
    unlike the bindless PC path.
  - Other candidates: the `R8G8B8A8_UINT` UAV/SRV pair between `extract_vram` and `vi_fetch`
    (M-03), and the 2-layer `uFetchCache`/`uDivotOutput` render targets.
  - Check whether the OSD text (`create_message_image`) renders cleanly on Xbox. If it does,
    the final blit and swapchain path are fine.
- No build, PC launch or Xbox action was run. No code changed.

## 2026-11-12 - W11-4NSYSB4: always-on FPS OSD, D3D12 caps log, PC legacy-caps parity

- New lead. Dozen chooses different code paths from D3D12 caps:
  - `options12.EnhancedBarriersSupported`: barrier model (`dzn_cmd_buffer.c:678`).
  - `options12.RelaxedFormatCastingSupported`: typeless `MUTABLE_FORMAT` images (`dzn_image.c:76,207`).
  - `options3.CastingFullyTypedFormatSupported`: view casting (`dzn_image.c:750`).
  - `options13.UnrestrictedBufferTextureCopyPitchSupported`: copy pitch (`dzn_device.c:3287`).
- A modern PC reports all four as 1. The Xbox UWP runtime is assumed, but not proven, to report
  0, so PC and Xbox would run different paths through the same DLL.
- `../mesa-uwp` `gopher64/dzn-xbox` commit `d0b7c8827ab`, local and not pushed:
  - Logs one raw `G64-DZN-CAPS:` line per physical device to stderr, before any override.
  - Adds `DZN_DEBUG=legacycaps`, which clears those four caps.
  - Built here: `out/mesa-build/src/microsoft/vulkan/vulkan_dzn.dll`, SHA-256
    `903BCDDEEFFBD4A4E98577E4C04AE76979BC28136603A2BA417DA6804207DCBB`.
  - `vulkaninfo --summary` with this DLL printed the line for NVIDIA RTX 3500 Ada, Intel Arc and
    WARP. All showed `enhanced_barriers=1 relaxed_casting=1 unrestricted_pitch=1 cast_fully_typed=1`
    and `sm=0x68`, and `legacycaps=1` parsed.
- gopher64 changes:
  - `parallel-rdp/interface.cpp`: a `GOPHER64_UWP` hook sets `display_fps = true` in `rdp_init`,
    because the Xbox pad has no F1.
  - `uwp/host/main.cpp`: on a non-`Windows.Xbox` device family, sets `DZN_DEBUG=legacycaps`
    before `env.txt` is applied.
  - `uwp/compat/dozen_loader.cpp`: appends any existing `DZN_DEBUG` to `no16bit,nobindless`
    instead of replacing it, and logs the final string. On Xbox, `env.txt` can add flags this way.
- Verification here: Dozen MSBuild Release passed; the UWP staticlib `cargo rustc` passed (it
  compiles `interface.cpp` and `dozen_loader.cpp`).
- Not verified here: the change to `uwp/host/main.cpp`, because the host MSIX build is not set up
  on this machine. No gopher64 run and no Xbox action.
- Next, on YODA (by the user):
  1. Pull both repos and rebuild `vulkan_dzn.dll` from `d0b7c8827ab` (doc 22 recipe).
  2. Run PC F5. Expect `PC parity: DZN_DEBUG=legacycaps`, `DZN_DEBUG=no16bit,nobindless,legacycaps`
     and `legacycaps=1`. Check whether SM64 distorts like the Xbox.
  3. Run on Xbox. Record the `G64-DZN-CAPS` line for `SraKmd_arden`, and whether the FPS text
     renders cleanly.
- Reading the results:
  - PC distorts with `legacycaps`: the bug is in a Dozen legacy path. Bisect by clearing one cap at
    a time on PC.
  - The Xbox reports any of the four caps as 1: make `legacycaps` match the real Xbox values.
  - The FPS text is clean on Xbox: the final blit and swapchain path are fine.
- User rule (2026-11-12): on `W11-4NSYSB4` (corporate), never launch the emulator, a ROM or anything that opens a game window. Only builds and headless checks are allowed there.

## 2026-11-12 - W11-4NSYSB4: journal compaction, VI probe, two Dozen root-cause fixes, plan doc 23

- **Journal:** compacted to Current state + History + Recent entries. The full old entries are
  verbatim in `handoff-archive/` (2026-11-04-05, 11-06, 11-09, 11-11), with absolute paths
  replaced. Links in docs 19 and 22 were updated.
- **Research (two subagents):**
  - Prior art: OnyxEMU `0011`/`0034`, Azahar `azahar-xbox-uav-cast.patch` and
    `rodrigoandrigo/Mesa-UWP` say the Xbox runtime lacks relaxed casting and some typed UAV loads.
    No paraLLEl-RDP shader uses `imageLoad`, so typed loads are unlikely to be the cause.
  - No public paraLLEl-RDP-on-Xbox project exists.
  - A code map of the VI resources and Dozen paths found two real Dozen bugs that only matter on
    Xbox/AMD (doc 23 §5).
- **Mesa fork commits (local, not pushed):**
  - `99ebfcfba5a`: `G64-DZN-FMT` per-format support log.
  - `0d5764304ac`: `DZN_G64_MAX_SHADER_MODEL` clamp.
  - `c0ea943b3b1`:
    - `dzn_image_layout_to_state` now maps `ATTACHMENT_OPTIMAL` / `READ_ONLY_OPTIMAL` /
      `STENCIL_READ_ONLY_OPTIMAL` / `SHARED_PRESENT_KHR`. Before, these hit
      `UNREACHABLE` = `__assume(0)` on the legacy-barrier path; Granite sync2 uses them for every
      render pass.
    - `*_ARRAY` views now stay Texture2DArray with 1 layer, where they used to become `TEXTURE2D`
      against `utexture2DArray` shaders.
    - `DZN_G64_DISABLE_FIX=layouts,arrayviews` gives A/B.
  - Built DLL SHA-256 here: `C70444BFB8BF1A8185EA19D5DEE729DDD17E5170FA0AA29E74B04FED4D2D3B0C`.
    YODA must rebuild its own. `vulkaninfo --summary` showed the new log lines, and the clamp
    worked (`sm=0x65`).
  - No D3D12 debug layer is installed here, so the fixes are not proven on a GPU.
- **gopher64 `2218981`:**
  - `G64_VI_DISABLE` (ScanoutOptions.vi toggles) and `G64_VI_DUMP_FRAMES` (RDRAM framebuffer +
    `scanout_sync` BMPs to LocalState).
  - Two new gated hooks in `interface.cpp`; `main.cpp` sets `G64_LOCALSTATE`.
  - Fidelity review: PASS, and the inventory row was updated.
  - The UWP staticlib build passed. The BMP writer and the 5551 decode have no unit test: the first
    PC run validates them by eye.
- **Doc 23** is the detailed plan for the next agent: rules, facts, ruled-out list, pipeline map,
  PC/Xbox difference table, tools, the ordered procedure (Step 0, P1, X1, X2), the decision tree,
  the cleanup list and references.
- Nothing was launched on this machine. No Xbox action.
- Push (user-approved, 2026-11-12, W11-4NSYSB4): `marcelofrau/mesa-uwp` `gopher64/dzn-xbox` is now
  at `c0ea943b3b1`, and `marcelofrau/gopher64` `uwp/main` includes `17ee9a2`. On YODA, continue
  with doc 23 §7 Step 0.

## 2026-11-24 - YODA: session resumed, project state re-read

- Read-only resumption: re-read `memory-handoff.md`, `CLAUDE.md` and doc 23 §7 to reload context.
- gopher64 `uwp/main` is at `8577b46`, in sync with origin, so Step 0 item 1 (pull to `2218981`
  plus doc commits) is already satisfied. The Mesa fork checkout state on YODA was not checked yet.
- No build, test or code change; no Xbox action. Awaiting user go-ahead to run doc 23 §7 Step 0.

## 2026-11-24 - YODA: ported the three .claude/agents to OpenCode (.opencode/agents/)

- User asked to make the Claude Code project agents usable inside OpenCode. Created
  `.opencode/agents/fidelity-reviewer.md`, `.opencode/agents/upstream-sync.md` and
  `.opencode/agents/port-researcher.md`, adapted to the OpenCode frontmatter
  (`description`, `mode: subagent`, `temperature`, `permission` map with bash glob allows).
  Prompt bodies are verbatim from the `.claude/agents/` copies, with two deltas:
  - the fidelity exclude list now also excludes `:(exclude).opencode/**`;
  - `model: sonnet` was dropped (OpenCode agents default to the session model).
- `CLAUDE.md` heading now documents both directories and says to keep them in sync.
- Claude Code only: the `.claude/hooks/check-git-identity.sh` PreToolUse hook. OpenCode does not
  run it; on YODA the repo git identity is already `Marcelo Frau <marcelofrau@gmail.com>`
  (verified `git config user.name` / `user.email` this session), so the rule holds by config.
- Ran the fidelity-reviewer subagent on the diff before committing (its first OpenCode run).
  **Verdict: PASS** — the diff only touches port-owned paths; no new violations. Pre-existing
  findings worth follow-up: the `upstream` remote is not configured in the YODA checkout
  (blocks the main-purity check); the R10 budget excludes could add `docs/assets/**`,
  `AGENTS.md`, `Gopher64UWP.slnx`; `src/device.rs`, `src/device/rdram.rs`, `src/ui/config.rs`
  lack inventory rows in doc 00.

## 2026-11-24 - YODA: fidelity-reviewer follow-ups fixed (upstream remote, R10 excludes, inventory)

- User approved fixing the three follow-ups; the historical budget breach itself stays
  documented until P3 closes.
- **Remote:** added `upstream` = `https://github.com/gopher64/gopher64` in the YODA checkout and
  fetched. `git merge-base --is-ancestor main upstream/main` passes: `main` has no port commits.
  `main` is 86 commits behind `upstream/main` — pending sync, not purity.
- **Doc 00:** R10 command now excludes port-owned non-code additions (`docs/assets/**`,
  `AGENTS.md`, `Gopher64UWP.slnx`, `.claude/**`, `.opencode/**`). Re-measured budget with the
  remote configured: **16 upstream files, ~924 changed lines** — the breach is unchanged and
  historical (P2/P3 instrumentation in `device.rs`, `rdram.rs`, `interface.cpp`, `video.rs`).
  Added three hook-inventory rows (`src/device.rs`, `src/device/rdram.rs`, `src/ui/config.rs`)
  and a dated re-measurement note in "Fidelity deviations requiring ongoing review".
- **Agents:** synced the same exclude list into both fidelity-reviewer copies
  (`.claude/agents/` and `.opencode/agents/`).
- Fidelity review of the diff ran before committing (docs-only, all paths excluded from budget).

## 2026-11-24 - YODA: build break root-caused (PATH shadowing), RUSTC pin fix, host build green again

- User reported the UWP build broke after a cleanup. Reproduced with
  `scripts/uwp/build-host.ps1 -Configuration Release -SkipDependencies`.
- **Root cause:** a standalone (non-rustup) "Rust stable MSVC 1.100" install
  (`C:\Program Files\Rust stable MSVC 1.100\bin`) is now first on PATH and shadows the rustup
  shim for `rustc` and `cargo`. `rustup run 1.99.1 cargo` still resolves `rustc` through PATH,
  so the pinned 1.99.1 build compiled its 1.99.1 rust-src with rustc 1.100.0:
  `E0557 abi_unadjusted (removed in 1.100.0)`, `intrinsic safety mismatch`, and cascading
  `E0514/E0432/E0425` in `core`/`std`/`ring`.
- Secondary state found during triage: the user cleanup had removed the `out`/`target`
  junctions to the build drive (H:); both are now plain directories on F:, and the junction
  targets no longer exist there. The first rebuild attempt reused target artifacts poisoned
  by the wrong rustc.
- **Fix (port-owned, `scripts/uwp/build.ps1`, D-03):** pin `$env:RUSTC` to
  `<sysroot>\bin\rustc.exe` of the pinned toolchain around the cargo invocation, restore in
  `finally`. After deleting `target\x86_64-uwp-windows-msvc` (twice, between poisoned runs),
  the full build passed: **0 errors**, audit-imports passed, MSIX
  `gopher64-uwp_0.2519.1088.45703_x64.msix` in `out/uwp-host/AppPackages/`.
- Toolchain verified intact: rustc 1.99.1 (58cf8f9c, 2026-10-13), `rust-src` installed and
  matching; env has no RUSTC/RUSTUP_TOOLCHAIN overrides.
- **User-side caution:** plain `cargo`/`rustc` in a terminal still resolves to 1.100.0.
  Desktop/CI checks must use `rustup run 1.99.1 cargo ...` or remove the standalone install
  from PATH. VS F5 of `Gopher64UWP.slnx` is unaffected (it builds through the scripts).
- Untested: PC run of the new MSIX; no Xbox action. Next remains doc 23 §7 Step 0
  (rebuild `vulkan_dzn.dll` from `c0ea943b3b1`).

## 2026-11-24 - YODA: Step 0 executed — Dozen c0ea943b3b1 built, MSIX rebuilt, regressions PASS; heartbeat fps/vi/s

- User green-lit doc 23 §7 Step 0 and asked to verify sibling repos. PC F5 of the earlier MSIX
  (0.2519.1088.45703) had run SM64 correctly at full speed on the RTX 4070 SUPER.
- **Sibling repos:** `../mesa-uwp` was 4 commits behind; pulled to `c0ea943b3b1`.
  `../meson-uwp` was already at the pinned `0379d79b0` (1.11.2). gopher64 was in sync.
- **Mesa build dir lost:** the user cleanup had deleted the build drive's `Builds` tree; the old
  Dozen build directory no longer exists on this machine. Reconfigured from scratch per doc 22
  §Reconstructing: fresh Python 3.14 venv (mako 1.3.10, PyYAML 6.0.3, packaging 26.0, PLY 3.11),
  meson-uwp setup (backend vs2026, `microsoft-experimental`, UWP), `Directory.Build.targets` with
  `_XBOX_UWP`, `_SILENCE_EXPERIMENTAL_COROUTINE_DEPRECATION_WARNINGS`, no PCH and PDB generation.
- **Build:** MSBuild on the generated `vulkan_dzn` project, Release x64: 0 errors in 3:31.
  New `vulkan_dzn.dll` SHA-256 `FF5566164AF0803B3B34AA78D196FB0E6BDBCFCD58C8C26E63BFB068A09394D5`
  (+ .pdb). Previous DLL backed up as `vulkan_dzn.3F06E897.bak` (all older backups kept);
  `dxil.dll` `DB108FFE...` unchanged. MSIX `gopher64-uwp_0.2519.1098.44287_x64.msix` rebuilt,
  audit-imports passed, packaged DLL hash equals the new hash.
- **Regressions (PC, user-allowed headless):** `dozen-storage.tests.ps1` PASS under
  `DZN_DEBUG=no16bit,nobindless,legacycaps` (storage 8/16-bit ×2, controls; `G64-DZN-CAPS` and
  8 `G64-DZN-FMT` lines print on NVIDIA and WARP, `legacycaps=1`). `host-log.tests.ps1` PASS.
  Note: run it under **pwsh**, not Windows PowerShell 5.1 — the Dozen stderr line
  `ATTENTION: default value of option ...` becomes an ErrorRecord under 5.1 EAP=Stop and aborts
  the script. glslang was absent after the cleanup; installed via scoop (main bucket, 16.6.0).
- **Heartbeat fps/vi/s (user request):** `uwp/compat/g64_diag.cpp` now logs
  `heartbeat: frames=N fps=X.X vi/s=Y.Y`; VI pulses counted in Rust
  (`src/ui/uwp/diag.rs`, exported `g64_uwp_vi_pulses`) from a gated hook in
  `vertical_interrupt_event` (`src/device/vi.rs`). Cargo check (build-std, pinned 1.99.1) and
  `cargo fmt --check` pass. Not yet observed on a real run.
- **Environment:** the D3D12 debug layer exists (`d3d12SDKLayers.dll`), so plan doc 23 P1c is
  viable. `uber_probe.exe` from 2026-11-11 was lost with the scratch cleanup and was not rerun
  (optional in doc 23 Step 0).
- No game launch and no Xbox action. Next: user runs P1 (PC F5, Local Machine) with
  `G64_VI_DUMP_FRAMES=300,600,900,1200,1800` in the PC `env.txt`; then P1b; then X1 on Xbox.

## 2026-11-24 - YODA: P1 PC parity run PASS (user F5, RTX 4070 SUPER)

- User ran Release F5 (Local Machine) with the new Dozen `FF556616...` and reported the image is
  correct with steady 60 fps and no glitches. Log saved by the user (VS Output stream, package
  `0.2519.1252.51222`, device family Windows.Desktop).
- Verified in the log: `Dozen: ... sha256=FF556616...`, dxil `DB108FFE...`,
  `PC parity: DZN_DEBUG=legacycaps`, Dozen confirms `no16bit,nobindless,legacycaps`,
  `raw16=1 raw8=1 shaderInt16=0`, `R-02 cpu-write visibility: ok`,
  `heartbeat: first frame presented`, then `heartbeat: frames=N fps=60.0 vi/s=60.0` steady after
  ~4 s of pipeline warmup (first reports 12.5/46.0 are shader-compile stalls, expected).
  Zero `G64-DZN-WARN`, zero `nir_to_dxil:`, zero `device removed`.
- First-ever GPU run of the exact Xbox-parity configuration, and it renders correctly on PC.
  Implication: the Xbox distortion does not reproduce from the legacy/non-bindless path alone on
  NVIDIA hardware. Attribution now rides on P1b (tolerance test) and X1 (Xbox).
- `env.txt` was not present, so `G64_VI_DUMP_FRAMES` produced no BMPs (`vi-probe` line shows
  0 frames). Decision: skip the PC BMP reference set for now; only request it if the Xbox run
  still distorts and pixel comparison is needed.
- `G64-DZN-CAPS`/`G64-DZN-FMT` lines are expected in the Mesa log file
  (`LocalState/gopher64-mesa.log`), not the host log; not yet collected.
- Pending: P1b (`DZN_DEBUG=legacycaps` + `DZN_G64_DISABLE_FIX=layouts,arrayviews` in the PC
  `env.txt`) to test whether NVIDIA tolerates the two fixed Dozen bugs; then X1 on Xbox.

## 2026-11-24 - YODA: P1b clean on PC (NVIDIA tolerates both bugs); toggle made self-evidencing; MSIX for X1

- **P1b (user F5):** with `DZN_DEBUG=legacycaps` and
  `DZN_G64_DISABLE_FIX=layouts,arrayviews` in the PC `env.txt`, the image stays correct and
  60 fps on the RTX 4070 SUPER. Log verified: env.txt lines parsed, Dozen `FF556616...`,
  `no16bit,nobindless,legacycaps requested`, zero `G64-DZN-WARN`, steady heartbeat.
  Code-audit of the toggle chain: `host_log.cpp` applies env.txt via `_wputenv_s` (OS + CRT)
  before the DLL loads; both fixes gate through `dzn_g64_fix_enabled` in `dzn_image.c`
  (arrayviews line 47, layouts line 692), reading the same `os_get_option`.
  **Conclusion: NVIDIA hardware tolerates both fixed Dozen bugs; PC cannot decide attribution.
  X1 on Xbox decides.**
- **Self-evidencing toggle (mesa fork `256d4a0da1b`, local, not pushed):**
  `dzn_g64_fix_enabled` now logs `G64-DZN-FIX: DZN_G64_DISABLE_FIX="..."` once at first parse,
  like the existing `G64-DZN-CAPS` fprintf(stderr) pattern. The storage probe creates no image
  views, so the line is not yet observed in a probe; the first in-game run verifies it.
- **New build:** vulkan_dzn.dll SHA-256
  `AB0B53695D286A3A3C179B69B42B8EAD8DB63A730E8B48AF2C1E7106FB7C3C81` (+ .pdb), backed up the
  previous as `vulkan_dzn.FF556616.bak`. `dozen-storage.tests.ps1` PASS again
  (`no16bit,nobindless,legacycaps`). MSIX `gopher64-uwp_0.2519.1266.32705_x64.msix`, audit ok,
  packaged DLL = new hash. This is the X1 package.
- PC `env.txt` still holds the P1b lines; it must be emptied or removed before any PC run that
  should have the fixes on (agent-managed).
- Next: user deploys the MSIX on Xbox (X1, no env.txt), plays to the title screen and castle
  intro, collects `gopher64-host.log` + `gopher64-mesa.log` and a screenshot. Then read X1
  per doc 23 §7.

## 2026-11-24 - YODA: X1 still distorted with F1+F2; DLL diagnostics routed to MESA_LOG_FILE; BMP pair step

- **X1 (user F5 to Xbox, VS Remote):** package `0.2519.1267.52956`, device family Windows.Xbox,
  Dozen DLL `AB0B5369...` (fixes on), dxil `DB108FFE...`.
  Log verified: `raw16=1 raw8=1 shaderInt16=0` (fork's storage emulation),
  `R-02 cpu-write visibility: ok`, `no16bit,nobindless requested` (no legacycaps on Xbox, by
  design), all shaders compile (stalled-compile WARNs during warmup, then steady
  `heartbeat: frames=N fps=60.0 vi/s=60.0`), zero `G64-DZN-WARN`, no `nir_to_dxil:` errors,
  no device removal.
  **The image is still distorted. F1+F2 are not the root cause.** PC P1/P1b + this X1 also rule
  out "the legacy/non-bindless path alone distorts" (NVIDIA runs the same path cleanly).
- **Visibility gap found:** no `G64-DZN-CAPS/FMT/FIX` lines in any UWP host log, PC or Xbox —
  the Dozen DLL's `fprintf(stderr)` never reaches the host log sink. The Xbox's real D3D12 caps
  have therefore still never been recorded.
  **Fix (mesa fork `795513ef78c`, local, not pushed):** all five G64-DZN sites
  (CAPS, 8×FMT, MAX_SHADER_MODEL, FIX, unhandled-layout WARN) now use `mesa_loge`, which the
  host's `MESA_LOG_FILE` already captures into `LocalState/gopher64-mesa.log`. First in-game
  run verifies the lines.
- **New build:** vulkan_dzn.dll SHA-256
  `94793F46EF7F8211BD11A71D6DD4B969682F3E06101ACF260D7C5AD71C706CBA`; previous backed up as
  `vulkan_dzn.AB0B5369.bak`. MSIX rebuilt (X1b package).
- **Next (doc 23 §8 BMP decision tree):** PC `env.txt` set to
  `G64_VI_DUMP_FRAMES=300,600,900,1200,1800` (agent-managed) for the PC reference BMPs;
  Xbox gets the same line via Device Portal-uploaded `env.txt`. Compare same-frame
  `rdram`/`scanout` pairs PC↔Xbox to pick branch 8.1 (RDP), 8.2 (VI) or 8.3 (blit/WSI);
  collect the Xbox `G64-DZN-CAPS` from the Mesa log at the same time.

## 2026-11-24 - YODA: PC reference BMPs banked; MESA_LOG_FILE never set (fixed); LNK1201

- **PC reference run (user F5):** DLL `94793F46...`; `vi-probe` wrote frame pairs 300/600/900
  (frame 300 `scanout_sync returned no image`; 1200 partial; user closed before 1800).
  Full pairs at 600 and 900 are enough as the reference set. Copied to the dumps folder for
  the Xbox comparison. PC `env.txt` still holds the dump lines.
- **Second visibility gap found:** `gopher64-mesa.log` never existed on PC or Xbox — the host
  never set `MESA_LOG_FILE`. The 2026-11-09 archive described it, but no current host code set
  it. Fixed in `uwp/host/main.cpp` (D-07): `MESA_LOG_FILE=<LocalState>\gopher64-mesa.log` before
  the Dozen DLL loads, matching `src/util/log.c`'s Windows file-sink path. Untested in a run;
  the Xbox X1b run verifies the file appears with `G64-DZN-*` lines.
- **Build friction:** two `LNK1201` PDB failures on the host link. Cause: ~27 zombie
  `MSBuild`/`mspdbsrv` processes from repeated background builds held/corrupted
  `gopher64-uwp.pdb` (F: had 9.6 GB free — not disk). Fix: kill both process names, delete the
  corrupted PDB (`out\uwp-host\Release[\\AppX]\gopher64-uwp.pdb`), rebuild. Also: do not pass
  extra MSBuild-style args to `build-host.ps1`; they bind to `$PackageVersion` and fail.
- **X1b package:** `gopher64-uwp_0.2519.1280.16591_x64.msix`, 0 errors, audit ok, Dozen
  `94793F46...` packaged. This is the package the user deploys for the Xbox BMP run.
- A regenerated `xbox-env.txt` (content: `G64_VI_DUMP_FRAMES=300,600,900,1200,1800`) is
  ready for Device Portal upload as `env.txt` (user had deleted the first copy).

## 2026-11-24 - YODA: env.txt pain removed — VI dump frames hardcoded as host defaults

- User located the Xbox LocalState correctly (Device Portal:
  `Gopher64.UWP.Dev_0.2519.1285.40600_x64__d7c8pgvss6ysm\LocalState`), but reported that every
  VS F5 redeploy bumps the package version and wipes console LocalState, so a manually uploaded
  `env.txt` is lost each run. The stale `Gopher64.UWP_0.1.0.0` folder he first found is a
  leftover from the earliest installs and is not the app's current data root.
- **Fix (`uwp/host/main.cpp`, D-07):** after `host_log_apply_env_file`, a small defaults table
  sets any unset variable; currently `G64_VI_DUMP_FRAMES=300,600,900,1200,1800`. env.txt still
  wins when present, so agent-driven A/B toggles (`G64_VI_DISABLE`, `DZN_G64_DISABLE_FIX`,
  `DZN_G64_MAX_SHADER_MODEL`) keep working from the PC by writing the file, and future Xbox
  variants can either come via env.txt or by adding one line to the table.
- MSIX `gopher64-uwp_0.2519.1288.33551_x64.msix`, 0 errors, audit ok. This is the X1b package
  the user deploys next; it needs no console-side file management at all.
- A second `LNK1201` PDB lock failure was fixed by re-running the kill-MSBuild/mspdbsrv,
  delete-PDB recipe; the VS F5 sessions spawn the lock-holding processes, so this can recur
  whenever a user VS build precedes an agent `build-host.ps1` run.
- Untested: the hardcoded defaults in an actual run (the X1b Xbox run verifies via the
  `vi-probe` line and the 10 BMPs appearing without any env.txt).

## 2026-11-24 - YODA: X1b BMP analysis — RDP and VI are CORRECT; distortion is in the final blit/swapchain (8.3)

- User ran the X1b package (`0.2519.1289.54122`, Dozen `94793F46...`) on Xbox with the hardcoded
  VI dump defaults; all 5 frame pairs written without console-side file management. Logs and BMPs
  collected from the correct LocalState (`Q:\Users\UserMgr2\...\Gopher64.UWP.Dev_...\LocalState`).
- **Real Xbox caps, first ever (from `gopher64-mesa.log`, now working end to end):**
  `G64-DZN-CAPS: "SraKmd_arden" warp=0 fl=0xb000 sm=0x64 uma=1 ccuma=1 heap_tier=2
  typed_uav_load_ext=1 wave=64-64 native16=0 view_inst_tier=0 cast_fully_typed=1
  enhanced_barriers=0 relaxed_casting=0 unrestricted_pitch=0`. Consequences:
  - `legacycaps` parity is wrong in one dimension: it clears `CastingFullyTypedFormatSupported`,
    but the Xbox reports **1**. A future PC-parity fix must not clear that cap.
  - PC parity also never matched the shader model (`0x64` here vs `0x68` PC) or wave size
    (64 vs 32); `DZN_G64_MAX_SHADER_MODEL=0x64` remains an available A/B.
  - `G64-DZN-FIX: DZN_G64_DISABLE_FIX=""` confirms the fixes-active default on console.
  - `raw16=1 raw8=1`, `R-02 ok`, 60 VI/s, zero `G64-DZN-WARN`.
- **BMP decision tree (doc 23 §8):**
  - `rdram`: Xbox frame 600 `fnv=0x06d7005d` is **bit-identical** to the PC reference frame 300
    (same origin/VI register phase). **Stage A (RDP into RDRAM) is correct on Xbox** — this also
    kills the 8.1 narrow-storage/sm/wave miscompile hypotheses for this scene.
  - `scanout`: adjacent-pixel horizontal diff is 18.4 (f600) / 20.6 (f1800) vs 111.1 for raw
    RDRAM and 11.0 for the PC scanout reference: the VI output images are **horizontally
    smooth, i.e. clean**. A row-scrambled image would score at RDRAM levels.
  - Screen: still distorted (user observation, consistent with all prior screenshots).
  - **Conclusion: branch 8.3 — the corruption enters after `scanout`, in the final blit of
    `scale_image`, the swapchain copy, or the WSI present.**
- **Pending discriminator (needs the user's eyes on the TV):** is the always-on FPS OSD text
  clean while the game image is scrambled? Clean OSD → the `scale_image` blit SRV (UNORM
  MUTABLE → TYPELESS) is at fault; scrambled OSD → the Dozen WSI swapchain copy/present.
- **Answered (user, same evening): the OSD is clean** ("fps 30 / VI/S 60" reads normally) while
  the game image around it is distorted. Per doc 23 §8.3, the culprit is the final blit of
  `scale_image` — the Vulkan blit pass sampling the VI output image — not the swapchain copy
  or present. The 30 FPS / 60 VI/s split is normal SM64 behaviour (game logic 30 fps, VI 60 Hz).
- Doc 23 §4 parity table updated with the measured caps; status header records the 8.3 finding.

## 2026-11-24 - YODA: PC sm-0x64 repro crashed on invalid DXIL; startVertexLocation root cause

- The PC repro attempt (`env.txt`: `DZN_DEBUG=legacycaps` + `DZN_G64_MAX_SHADER_MODEL=0x64`) crashed
  at the first blit pipeline: the DXIL 1.9 validator rejected
  `Opcode StartVertexLocation not valid in shader model vs_6_4` — pipeline creation failed,
  Granite `__debugbreak()` in `build_graphics_pipeline`.
- **Root cause (Mesa fork):** `dzn_pipeline.c` chose
  `first_vertex_and_base_instance_mode = Native` purely from
  `options21.ExtendedCommandInfoSupported`, ignoring the effective shader model. The native
  opcodes `dx.op.startVertexLocation/startInstanceLocation` require DXIL 1.5 (SM 6.5+).
  At the console's `sm=0x64` the generated blit vertex shader was **invalid DXIL**.
- **Why this fits every Xbox symptom:** retail GameOS does not run the DXIL validator (all
  pipelines log `success: yes`), so the console AMD compiler silently consumed invalid vs_6_4
  DXIL for the one pipeline whose math depends on the opcode (the blit's fullscreen-vertex UV
  mapping) → deterministic per-scanline scrambling. Compute (RDP) and fragment-only paths
  stayed correct (rdram/scanout bit-proven), the OSD stayed clean, and NVIDIA PC at 0x68 never
  hit it because its runtime validated at a shader model where the opcode is legal.
- **Fix (mesa fork `fd37265269e`):** use `DXIL_SPIRV_SYSVAL_TYPE_NATIVE` only when
  `ExtendedCommandInfoSupported && shader_model >= 6.5`; otherwise `RUNTIME_DATA`
  (first_vertex via the sysvals root CBV, valid at any SM). `G64-DZN-CAPS` now also logs
  `ext_cmd_info=` so the console's OPTIONS21 value gets measured next run. This also makes a
  PC sm-0x64 run exercise the same runtime-data path the console uses.
- Untested: rebuild in flight. PC test (`legacycaps` + `0x64` clamp) should now boot without the
  validator crash; the Xbox run with the new DLL is the decisive test of the distortion.

## 2026-11-24 - YODA: ext_cmd_info measured — console always used RuntimeData; SM fix was real but not the console cause; legacycaps now matches measured caps

- Both runs came back (new DLL `86DF9541...`, sm-6.5 gate + `ext_cmd_info` logging):
  - **PC (`legacycaps` + `0x64`):** boots cleanly, **no validator crash, image correct** after a
    minute of play. The gate works and the RuntimeData sysval path is fine on NVIDIA at 6.4.
  - **Xbox:** still distorted. `G64-DZN-CAPS` now shows the console's OPTIONS21:
    **`ext_cmd_info=0`** — the console never had ExtendedCommandInfo, so it was **always** on
    the RuntimeData path. The startVertexLocation fix was a genuine Mesa bug (native opcodes
    under a clamped SM) but could not have caused the console distortion: the invalid-opcode
    DXIL scenario is dead for Xbox.
- **Parity status after these runs:** PC (sm clamped 0x64, RuntimeData sysvals, legacycaps) and
  the console now execute the same blit shader source, same DXIL version, same sysval mode, and
  the same TYPELESS scale_image (relaxed_casting=0 both sides). PC renders clean; console
  scrambles. The one remaining cap difference in this path was `cast_fully_typed`
  (console 1, PC parity was clearing it to 0).
- **Mesa fork `ff24bca`:** `legacycaps` now matches the measured console caps exactly — clears
  only `enhanced_barriers`, `relaxed_casting`, `unrestricted_pitch`; keeps
  `CastingFullyTypedFormatSupported=1`. If the next PC run (env unchanged: `legacycaps` +
  `0x64`) distorts, we have a local repro of the console bug; if it stays clean, the
  difference is console-runtime/hardware behavior (AMD sampler/DCC/swizzle on a TYPELESS
  SRV) and the next step is SRV-descriptor instrumentation in `dzn_image_view`.

## 2026-11-24 - YODA: exact-cap parity still clean on PC; next hypothesis — TYPELESS mutable image sampling on the console

- User's PC run with the exact-parity DLL (`21A41AC6...`: legacycaps keeps
  `cast_fully_typed=1`, clamps sm 0x64, RuntimeData sysvals): **image correct**. Caps 1:1 with
  the console do not reproduce the distortion on NVIDIA.
- Sharpened hypothesis: in a console frame, every sampling that works (the OSD message image) is
  a **non-mutable** image; the only **sampled TYPELESS-mutable** image is `scale_image`, created
  TYPELESS solely because `dzn_image.c` ignores `CastingFullyTypedFormatSupported=1` (the
  console reports 1). RTV writes and copies of that image are proven correct; only its SRV
  sampling scrambles. Retail-Xbox DCC/swizzle handling of TYPELESS resources is the suspect.
- **Mesa fork `1392d29`:** keep MUTABLE images fully-typed when
  `CastingFullyTypedFormatSupported` (skip the TYPELESS promotion). Console and PC-legacycaps
  take the new path; desktop PC (relaxed_casting=1) is unchanged.
- Built DLL `9CD131D148F937CE7B4AFDDAADDC9AB34C01D9C1B3FD6D0943D9F18EB1905C6F`
  (previous backed up as `vulkan_dzn.21A41AC6.bak`); MSIX
  `gopher64-uwp_0.2519.1308.46622_x64.msix`, 0 errors, audit ok.
- Test order: PC first (validates the fully-typed MUTABLE path on NVIDIA), then the Xbox run —
  if the console image is fixed, the distortion is closed as "retail Xbox mis-samples TYPELESS
  mutable images; use fully-typed resources when the runtime advertises the casting cap".

## 2026-11-24 - YODA: end of day — fully-typed MUTABLE did not fix the console; evidence pack saved for the Opus review

- User's final runs: PC clean as expected; **Xbox still distorted with Dozen `9CD131D1...`**
  (fully-typed `scale_image` active on console, verified by the log sha). The TYPELESS-mutable
  hypothesis is dead: the console scrambles a fully-typed, RTV-rendered, SRV-sampled UNORM
  image while its OSD (uploaded image, same render pass) stays clean.
- **Evidence pack saved to `docs/xbox-port/evidence/`** for the user's Opus (W11-4NSYSB4)
  review: PC and Xbox same-frame `rdram`/`scanout` BMP pairs (`9CD131D1` runs), the console
  caps log, and `2026-11-24-distortion-analysis.md` with the full ruled-out list and remaining
  suspects.
- **Remaining suspects after today:** (1) the console AMD backend compiling the blit pipeline
  DXIL (vs_6_4 + RuntimeData `first_vertex` CBV read) differently from NVIDIA — the OSD draw and
  the blit differ only in vertex math source and sampled-image history; (2) console
  sampler/DCC behaviour on an image rendered (RTV) this frame vs an uploaded one — the copy
  readback sees the content correctly either way.
- **Planned next step (2026-11-25):** dump the blit DXIL on PC and console
  (`DZN_DEBUG=...,dxil` + `MESA_LOG_FILE`, both already wired through `mesa_loge`) and diff. If
  identical, rewrite the blit vertex shader (repo-owned `parallel-rdp/spirv*.hpp`) to avoid
  `gl_VertexIndex` / vertex-index math, or replace the blit draw with a copy-based present path.
- **Mesa fork state (local, not pushed, `gopher64/dzn-xbox`):** `c0ea943b3b1` (pushed) +
  `256d4a0da1b` (FIX log) + `795513ef78c` (mesa_loge diagnostics) + `fd37265269e` (SM 6.5 gate
  + `ext_cmd_info` log) + `ff24bca` (legacycaps matches measured caps) + `1392d29`
  (fully-typed MUTABLE). All six are genuine upstreaming candidates; the proposal text follows
  once the distortion is closed.
- gopher64 `uwp/main` state: all of today's commits are local and unpushed (agent rule: no
  push without approval).
- Stopping here per the user; the console hand-off for tomorrow is in
  `evidence/2026-11-24-distortion-analysis.md` + this journal.

## 2026-11-24 - W11-4NSYSB4: OpenCode subagents and model guide

- On request, I mirrored the `../NYKRA_Before` setup (`.opencode/agents/` plus a model guide) for this port.
- Six V2 subagents, each with a fixed model and permission rules:
  - `g64-scout`, `g64-log-reader`, `g64-fidelity`, `g64-researcher` on `deepseek-v4.1-flash`;
  - `g64-builder`, `g64-scribe` on `glm-5.3-flash`.
- None of them writes port code:
  - The builder's permission rules deny commit, push, `Add-AppxPackage`, `Start-Process` and
    `gopher64*.exe`.
  - The scribe can edit only `memory-handoff.md`, `handoff-archive/` and the roadmap checklist.
- Added doc 24, which covers:
  - the quota rules, the role-to-model table (main agent `glm-5.3`), and when to hand a problem to
    a Claude session;
  - the per-step routine, a session prompt to paste, and how to re-check prices.
- `AGENTS.md` now has an OpenCode section and the W11-4NSYSB4 no-launch rule. The README indexes
  doc 24.
- Verification:
  - All six frontmatters parse as YAML: mode, model, steps and permission rules.
  - The schema follows `opencode.ai/docs/agents` (V2: `permissions` list, `shell` action).
  - Not verified: that OpenCode 2.4.1 loads them. There is no headless `agent list` subcommand,
    and the TUI was not started.
- Prices and caps were copied from NYKRA's 2026-11-24 guide. The live `go/v1/models` fetch was
  blocked in this session.
- No change to the YODA/Xbox state: `origin/uwp/main` had no new results since `8577b46`.

## 2026-11-26 - W11-4NSYSB4: review of the 11-24 evidence; present-copy test/workaround for the Xbox distortion

- **Git:** `git pull` (repo has `pull.rebase=true`) stopped on a `memory-handoff.md` conflict while
  replaying the local doc-24 commit onto the 16 YODA commits. Both sides only appended entries;
  kept both (YODA first). Result: doc-24 commit is `1db5087` on top of `e128244`. Only an
  unpushed local commit was rewritten; `uwp/main` was never force-pushed.
- **Review of the 11-24 evidence (new finding):** remaining suspect (1) in
  `evidence/2026-11-24-distortion-analysis.md` ("the blit vertex shader compiles differently on
  the console") is very unlikely: in `render_frame` (`parallel-rdp/interface.cpp`) the FPS OSD and
  the game image are drawn with the **same program** (same vertex + fragment SPIR-V, same
  `NearestClamp` sampler, same `draw(3)`). A miscompiled blit VS would scramble the OSD too.
  The DXIL dump/diff planned for 11-25 is therefore unlikely to show anything.
- **What actually differs** (from `rdp_device.cpp` `scanout` / `scanout_async_buffer`):
  - BMP readback (correct on Xbox): scale_image RTV -> `TRANSFER_SRC` -> copy.
  - OSD (correct on Xbox): upload -> `COPY_DEST` -> SRV, sampled.
  - Game (scrambled on Xbox): scale_image RTV -> `SHADER_READ_ONLY` -> SRV, sampled.
  With legacy barriers (`enhanced_barriers=0`) Dozen maps that transition to
  `RENDER_TARGET -> ALL_SHADER_RESOURCE` (`dzn_image.c` `dzn_image_layout_to_state`). Hypothesis:
  RT compression/DCC or colour-cache state is not resolved on that transition on the console's
  AMD GPU (NVIDIA tolerates it). Not verified: Dozen's legacy barrier batching in
  `dzn_cmd_buffer.c` was not read.
- **Change (D-07):** `g64_uwp_present_copy` in `uwp/compat/g64_diag.cpp`, called from a 4-line
  gated hook right after `processor->scanout(options)` in `render_frame`. It copies the VI output
  into a fresh `SAMPLED|TRANSFER_DST` image (same history as the OSD: copy -> SRV) and the blit
  samples the copy. The VI image is returned to `SHADER_READ_ONLY` afterwards because the next
  scanout samples it as the previous frame. **Default on**; `G64_PRESENT_COPY=0` in `env.txt`
  turns it off for A/B. Logs `present-copy: on|off` once. Cost: one 640x480 copy per frame.
  Doc 00 inventory row for `interface.cpp` updated. fidelity-reviewer: PASS (+4 lines in one
  already-inventoried upstream file).
- **Not built here:** this machine currently has no VS UWP C++ tools / SDL deps in `out/`
  (`build.ps1` stops at "No supported Visual Studio install with the UWP C++ tools"), the scoop
  LLVM `current` junction is broken (clang-cl only under the versioned dir), and a clang-cl
  `-fsyntax-only` check of `g64_diag.cpp` died with "out of memory" (~0.5 GB free commit).
  API use was checked by hand against Granite headers (`ImageCreateInfo::immutable_2d_image`,
  `copy_image(dst, src)`, `image_barrier`, `get_format`, `VK_PIPELINE_STAGE_NONE`).
- **Next on YODA (user):**
  1. Pull, `scripts/uwp/build-host.ps1 -Configuration Release -SkipDependencies` (first compile
     of this code; fix any compile error before anything else).
  2. PC F5 (empty `env.txt`): host log shows `present-copy: on`, image correct, 60 fps.
  3. Xbox F5: **if the image is clean, the distortion is closed** as "console mis-samples an
     RTV-written image after RTV->SRV under legacy barriers"; the workaround stays and the Dozen
     barrier path becomes the upstreaming investigation. If still scrambled, the transition
     hypothesis is dead too: write down the result and next look at the VI image's
     `blend_previous_frame` path / DXIL dump.
- Session brief and paste-ready prompt for the YODA OpenCode (GLM) run of the steps above:
  `docs/xbox-port/prompts/2026-11-26-yoda-present-copy-test.md`.

## 2026-12-03 - YODA: live HTTP probe server + blit/VI diagnostic matrix built (D-07)

- **Rule clarification (user-approved):** the Xbox restriction forbids agent-driven deployment,
  installation, or launching via scripts. Only the user deploys/launches via VS F5. Once the user
  confirms the app is running on the Xbox, the agent may connect to the app's local HTTP probe
  (`$env:GOPHER64_XBOX_PROBE_URL`, never hardcoded or committed) to inspect logs, memory/pipeline
  state, run GPU micro-probes, and toggle live diagnostic modes. Updated `CLAUDE.md`, `AGENTS.md`,
  and this journal's header.
- **Live HTTP probe (`uwp/host/probe_server.h/.cpp`, `uwp/compat/g64_diag.h/.cpp`, D-07):**
  - Lightweight Winsock2 HTTP server on TCP port `8765` (uses already-linked `ws2_32.lib`; added
    `privateNetworkClientServer` capability to `uwp/Package.appxmanifest.in`; started in
    `uwp/host/main.cpp` with `MemoryManager` telemetry).
  - Routes: `GET /status` (host + core telemetry, VI regs, `scale_image` metadata, viewport, RAM
    usage), `GET /logs?file=host|mesa&tail=N&since=BYTE`, `GET /mem?offset=0x..&len=N`,
    `GET /analyze?stage=rdram|scanout|blit_src|post_blit` (JSON stats: FNV-1a, `h_diff_avg`,
    `v_diff_avg`, sample rows), `GET /dump?stage=...` (24-bit BMP),
    `POST /mode?blit=0..4&blend=0|1&vi_disable=...&osd=0|1` (live switching without rebuild:
    `0=direct`, `1=present-copy` [default], `2=CPU-uploaded 640x480 test pattern`,
    `3=staging-buffer roundtrip`, `4=LinearClamp`), `POST /probe?test=rtv_to_srv|r02` (isolated
    640x480 `uploaded -> src_rt (RTV->SRV) -> dst_rt` GPU micro-probe).
  - Emulator-thread work runs via a 1-slot synchronized request queue in `g64_uwp_probe_tick`
    (`parallel-rdp/interface.cpp`, gated `GOPHER64_UWP` hook; doc 00 inventory updated).
- **Build & checks (YODA):**
  - `scripts/uwp/build-host.ps1 -Configuration Release -SkipDependencies`: **PASS** (0 errors),
    MSIX `gopher64-uwp_0.2528.1162.21193_x64.msix`, packaged `vulkan_dzn.dll` SHA-256
    `9CD131D148F937CE7B4AFDDAADDC9AB34C01D9C1B3FD6D0943D9F18EB1905C6F`. Also first successful
    compile of commit `8a1cadf`'s `g64_uwp_present_copy`.
  - `g64-fidelity`: **PASS** (missing `// UWP-PORT:` markers on two new `#ifdef GOPHER64_UWP`
    blocks in `interface.cpp` were added right after).
- **Untested:** runtime HTTP probe on PC (`127.0.0.1:8765`) and Xbox (`<console-ip>:8765`), and
  the `present-copy` + `rtv_to_srv` GPU tests.
- **Client CLI + skill added:** `scripts/uwp/probe.ps1` (subcommands `status`, `logs`, `analyze`,
  `dump`, `mode`, `probe`, `mem`, plus `matrix` for a single-command sweep of `r02`, `rtv_to_srv`,
  and blit modes `0..4`) and `.opencode/skills/g64-live-probe/SKILL.md` (auto-discovered by
  OpenCode). PowerShell parser syntax check PASS.
- **Next:** user runs Release F5 on PC (validate probe endpoints locally) or straight to Xbox F5,
  then tells the agent it is running so the agent can execute the live diagnostic matrix.

## 2026-12-03 - YODA: live Xbox probe RE-LOCATES distortion to Stage A (RDP compute -> RDRAM); Stage-A micro-probes added

- **Live Xbox run (user F5, package `0.2528.1211.34880`, `SraKmd_arden`, Dozen `9CD131D1`):**
  - HTTP probe connected on port `8765` on the first try; `status`, `logs` (`host` + `mesa`),
    `probe`, `analyze`, `dump`, and `mem` all worked live at 60.0 fps / 60.0 vi/s (671/5120 MB RAM).
  - **2026-11-24 branch 8.3 ("blit only") was a false negative:** inspecting the saved
    `docs/xbox-port/evidence/2026-11-24-xbox-f600-rdram.bmp` and `-scanout.bmp` as images revealed
    both were **all-black frames** (`fnv=0x06d7005d`, matching PC's all-black frame 300), and
    low `h_diff_avg` masked horizontal smearing.
  - **What the live probe proved on real Xbox pixels:**
    1. **Blit / Swapchain / `RTV -> SRV` are 100% clean:** `rtv_to_srv` micro-probe (640x480
       `uploaded -> src_rt (RTV->SRV) -> dst_rt`) **PASSED with 0/307,200 mismatches**;
       `r02` **PASSED**; `blit_src` == `post_blit` == `scanout`.
    2. **VI (`aa, scale, serrate, dither, divot, gamma`) is innocent:** `vi_disable=all` live
       (`same-scanout-vidis.png`) still shows the exact same diagonal stripes.
    3. **Corruption is already inside `RDRAM` (Stage A — RDP compute -> RDRAM):**
       `xbox-rdram.png` (320x237 RGBA5551 CPU readback) already has colored horizontal bands with
       diagonal stripes of exact **3-pixel / 6-byte period** (e.g. `0x0724 0x0724 0xffe4 0xffe5
       0xffae 0xffae` at `0x39F480`), and `same-scanout.png` already has the ~16 repeating
       vertical columns in the copyright banner.
- **Implication:** the same binary + Dozen `9CD131D1` (`no16bit,nobindless`, `sm=0x64`,
  `SUBGROUP=0`, `SMALL_TYPES=0`) produces clean Mario RDRAM on PC (`wave=32-32`) vs scrambled
  RDRAM on Xbox (`wave=64-64`, `fl=0xb000`, `uma=1 ccuma=1`).
- **Probe improvements (`uwp/compat/g64_diag.cpp`, `uwp/compat/g64_probe_shaders.h`,
  `scripts/uwp/probe.ps1`, `.opencode/skills/g64-live-probe/SKILL.md`):**
  - Reverted default `blit_mode` to `0` (direct; `rtv_to_srv` proven clean, no wasted copy).
  - Added two precompiled SPIR-V Stage-A GPU micro-probes (`glslang.exe`):
    - `POST /probe?test=ssbo16` (`storage_test.comp`: 8-bit & 16-bit SSBO read/write + barrier
      across 64 threads, testing Dozen `lower_int16` on AMD `wave=64-64`).
    - `POST /probe?test=shared32` (`local_size_x=32` + `shared uint s[32]` + `barrier()`,
      matching `tile_binning_combined.comp` on AMD `wave=64-64`).
  - Added `-Png` switch to `probe.ps1 dump` and wired `ssbo16` + `shared32` into `probe.ps1 matrix`.
- **Evidence doc corrected:** added "Correction 2026-12-03" section to
  `docs/xbox-port/evidence/2026-11-24-distortion-analysis.md`.
- **Untested:** `ssbo16` and `shared32` on Xbox (`build-host.ps1` + user F5 next).
- **Live Xbox run #2 (user F5, package `0.2528.1228.28896` -> `0.2528.1231.58930`, `SraKmd_arden`, Dozen `9CD131D1`):**
  - `shared32`: **PASS (0/256 mismatches)** on Xbox AMD `wave=64-64`.
  - `ssbo16` (`storage_test.comp`, 8/16-bit SSBO via Dozen `lower_int16`): **FAIL — all zeros**
    (`bytes: 63/64`, `halves: 64/64`, `results: 64/64`) even after fixing `run_ssbo16_probe`
    (`a4eaf4e`) to use cache-clean `BufferDomain::Device` + `fill_buffer` + `copy_buffer` to
    `CachedHost` (same pattern as `R-02`). Compute PSO compiled cleanly (`success: yes`, 11.9 ms),
    zero Mesa errors.
  - Meanwhile, on PC (RTX 4070 SUPER), `dozen-storage.tests.ps1` with the exact same
    `storage_test.comp`, same DLL `9CD131D1`, `DZN_DEBUG=no16bit,nobindless,legacycaps` and
    `DZN_G64_MAX_SHADER_MODEL=0x64` **PASSED** (64/64).
  - **Next (10-second sanity check):** run PC Local Machine F5 and call `probe.ps1 probe -Test ssbo16`
    on `127.0.0.1:8765` to confirm `run_ssbo16_probe` passes on PC (proving a 16-line Xbox-only
    repro of `lower_int16` / `atomicBinOp` / `coherent` failure).
- **Live Xbox run #3 (canary + `ssbo32_atomic` + `ssbo16_plain`, `f0ef629`, `SraKmd_arden`) -> ROOT CAUSE PROVEN:**
  - `ssbo16`: `results[0] == 0xca000000` (shader **executed** and 32-bit `rawBufferStore` worked),
    while `bytes[]` and `halves[]` remained all zeros.
  - `ssbo32_atomic` (pure 32-bit `atomicAnd`/`atomicOr`, no `lower_int16`) and `ssbo16_plain`
    (non-coherent `uint16_t` SSBO): **both 64/64 zeros**. `shared32` (`rawBufferStore`): **PASS 256/256**.
  - **Root cause (upstream Mesa DXIL bug in `../mesa-uwp/src/microsoft/compiler/dxil_function.c`):**
    lines 37 and 77 declared `dx.op.atomicBinOp` and `dx.op.atomicCompareExchange` with
    `DXIL_ATTR_KIND_READ_NONE` (LLVM `readnone` = pure, zero memory side effects). NVIDIA ignores
    this, but Xbox's AMD RDNA2 LLVM DXIL compiler dead-code-eliminated every `atomicBinOp` /
    `atomicCompareExchange` with an unused return value — silently dropping every 8/16-bit SSBO
    store (`lower_int16` -> `atomicAnd`+`atomicOr`) in `parallel-rdp`!
  - **Fix (`../mesa-uwp` `gopher64/dzn-xbox` commit `0dba19b733d`, local, not pushed):**
    changed both attributes from `DXIL_ATTR_KIND_READ_NONE` to `DXIL_ATTR_KIND_NONE` (emits only
    `nounwind`, matching `bufferStore`/`rawBufferStore`/`textureStore`).
  - **Build & PC check:** `vulkan_dzn.dll` rebuilt, SHA-256
    `282DC5F2966A2EDCD2D43F7555D6668A56DD3C4F2B0ADEED1CB41EDF237CB98A` (+ `.pdb`); previous backed
    up as `out/uwp-dozen/vulkan_dzn.9CD131D1.bak`. PC `dozen-storage.tests.ps1`
    (`no16bit,nobindless,legacycaps`, `sm=0x64`) **PASS**. MSIX rebuild in flight.
  - **Untested:** Xbox F5 with `282DC5F2...` (decisive test of both the micro-probes and SM64 TV image).
- **Live Xbox run #4 (user F5, `0.2528.1262.53454`, Dozen `282DC5F2...`):**
  - `282DC5F2...` loaded; `R-02 ok`; frames 1-60 ran.
  - **Major confirmation:** compute pipelines `4f75a9cbbadf3f72` (4.94 s) and `0b13c7c0d40fe4b9`
    (5.03 s) now took ~5 s each to compile instead of ~0.5 s — proving AMD LLVM is no longer
    dead-code-eliminating the `ubershader` body after removing `readnone` from `atomicBinOp`.
  - **New blocker:** immediately after `0b13c7c0d40fe4b9` (`ubershader`) compiled and dispatched
    at frame 61, D3D12 hit `D3D12: Removing Device.` -> `Failed to wait for timeline semaphore!` ->
    `__debugbreak()` in `Vulkan::FenceHolder::wait`.
  - **Next:** run `ssbo16` + `ssbo32_atomic` + `ssbo16_plain` at `rdp_init` (right after `R-02`,
    before `ubershader` dispatches) to separate "atomicBinOp itself faults on Xbox" from
    "`ubershader` TDR/fault", and test `PARALLEL_RDP_UBERSHADER=0` if the micro-probes pass.
- **Live Xbox run #5 (user F5, `0.2528.1268.40888`, `842706d`, Dozen `282DC5F2...`, `G64_UBERSHADER=0`) -> DISTORTION CLOSED:**
  - All startup GPU probes **PASSED with 0 mismatches** on retail Xbox (`SraKmd_arden`):
    - `R-02 cpu-write visibility: ok (16384 words)`
    - `startup-probe ssbo32_atomic: pass=true (0/64)`
    - `startup-probe ssbo16_plain: pass=true (0/64)`
    - `startup-probe ssbo16: pass=true (bytes 0/64, halves 0/64, results 0/64)`
  - `Overriding ubershader = 0`: split `rasterizer` + `depth_blend` pipelines compiled cleanly
    and ran with zero `D3D12: Removing Device.` errors at steady **60.0 fps / 60.0 vi/s**
    (`frames=3194`, RAM `669.4 / 5120.0 MB`).
  - Live `scanout` dump (`out/probe/xbox-fixed-scanout.png`) and user eyes on TV confirm
    **pixel-perfect Super Mario 64** (`SELECT FILE` screen crisp and clean, zero distortion).
  - **Pushed (user-approved):** `marcelofrau/gopher64` `uwp/main` and `marcelofrau/mesa-uwp`
    `gopher64/dzn-xbox` (`0dba19b733d`) both pushed.
  - **Next open issue (for next session):** ~500-800 ms input lag on Xbox (not noticed on PC).
    User confirmed audio and video stay in sync when pressing Jump (both lag ~500-800 ms together),
    which points to the **input polling path** (SDL3 WGI / `SDL_PumpEvents` / controller polling on
    Xbox) rather than the swapchain present queue or TV post-processing.
  - **Pending cleanup:** remove temporary triage hooks (`G64_VI_DUMP_FRAMES`, `present-copy`,
    startup probes) once gameplay QA across reference games completes.

## 2026-12-04 - W11-4NSYSB4: build toolchain check, input-lag code review, GUI groundwork research

- **Toolchain on this machine:** VS Build Tools 2026 (18.12) has the UWP C++ tools (`lib\x64\store`
  present), but registers `Microsoft.VisualStudio.ComponentGroup.UWP.VC.BuildTools`, not
  `ComponentGroup.UWP.VC`, so `Get-UwpVisualStudio` rejected it. Fixed in `scripts/uwp/common.ps1`
  (accepts either). Also fixed `build-host.ps1` passing `-Configuration` to `build-deps.ps1`, whose
  parameter is `-Config` (only hit without `-SkipDependencies`). Commit `8c494e1`.
  - clang-cl is in scoop `llvm\23.1.5\bin`; the scoop `current` junction is missing, so it is not on
    PATH (prepend it per session, or `scoop reset llvm`). rustc 1.99.1 reports LLVM 23.1.1.
  - **Still blocked:** `build-deps.ps1` refuses because `../SDL3-uwp` has a local deletion of
    `CLAUDE.md` (not touched; waiting for the user). No `out/uwp-dozen/` here: the MSIX needs the
    `282DC5F2...` `vulkan_dzn.dll` + `dxil.dll` copied from YODA or a local mesa-uwp build.
  - Removed a stale `.git/index.lock` (12:03, no live git process except fsmonitor daemons).
- **Input lag (~500-800 ms on Xbox) - code review only, nothing tested:**
  - The 12-03 inference "audio and video lag together, so it is input polling" does not hold: over
    HDMI the TV delays audio to match its own video processing, so a TV outside Game mode/ALLM
    delays both equally.
  - App-side bounds (verified in code): `SDL_PumpEvents` runs once per frame from Granite
    `begin_frame` (`parallel-rdp/wsi_platform.cpp` `poll_input`) on the same thread as emulation;
    `input::get` reads SDL state directly; Mailbox -> `Present1(0,0)`, Dozen caps at 2 images,
    Granite 2 frame contexts (~50-100 ms total, inferred); audio ring capped at 8 frames
    (`src/ui/audio.rs`) + XAudio2 4x512 (~200 ms worst case, same as PC).
  - Side bug: `src/ui/uwp/audio.rs` `SDL_SetAudioStreamGetCallback` is a no-op, so upstream's
    underrun path that lowers the frequency ratio never runs on UWP; the ring likely sits at its cap.
  - Ranked: (1) TV/HDMI processing - likely; (2) input reaching SDL late (WGI vs XInput ownership
    on Xbox, `SDL_windows_gaming_input.c` skips Xbox pads when XInput is enabled) - possible;
    (3) swapchain depth and (4) audio pacing - unlikely as main cause.
  - **Next Xbox session:** (a) no-code: headset on the controller 3.5 mm jack vs TV audio, TV Game
    mode, Xbox "Allow auto low-latency mode", compare dashboard cursor lag; (b) build with gamepad
    driver/path logging in `auto_bind_player_one`, an `input_echo` probe mode (OSD message + click
    on A edge), and press-to-present ms (QPC at A edge -> next `end_frame`); (c) add present-block
    ms and audio ring ms to `/status`. Fix candidate if input is late: `SDL_HINT_XINPUT_ENABLED=0`.
- **GUI groundwork:** the host already has an ImGui/D3D11 status screen, FileOpenPicker (copies ROM
  to LocalState staging) and a shell -> game -> shell loop (`uwp/host/main.cpp`). SM64 running on
  Xbox after that screen means the D3D11 -> Dozen hand-over (Q-06) works in that direction; the
  return to the shell after a game is not recorded as seen on Xbox.
  - Ymir research (`../Ymir` `uwp/main`): reuse the ideas of `layout` (1920x1080 canvas + safe
    area), `theme.toml` manifest with profile override, declarative overlay rows, background game
    scan with cache, and `...FromApp` file helpers (`broadFileSystemAccess` + `removableStorage`).
    Reading games in place from E:\ is unproven even in Ymir. Ymir draws shell and game in one
    D3D12 stack, so its in-game overlay does not transfer: gopher64's in-game pause menu must be
    drawn inside Vulkan (07 section 3). Xbox pitfalls: `SDL_SetCursor` throws (use
    `ImGuiConfigFlags_NoMouseCursorChange`), picker `SuggestedStartLocation` throws, set
    `SDL_SetRenderVSync`.

## 2026-12-04 - W11-4NSYSB4: P5 shell first slice (concept layout, spinning N boot) - built, not run on PC/Xbox

- **User decisions (this session, recorded in doc 20 section 8a):** layout = `docs/assets/concept-design.png`
  (different from Ymir on purpose); real N64 "N" logo spinning (user accepted the trademark risk);
  Netplay item kept but disabled; covers from `LocalState\covers\<rom name>.png` else a procedural tile;
  boot = fade in, N spins, cross-fade to the big gopher logo, GUI fades in, mascot + wordmark slide
  into the sidebar, then menu and tiles appear.
- **Code (all port-owned):** `uwp/shell/{logo3d,library,shell}.{h,cpp}`; `uwp/host/main.cpp` now runs
  the shell instead of the status window (Browse = FolderPicker, Open = existing FileOpenPicker, tile =
  `CopyFileFromAppW` into staging, Quit exits; `NoMouseCursorChange`, `SDL_SetRenderVSync`); the
  vcxproj deploys `docs/assets/exported/**` + `ChiKareGo2.ttf` under `shell\` via `Link` (verified in
  the generated `.build.appxrecipe`). The picker's staged copy now keeps the ROM extension: the core
  chooses the zip/7z loader by extension (`src/device.rs:244`), so `.zip`/`.7z` picks never loaded before.
- **Fixed:** `prepare-host.ps1` found the dev certificate through `cmake --system-information`, which
  test-compiles and fails inside the UWP MSBuild env (`RoInitialize` unresolved); now uses `cmake -P`.
- **Checks on this machine:** `build-deps.ps1` PASS (after restoring `../SDL3-uwp/CLAUDE.md`, user
  approved); `scripts/uwp/build.ps1 -SkipDependencies` (Rust UWP staticlib) PASS; MSBuild
  `/t:Build /p:GenerateAppxPackageOnBuild=false` with a dummy Dozen dir links `gopher64-uwp.exe`
  (no MSIX made; dummy recipe deleted). `scripts/uwp/shell-preview.ps1` renders the real shell on a CPU
  rasteriser with a simulated clock: boot frames and the final grid match the concept; initial gamepad
  focus lands on the first tile (yellow ring).
  - `ImGui::SetKeyboardFocusHere` must not be used for nav focus here: it submits a tabbing request
    with `ImGuiNavMoveFlags_Activate`, i.e. it can press the item (launch a game). The shell uses
    `SetFocusID` on the item instead.
  - Desktop SDL3 from `../SDL3-uwp` does not build for Win32 (`#endif without #if` in
    `src/thread/windows/SDL_sysmutex.c` and `SDL_syssem.c`); the preview therefore fakes the 9 SDL
    calls the shell uses and decodes PNGs with WIC.
- **Not done / untested:** no PC or Xbox run of the shell yet (needs the real Dozen DLLs in
  `out/uwp-dozen/` here, or build on YODA). Settings/Input/Cheats are placeholder pages. Library is
  rescanned every time the shell starts (no cache). Reading ROM folders on E:\ through
  `FindFirstFileExFromAppW` is unproven on the console (Ymir has not proven it either); the fallback is
  Open (picker copy). Font licence of `ChiKareGo2.ttf` not checked. The legacy `uwp/CMakeLists.txt`
  was not updated with the shell sources.
- **Next (user):** copy `vulkan_dzn.dll` `282DC5F2...` + `dxil.dll` from YODA into `out/uwp-dozen/`
  (or pull on YODA), `scripts/uwp/build-host.ps1 -Configuration Release -SkipDependencies`, F5 on PC
  then Xbox; check the boot animation, Browse on a USB folder, launching from a tile, and the return to
  the shell after a game (shell -> game -> shell on Xbox is still unrecorded).

## 2026-12-04 - W11-4NSYSB4: shell second slice - in-app file browser (Tela orange) + Settings/Input pages

- **User asks:** embedded file browser instead of the UWP picker, with Papirus-style icons; Papirus was
  not found in `../Ymir` (it has no embedded browser either), so the user chose the
  [Tela icon theme](https://github.com/vinceliuice/Tela-icon-theme), orange. Plus settings menus for
  everything gopher64 allows.
- **Browser** (`uwp/shell/shell.cpp` `open_browser`/`browse_to`/`draw_browser`, `library.cpp`
  `list_drives`/`list_directory`): root = LocalState + listable drives + "Windows file picker..."
  fallback; folders then ROMs; Browse adds the folder to the library, Open/tile launch stage the ROM.
  The host's FolderPicker code was removed (Browse no longer needs it).
- **Icons:** 9 PNGs in `docs/assets/tela/` (Tela commit `a1fffc5bfab7`, GPL-3.0, `#5294e2` ->
  `#ff9800`, rasterised with `resvg`; provenance in `docs/assets/tela/README.md`), packaged under
  `shell\browser\`.
- **Settings/Input pages:** declarative rows, upstream labels; new port-owned C ABI
  `gopher64_uwp_config_get_int`/`set_int` (`src/ui/uwp/entry.rs`, helpers in
  `src/ui/uwp/config_json.rs`) reads/writes one bool/int by JSON pointer and only writes when the
  result still deserialises as `Config` (write to `config.json.tmp`, then rename, so a kill cannot
  truncate config.json). Helper test runs on the desktop through a throw-away crate
  (`out/scratch/config-json-test`, `#[path]` include): 1 passed. UWP Rust has no test runner.
- **Two gamepad-navigation bugs found with the scripted preview, both would have hit the console:**
  1. ImGui 1.92+ `InvisibleButton` opts out of navigation unless `ImGuiButtonFlags_EnableNav` is
     passed: the first slice's menu and tiles were not reachable with the d-pad at all.
  2. ImGui picks the direction by quadrant; from the top grid row the sidebar items count as "below",
     so Left never reached the menu. Left on the first column now explicitly refocuses the last menu
     item. Also: the nav cursor must be made visible when focus is set programmatically, or the
     first d-pad press is spent revealing it.
- **Checks:** `scripts/uwp/shell-preview.ps1` now also drives a scripted gamepad session (tile ->
  sidebar -> Browse -> drive -> back -> Settings -> change Resolution -> Input) and writes 13 frames;
  all as expected. `cargo fmt --check` PASS. `scripts/uwp/build.ps1` (Rust UWP) PASS. MSBuild host
  build without MSIX links (config ABI resolves). Not run on PC/Xbox yet (no Dozen DLLs here).
- **Next (user):** same as the previous entry (Dozen DLLs -> `build-host.ps1` -> F5 PC, then Xbox);
  on Xbox check that E:\ (USB) shows in Browse and lists folders. If no drive is listed on PC, allow
  Gopher64 in Settings > Privacy & security > File system.

## 2026-12-04 - YODA: accurate 48-quad 3D N64 "N" emblem geometry and face colours

- **Intent:** replace the first-slice `uwp/shell/logo3d.cpp` prism approximation (which placed the
  slanted bar beside the pillar top/bottom, creating wide L-shaped yellow shelves, internal faces,
  and all-red slanted faces) with the canonical 48-quad N64 3D emblem topology and colours from the
  user's reference FBX (`docs/assets/3dmodels/n64-logo`, kept untracked) and Zurich Extra Black
  stem proportions (`docs/assets/fonts/zurich-extra-black-opentype_ufonts.com.otf`, 718x720 bounds,
  227-unit stems = 31.6% width).
- **Changes (`uwp/shell/logo3d.cpp`, `uwp/shell/tests/logo3d_preview.cpp`, port-owned):**
  - Exact 4-fold symmetric 48-quad watertight exterior shell (`kOuter = 1.0`, `kInner = 0.35793`,
    `kThick = 0.64207`, `kHalfH = 1.05164`): four square yellow pillar caps on top and bottom,
    diagonal bars joining the inner pillar walls from `[0, +kHalfH]` to `[-kHalfH, 0]` with no
    horizontal shelf on top, and canonical asymmetric slant colours (Red top / Blue bottom on Green
    sides; Green top / Red bottom on Blue sides). Verified 48/48 exact quad+material set equality
    against `Cube.007` in the reference FBX.
  - Painter's-sort fix for `ImDrawList` (no Z-buffer): outer bounding-box faces (`hull = true`) sort
    after interior notch faces (guaranteed unoccluded by convexity), with `6x3` face subdivision;
    `pixels = size / 3.5f` keeps the taller emblem strictly within `size` so the bottom-right corner
    spinner (`1822, 1000`, `150 px`) no longer clips at `y = 1080`.
- **Tests on YODA:**
  - `logo3d_preview.exe`: PASS (all 6 frames + bounding-box self-check).
  - Scratch 36-angle (`0..360 deg`) pixel comparison against an exact per-pixel Z-buffer: PASS
    (`0 px` interior mismatch across all 36 angles).
  - `scripts/uwp/shell-preview.ps1` (14 frames): PASS; corner, tile and watermark N render cleanly
    without clipping at `y = 1080`.
  - `scripts/uwp/build-host.ps1 -Configuration Release -SkipDependencies`: PASS (`0 Error(s)`, MSIX
    `0.2529.977.43563` built and import audit passed). Live PC/Xbox F5 run remains for the user.
- **Remaining:** user F5 on PC and Xbox (`Gopher64UWP.slnx`, `Release | x64`) to verify the boot,
  corner and watermark 3D N live.

## 2026-12-04 - YODA: P5 shell auto-scraped covers/metadata, Game Details card & custom cover picker

- **Intent:** add Ymir-style automatic cover and metadata downloading to the P5 UWP shell, plus a
  Game Details space on the main screen (players, rating, description) and per-game editing /
  custom cover browsing, without touching `logo3d.*` (concurrent agent work) or any upstream files.
- **Prior-art check (`../Ymir`):** Ymir uses keyless Libretro Thumbnails CDN + Wikipedia API over
  WinRT `Windows::Web::Http::HttpClient` on a dedicated background LIFO thread (not TheGamesDB,
  which requires an API key and monthly quota). Reapplied the same keyless pattern for N64.
- **Changes (all port-owned, 0 upstream files touched):**
  - `uwp/shell/library.{h,cpp}`: added `parse_n64_header()` for `.z64`/`.v64`/`.n64` 64-byte headers
    during background scan (`cart_id`, `region`, `internal_name`); added `BrowseFilter::Images` and
    `is_image()` (`.png`/`.jpg`/`.jpeg`/`.bmp`) to `list_directory()`.
  - `uwp/shell/metadata.{h,cpp}`: new `MetadataStore` backed by `LocalState\shell-metadata.json`
    (zero external JSON/TOML deps) and `LocalState\covers\`. Background LIFO worker queries
    Libretro `Nintendo - Nintendo 64/Named_Boxarts/` (exact No-Intro stem -> cleaned title +
    header region -> USA/Europe/Japan fallbacks) and Wikipedia API (extract, thumbnail fallback,
    player-count heuristic). Supports user overrides (`players`, `rating`, `description`) and
    per-game custom covers copied into `LocalState\covers\` via `CopyFileFromAppW`.
  - `uwp/shell/shell.{h,cpp}`: added WIC image fallback (`load_surface_wic`) so JPG/BMP/PNG covers
    load alongside PNG; adjusted grid height (`kGridY=158, kGridH=505`) for two clean rows above a
    new Game Details Card (`Players`, `Rating`, `Region/ID`, wrapped `Description`, control hints);
    added `Page::GameDetails` (opened with `Y`/`F2`, refresh with `X`/`F5`) for editing Players
    (1-4), Rating (0.5-5.0), Description (inline multiline editor), browsing/picking a custom cover
    (`BrowserMode::PickCover`), refreshing metadata, clearing custom cover, or launching; added
    `Action::PickCover` fallback.
  - `uwp/host/main.cpp`: wired `Action::PickCover` to WinRT `FileOpenPicker` (`.png`/`.jpg`/`.jpeg`/`.bmp`)
    copying into staging and calling `shell->apply_picked_cover()`.
  - `uwp/gopher64-uwp.vcxproj`: added `shell\metadata.cpp`, `windowscodecs.lib;ole32.lib`, and
    `NOMINMAX;_SILENCE_EXPERIMENTAL_COROUTINE_DEPRECATION_WARNINGS`.
  - `uwp/shell/tests/metadata_test.cpp`, `uwp/shell/tests/shell_preview.cpp`, `scripts/uwp/shell-preview.ps1`:
    added unit tests and preview captures (`shell-07-home.png`, `shell-08-game-details.png`).
- **Tests on YODA:**
  - `metadata_test.exe`: PASS (all assertions: `.z64`/`.v64`/`.n64` header parsing, title cleaning,
    Libretro candidates, Wikipedia JSON parsing, player-count heuristic, JSON round-trip, custom
    cover set/find/clear).
  - `scripts/uwp/shell-preview.ps1`: PASS (14 PNGs rendered; visually verified `shell-07-home.png`
    and `shell-08-game-details.png` for layout and zero logo overlap).
  - `scripts/uwp/build-host.ps1 -Configuration Release -SkipRust`: PASS (0 errors; MSIX
    `gopher64-uwp_0.2529.974.18390_x64.msix`, SHA-256 `F9614E87...`).
  - `g64-fidelity`: PASS (0 upstream files modified).
- **Untested:** live HTTP downloads (Libretro CDN + Wikipedia API), inline Xbox virtual keyboard
  for description editing, and WinRT `FileOpenPicker` cover fallback on PC/Xbox runtime.
- **Remaining:** user F5 test on PC and Xbox (`Gopher64UWP.slnx`, Release|x64)
  to verify live cover/metadata fetching, `Y` details editing, and custom cover browsing.

## 2026-12-04 - YODA: P5 shell boxart URL fix, autofetch ASAP, contm font, Xbox button glyphs, About screen & focus border fix

- **Root cause of missing/marquee covers (verified empirically):**
  - `thumbnails.libretro.com/Nintendo%20-%20Nintendo%2064/Named_Boxarts/` returned HTTP 404 on every
    request, causing `MetadataStore` to fall back to Wikipedia thumbnails (often logos/marquees,
    only 2 covers downloaded out of ~40 games in `LocalState`).
  - `raw.githubusercontent.com/libretro-thumbnails/Nintendo_-_Nintendo_64/master/Named_Boxarts/`
    verified HTTP 200 OK (`image/png`, full N64 boxarts) for both raw and percent-encoded names.
- **Changes (all port-owned, 0 upstream files modified, `logo3d.*` untouched):**
  - `uwp/shell/metadata.{h,cpp}`: switched Libretro base URL to `raw.githubusercontent.com/.../Named_Boxarts/`;
    removed Wikipedia thumbnail fallback so only real boxarts (or user custom covers) are saved;
    added per-session `attempted_keys_` so previously scraped entries with missing covers auto-retry;
    added LIFO focus bump and per-key `take_updated_cover_keys()` eviction (zero texture flicker).
  - `uwp/shell/library.cpp`: added `.bin` to `is_rom()` (matching upstream's exact 6 extensions:
    `.z64 .n64 .v64 .bin .zip .7z`, case-insensitive; `.zip`/`.7z` already supported by `src/device.rs`
    and `stage_rom`); added filename region inference (`USA`, `Europe`, `Japan`, `Australia`) for
    archives without raw 64-byte headers at offset 0.
  - `docs/assets/fonts/contm.ttf`, `uwp/gopher64-uwp.vcxproj`, `scripts/uwp/shell-preview.ps1`:
    packaged `contm.ttf` alongside `ChiKareGo2.ttf`.
  - `uwp/shell/shell.{h,cpp}`: dual fonts (`ui_font_` = `contm.ttf` for sidebar menu, page titles,
    section headers, game titles, row labels; `font_` = `ChiKareGo2.ttf` for descriptions, card
    pills, About prose, hints); autofetch all library games ASAP on `Library::snapshot()` in visual
    order; aspect-ratio-safe `draw_cover_art()`; unclipped yellow focus ring (`kGridY=140, kGridH=516,
    kTilePadX=22, kTilePadY=26, kStepY=250`); procedural glossy Xbox controller button glyphs
    (`A`, `B`, `X`, `Y`, `DPad`, mirroring Ymir) replacing text hints on all screens; redesigned
    About screen with N64 4-color accent bar, mascot, crisp title, version/GPL pill, live spinning
    3D N64 emblem with pulsing halo, Credits card (Logan McNaughton `loganmc10` + Marcelo Frau
    `marcelofrau`), and Engine & Third-Party card.
  - `uwp/shell/tests/shell_preview.cpp`: added `shell-14-about.png` capture.
- **Tests on YODA:**
  - `metadata_test.exe`: PASS.
  - `scripts/uwp/shell-preview.ps1`: PASS (15 PNGs; visually verified `shell-07-home.png`,
    `shell-08-game-details.png`, `shell-14-about.png`).
  - `scripts/uwp/build-host.ps1 -Configuration Release -SkipRust`: PASS (0 errors).
- **Untested:** live HTTPS boxart download from `raw.githubusercontent.com` inside the UWP runtime
  on PC and Xbox, and launching `.zip`/`.7z` ROMs from `nointro.n64` on Xbox.
- **Remaining:** user F5 test on PC and Xbox (`Gopher64UWP.slnx`, Release|x64).

## 2026-12-04 - YODA: live cover pop-in (4-worker pool) & fix ReadOnly staging `Windows error 5`

- **Root cause of `Cannot copy the ROM (Windows error 5)` (`ERROR_ACCESS_DENIED`) in `FAV`:**
  - Inspected `LocalState\gopher64-staging\gopher64-staged.v64` and `E:\Nintendo 64\FAV`:
    `Conker's Bad Fur Day (U) [!].v64` has the `ReadOnly` attribute, which `CopyFileFromAppW`
    preserved onto `gopher64-staged.v64`, causing every subsequent `.v64` launch (e.g. `Re-Volt`)
    to fail with `ERROR_ACCESS_DENIED` (5) when overwriting the staged file.
- **Changes (port-owned, 0 upstream files modified):**
  - `uwp/shell/library.cpp` (`stage_rom`) & `uwp/shell/metadata.cpp` (`set_custom_cover`): clear
    `FILE_ATTRIBUTE_READONLY` via `SetFileAttributesW(..., FILE_ATTRIBUTE_NORMAL)` before and after
    `CopyFileFromAppW`.
  - `uwp/shell/metadata.{h,cpp}` & `uwp/shell/shell.cpp`: upgraded scraper from 1 worker to a
    4-thread pool with one persistent WinRT `HttpClient` per worker; write downloaded boxarts
    atomically (`.tmp` + `MoveFileExW`) and notify `updated_cover_keys_` + `++generation_`
    immediately upon cover download (before Wikipedia fetch) so covers pop into the grid live;
    raised per-frame cover texture load cap to 4 and added live `(N remaining)` status progress.
- **Tests on YODA:**
  - `metadata_test.exe`: PASS.
  - `scripts/uwp/build-host.ps1 -Configuration Release -SkipRust`: PASS (0 errors; MSIX
    `gopher64-uwp_0.2529.1002.22662_x64.msix`, SHA-256 `2DB59F8D...`).
- **Untested:** live F5 run launching `Conker's Bad Fur Day` followed by `Re-Volt` and watching
  covers pop in live on PC and Xbox.

## 2026-12-04 - YODA: P5 shell Cheats page + Rust C ABI (raw ROMs + .zip/.7z)

- **Intent:** wire gopher64's existing cheats engine (`src/cheats.rs`, `data/cheats.json`,
  `ui::config::Cheats`) into the P5 UWP gamepad shell for `.z64`/`.v64`/`.n64`/`.bin` and
  `.zip`/`.7z` archives, with 0 upstream files touched.
- **Changes (all port-owned, 0 upstream files modified):**
  - `uwp/shell/library.{h,cpp}`: extended `Game` and `parse_n64_header()` to extract `crc` in
    exact `ui::storage::get_game_crc()` format (`{CRC1:08X}-{CRC2:08X}-C:{COUNTRY:02X}`) and
    included `.bin` in raw header scanning.
  - `src/ui/uwp/entry.rs`: added 4 `extern "C"` ABI functions:
    - `gopher64_uwp_rom_crc(path)`: reads only the first 64 bytes of a staged raw ROM, `.zip`
      entry (`zip::ZipArchive`), or `.7z` entry (`sevenz_rust2::ArchiveReader`, stopping early),
      normalizes byte order, and returns `ui::storage::get_game_crc()`.
    - `gopher64_uwp_cheats_for_crc(crc)`: loads `data/cheats.json` once via `OnceLock`, merges
      active selections from `ui::config::Cheats::new()`, and returns JSON entries (`name`, `note`,
      `enabled`, `selected`, `options`).
    - `gopher64_uwp_cheat_set(crc, name, option, enabled)` and `gopher64_uwp_cheats_clear(crc)`:
      persist immediately to `LocalState\config\cheats.json` via `ui::config::Cheats`.
  - `uwp/shell/shell.{h,cpp}`: implemented interactive `Page::Cheats` (accessible from sidebar
    `Cheats` or `Game Details -> Cheats`), with library game switcher (`< Game >`), on-demand
    archive CRC probing & caching, active cheat count badge, `< Off / On >` and multi-option
    cycling (`< Off / Option >`), cheat note footer, and `X` Clear All.
  - `uwp/shell/tests/metadata_test.cpp` & `uwp/shell/tests/shell_preview.cpp`: added `.z64`/`.v64`/`.n64`
    CRC assertions and preview ABI stubs.
- **Tests on YODA:**
  - `rustup run 1.99.1 cargo fmt -- --check src/ui/uwp/entry.rs`: PASS.
  - `metadata_test.exe`: PASS (including CRC checks for `.z64`/`.v64`/`.n64`).
  - `scripts/uwp/shell-preview.ps1`: PASS (16 PNGs rendered).
  - Full UWP Rust staticlib (`scripts/uwp/build-host.ps1 -Configuration Release`) + final Host
    MSIX (`gopher64-uwp_0.2529.1202.24704_x64.msix`, SHA-256 `7A86E5FE...`): PASS (0 errors).
- **Untested:** live runtime cheat activation in-game and `.zip`/`.7z` archive CRC probing on PC/Xbox.
- **Remaining:** user F5 test on PC and Xbox (`Gopher64UWP.slnx`, Release|x64).

## 2026-12-04 - YODA: in-game startup hotkey toast + shell floating toast stack (D-12)

- **Intent:** add Ymir-style overlay toasts in gameplay (showing loaded game title + Xbox controller
  exit/savestate hotkeys with legible dark backdrop) and in the P5 shell (floating top-right toast
  stack for actions and returning from a game).
- **Changes:**
  - `parallel-rdp/interface.cpp` (`#ifdef GOPHER64_UWP`, D-12):
    - `create_message_image`: set dark navy pill backdrop (`{16, 20, 34, 255}`) on UWP so all
      in-game OSD toasts (`Cheats enabled`, `State saved`, `State loaded`, `Game reset`, startup
      hint) stay legible over bright N64 scenes.
    - `rdp_init`: queue a 6-second (`MESSAGE_LONG`) startup toast reading `G64_GAME_TITLE` +
      `View + Menu: Exit to Gopher64  |  View + LB/RB: Save/Load`.
  - `uwp/host/main.cpp`: set `G64_GAME_TITLE` to the ROM filename stem before staging/launching.
  - `uwp/shell/shell.{h,cpp}`: added `show_toast()` and `draw_toasts()` foreground stack (top-right,
    0.18s fade-in, 3.0s hold, 0.8s fade-out, colored left accent stripe for Info/Success/Warning/Error,
    max 4 stacked), wired to `status` and `notice_` changes.
  - `docs/xbox-port/00-upstream-fidelity-rules.md`: updated `parallel-rdp/interface.cpp` hook
    inventory row with D-12.
- **Tests on YODA:**
  - `scripts/uwp/shell-preview.ps1`: PASS (16 PNGs rendered).
  - Full UWP Rust + Host Release build (`scripts/uwp/build-host.ps1 -Configuration Release`): PASS
    (0 errors; MSIX `gopher64-uwp_0.2529.1212.33190_x64.msix`, SHA-256 `DD70DB4C...`).
  - `g64-fidelity`: PASS.
- **Untested:** live in-game toast rendering on PC/Xbox over gameplay and shell toast animation on Xbox.
- **Remaining:** user F5 test on PC and Xbox (`Gopher64UWP.slnx`, Release|x64).

## 2026-12-04 - YODA: deterministic sidebar & grid gamepad navigation fix (P5)

- **Root cause:** `ImGuiChildFlags_NavFlattened` placed all scrolled game tiles in the same ImGui 2D
  spatial navigation scope as the sidebar, causing `Down` in the sidebar to jump sideways into the
  grid (preventing reaching `Settings` and even triggering an unintended `Launch` at `t=9.80` in
  `shell_preview`).
- **Fix (`uwp/shell/shell.cpp`, port-owned):**
  - Sidebar (`draw_sidebar`): owns `Up`/`Down`/`Right` when focused, stepping cleanly through
    enabled menu items (skipping disabled `Netplay`) and returning focus to `selected_game_` or the
    active sub-page on `Right`, with a per-frame `moved_this_frame` guard to prevent same-frame
    cascades.
  - Game grid (`draw_games`): owns `Up`/`Down`/`Left`/`Right` on focused tiles for exact
    column/row stepping (`Left` on column 0 returns to the sidebar), with `grid_moved_this_frame`.
- **Tests on YODA:**
  - `scripts/uwp/shell-preview.ps1`: PASS (16 PNGs; unintended `action 3 at t=9.80` gone; visually
    verified `shell-11-settings.png`, `shell-13-input.png`, `shell-15-home-scrolled.png` plus top-right
    floating toast rendering).
  - `scripts/uwp/build-host.ps1 -Configuration Release -SkipRust`: PASS (0 errors; MSIX
    `gopher64-uwp_0.2529.1216.40636_x64.msix`, SHA-256 `B2DE2AB1...`).
- **Untested:** live Xbox controller navigation on PC/Xbox runtime.

## 2026-12-04 - YODA: nudge bottom-right spinning N up and right (`1834, 982`)

- **Intent:** give the bottom-right corner spinning N (`uwp/shell/shell.cpp` `draw_home`) clean
  breathing room from the bottom screen edge (`y = 1080`) and shift it slightly right as requested.
- **Changes (`uwp/shell/shell.cpp`, port-owned):** moved corner `draw_n_logo` centre from
  `at(1822, 1000)` to `at(1834, 982)` (+12 px right, 18 px up; ~24 px bottom margin, ~18 px right
  margin, 22 px clear of the `1740` details card edge).
- **Tests on YODA:** `scripts/uwp/shell-preview.ps1` PASS (`shell-07-home.png` verified visually);
  `scripts/uwp/build-host.ps1 -Configuration Release -SkipDependencies -SkipRust` PASS. Live PC/Xbox
  F5 remains for the user.

## 2026-12-04 - YODA: P5 shell game grid uncropped focus corners, 2.5-row layout & bottom fade gradient

- **Root causes of cropped game selection corners on the main Games grid:**
  1. In Dear ImGui 1.92.8+, `ImDrawList::AddRect` defaults to `ImDrawFlags_StrokeInside`, so the
     `7.0f` yellow focus stroke at `[min - 4, max + 4]` stroked inward to `min + 3` (cropping 3 px
     off all four edges and corners of the cover art) while leaving a 2 px white gap inside the
     outer dark `AddRect` at `[min - 8, max + 8]`.
  2. ImGui's default `ScrollToRectEx` only kept the un-grown `InvisibleButton` (`300x207` + 4 px
     `ItemSpacing.y`) inside `BeginChild("##games")`, so scrolling down or back up clipped ~15 px
     of the expanded tile + focus border at the child window's top/bottom edges.
- **Changes (all port-owned, 0 upstream files modified):**
  - `uwp/shell/shell.{h,cpp}`:
    - Replaced `AddRect` focus strokes with concentric back-to-front `AddRectFilled` rounded layers
      (soft drop shadow -> 2 px dark navy contrast rim -> 6 px N64-yellow frame -> 1 px dark inner
      backing -> full uncropped `[min, max]` cover/placeholder at `round = 8 * scale_`), plus
      scaled inner rounding in `draw_cover_art`.
    - Adjusted grid geometry (`kGridX=432, kGridY=68, kGridW=1372, kGridH=597, kStepY=236,
      kTilePadX=24, kTilePadY=22`) so 2.5 rows are visible above the Game Details card (2 full
      rows + 50% of the 3rd row peeking in).
    - Added row-aware smooth scrolling (`grid_top_row_`, `grid_scroll_y_` via `SetNextWindowScroll`
      plus PC mouse-wheel row stepping) so the focused row and its full outer frame/shadow always
      stay unclipped and above the bottom fade zone, returning cleanly to `scroll_y = 0` on row 0.
    - Added an 8-band smoothstep fade gradient (`kGridFadeH = 109`, drawn inside the child draw list
      before `EndChild`) that melts the peeking 0.5 row seamlessly into the page background and
      dissolves automatically on the final row or when `<= 2` rows exist.
  - `uwp/shell/tests/shell_preview.cpp`: added `shell-15-home-scrolled.png` capture exercising
    gamepad D-pad Down scrolling to row 2.
- **Tests on YODA:**
  - `scripts/uwp/shell-preview.ps1`: PASS (16 PNGs; visually verified `shell-07-home.png` and
    `shell-15-home-scrolled.png` for uncropped focus corners, 2.5-row peek, smooth bottom fade,
    and scrolled row alignment).
  - `scripts/uwp/build-host.ps1 -Configuration Release -SkipDependencies -SkipRust`: PASS
    (`0 Error(s)`, import audit passed, MSIX `gopher64-uwp_0.2529.1025.13831_x64.msix`, SHA-256
    `4B9A04BE...`).
  - Fidelity check: PASS (0 upstream files modified, submodules untouched, no new absolute paths).
- **Untested:** live F5 run on PC and Xbox (`Gopher64UWP.slnx`, `Release | x64`) with downloaded
  `SDL_Texture` boxarts and real gamepad / mouse-wheel scrolling.
- **Remaining:** user F5 test on PC and Xbox via `Gopher64UWP.slnx` (`Release | x64`).

## 2026-12-04 - YODA: RetroAchievements shell UI & per-game trophies viewer (WIP handoff)

- **Intent:** expose RetroAchievements end-to-end in the UWP P5 shell (login/profile, settings,
  Home trophy progress pill, and per-game trophies/achievements viewer with official badge icons)
  sharing `LocalState\config\retroachievements.json` with the existing in-game `rcheevos` runtime.
- **Discovery:**
  - In-game `rcheevos` runtime (`src/lib.rs`, `src/retroachievements.rs`, `retroachievements/`) was
    already compiled into `gopher64.lib`, reading `LocalState\config\retroachievements.json` (all 7
    `RAConfig` fields required because `RAConfig` has no `#[serde(default)]`).
  - `scripts/uwp/build.ps1` did not set `RA_HARDCORE=true`, leaving `cfg!(ra_hardcore_enabled)` off
    in UWP Release builds.
- **Unstaged WIP changes on YODA (0 upstream files modified):**
  - `uwp/shell/ra.{h,cpp}`: `RAConfig` reader/writer, streaming N64 MD5 hasher via
    `CreateFile2FromAppW` (`.z64`/`.v64`/`.n64` byteswap, 64 MiB cap) plus `.zip`/`.7z` staging via
    `CopyFileFromAppW` + `gopher64_uwp_with_rom_bytes`, WinRT `HttpClient` client for
    `dorequest.php` (`login2`, `gameid`, `patch`, `unlocks`), and 2-worker LIFO PNG badge cache in
    `LocalState\ra-cache\`.
  - `uwp/shell/shell.{h,cpp}`: sidebar `Trophies` entry (`Page::RetroAchievements`), gamepad+keyboard
    OSK modal (`draw_osk`), Home details card trophy pill, `Page::GameDetails` row 0, and
    `Page::GameTrophies` per-game viewer with unlocked/locked 64x64 badge icons, points, rarity, and
    `All / Earned / Locked` filter.
  - `src/ui/uwp/entry.rs`, `scripts/uwp/build.ps1`, `uwp/gopher64-uwp.vcxproj`,
    `scripts/uwp/shell-preview.ps1`, `uwp/shell/tests/ra_test.cpp`,
    `uwp/shell/tests/shell_preview.cpp`.
  - User also placed `docs/assets/exported/icons/trophies2.png` (high-res isometric trophy artwork
    on black background) in the working tree.
- **Tests run so far on YODA:**
  - `ra_test.cpp` (`clang-cl /std:c++17`): PASS (MD5 vectors, `.z64`/`.v64`/`.n64` equivalence,
    `RAConfig` round-trip, `login2`/`gameid`/`patch`/`unlocks` JSON parsing).
  - `scripts/uwp/shell-preview.ps1`: PASS (18 PNGs rendered; `shell-07-home.png`,
    `shell-08-game-details.png`, `shell-17-retroachievements.png` verified visually).
- **Remaining for next session (all UWP build & runtime tests still untested):**
  1. Process user-supplied `docs/assets/exported/icons/trophies2.png` into clean transparent RGBA
     `docs/assets/exported/icons/trophies.png` (~`58x56`).
  2. Fix `draw_game_trophies` in `uwp/shell/shell.cpp` for `RAGameData::Status::Unknown` (avoid
     showing `"All trophies unlocked!"` when `achievements` is empty before first fetch) and step
     `DpadUp` twice in `uwp/shell/tests/shell_preview.cpp` so `shell-16-game-trophies.png` captures
     `Alpha Racer`'s 4 seeded trophies.
  3. Run `scripts/uwp/build.ps1 -Configuration Release -SkipDependencies`,
     `scripts/uwp/build-host.ps1 -Configuration Release -SkipDependencies -SkipRust`, and
     `g64-fidelity`, then commit and hand off for user PC/Xbox F5 testing.

## 2026-12-04 - YODA: RetroAchievements reliability hardening & P5 visual verification

- **Intent:** finish RA shell hardening from the WIP handoff and prove the complete P5 trophy slice
  builds cleanly without changing desktop/Android behavior.
- **Artwork:** converted user-supplied `trophies2.png` to transparent RGBA
  `docs/assets/exported/icons/trophies.png` (`41x56` after crop/rescale) and removed the source PNG.
- **RA reliability (`uwp/shell/ra.{h,cpp}`):**
  - Added a 20-second timeout plus cancellation for WinRT HTTP request and response-body operations.
  - Failed `unlocks` queries now produce `RAGameData::Status::Error` and preserve the last valid
    unlock cache instead of silently replacing it with an all-locked list.
  - Explicit logout or rejected login clears cached per-user unlock flags; transient network failure
    does not clear the token or valid cached state.
- **UI (`uwp/shell/shell.cpp`):** `GameTrophies` now handles `Status::Unknown` explicitly and uses a
  neutral empty-set message for the All filter, avoiding the previous false
  `All trophies unlocked!` state.
- **Tests on YODA:**
  - `ra_test.cpp`: PASS (MD5, N64 endian normalization, RA config round trip, login/game/patch/unlocks
    parsing).
  - `scripts/uwp/shell-preview.ps1`: PASS; it now runs `ra_test.cpp` first, then renders 18 PNGs. Home,
    per-game trophies and RA account page were visually verified; `shell-16-game-trophies.png` shows
    Alpha Racer's 4 seeded trophies and the new icon.
  - `scripts/uwp/build.ps1 -Configuration Release -SkipDependencies`: PASS; UWP staticlib built with
    `RA_HARDCORE=true` (existing C warnings only).
  - `scripts/uwp/build-host.ps1 -Configuration Release -SkipDependencies -SkipRust`: PASS
    (`0 Error(s)`, one expected `APPX0006` warning; module/import audit passed; MSIX produced).
- **Not tested:** live RetroAchievements login/API requests, real badges, ZIP/7z Xbox storage hashing,
  in-game achievement notifications/unlocks, and the full package on PC/Xbox. Those require user F5.
- **Remaining:** complete fidelity review, commit only owned files without concurrent unrelated WIP,
  then user PC/Xbox F5 verification via canonical `Gopher64UWP.slnx` (`Release | x64`).

## 2026-12-04 - YODA: Expanded Settings & Input, game-grid D-pad fix, top-left OSD toast card

- **Intent:** expand the P5 shell Settings and Input pages, fix game-grid D-pad navigation, and
  restyle the in-game OSD toast; concurrent RetroAchievements work by another agent is present in
  the working tree and was left untouched.
- **Changes:**
  - New C ABI `gopher64_uwp_config_get_str`, `gopher64_uwp_config_set_str`, `gopher64_uwp_config_reset`
    in `src/ui/uwp/entry.rs`.
  - `G64_SHOW_FPS` env toggle (default on) in `parallel-rdp/interface.cpp`, persisted via
    `LocalState\shell-fps.txt` in the shell.
  - Settings page now uses 3 `LB`/`RB` tabs: `Video` (+ Show FPS OSD), `Emulation`, and
    `Library & System` (Rescan, Clear Auto Cover/Metadata Cache, Reset Emulator Settings to Defaults,
    removable ROM folders list).
  - Input page: `Analog Stick Deadzone` (`/input/input_profiles/default/deadzone`, 0-30%) and
    Transfer Pak GB ROM / GB Save file pickers (`stage_transfer_pak_file` into
    `LocalState\transfer-pak\`; `X` clears the path).
  - Game-grid D-pad Up/Down fix in `uwp/shell/shell.cpp`: `selected_game_ = i` ran after the
    deterministic directional move on the same iteration, clobbering the target index back to `i`.
  - Replaced the full-width bottom OSD bar in `parallel-rdp/interface.cpp` with a compact Ymir-style
    top-left alpha-blended rounded toast card (N64 gold left accent bar, dark translucent navy fill).
  - `src/ui/uwp/gamepad.rs`: tapping `View` alone exits back to the Gopher64 menu; `View + LB/RB`
    save/load combos still work without exiting.
- **Evidence / tests:** verified visually via `scripts/uwp/shell-preview.ps1`
  (`shell-11-settings.png`, `shell-13-input.png`, `shell-15-home-scrolled.png`).
- **Untested (pending: user F5 on PC/Xbox):** live console testing of Settings tabs, Transfer Pak
  staging, D-pad grid navigation, top-left toast card, and `View` tap-to-exit.

## 2026-12-04 - YODA: UWP splash background matches splash artwork

- **Intent:** remove the gray system margin shown around the packaged startup splash.
- **Root cause:** `uap:SplashScreen` had no `BackgroundColor`, so UWP/Xbox used the neutral system gray
  around the centered 620x300 `SplashScreen.png`.
- **Change:** set `BackgroundColor="#F14356"` directly on `uap:SplashScreen` in
  `uwp/Package.appxmanifest.in`, matching the dominant red/pink splash color while keeping the existing
  centered logo artwork. The tile background remains transparent.
- **Tests:** manifest generation passed. Release host build passed with 0 errors after clearing the
  known stale `gopher64-uwp.pdb` lock; one expected `APPX0006` warning. MSIX packaging passed.
- **Untested:** visual confirmation on real PC/Xbox splash; user F5 required.

## 2026-12-04 - YODA: UWP final-scanout Nearest/Bilinear scaling filter

- **Intent:** separate internal N64 render resolution from the final stretch to the UWP swapchain and
  expose user-selectable final-image interpolation without changing the established RDP path.
- **Implementation:**
  - Added UWP-only `video.scaling_filter` with `#[serde(default)]`: `0 = Nearest`, `1 = Bilinear`.
    Missing fields in existing UWP `config.json` preserve old settings and default to Nearest; desktop
    config serialization remains unchanged.
  - Passed the setting through the UWP-only `rdp_set_scaling_filter` hook and selected
    `NearestClamp`/`LinearClamp` only at the final scanout blit. Internal RDP/VI filtering, upscaling,
    SSAA, viewport and shader logic are unchanged.
  - UWP diagnostic mode 4 remains an explicit LinearClamp override; other diagnostic copy modes keep
    their prior behavior.
  - Added `Settings -> Video -> Scaling Filter` with `Nearest` / `Bilinear`; applies on next game launch.
- **Tests on YODA:**
  - `scripts/uwp/build.ps1 -Configuration Release -SkipDependencies`: PASS (existing C warnings only).
  - `scripts/uwp/shell-preview.ps1`: PASS; `shell-11-settings.png` shows `Nearest`, and
    `shell-12-settings-changed.png` shows the selectable row/focus state.
  - `scripts/uwp/build-host.ps1 -Configuration Release -SkipDependencies -SkipRust`: PASS, 0 errors,
    one expected `APPX0006` warning, MSIX/import audit completed.
- **Untested:** real game image comparison on PC/Xbox between Nearest and Bilinear, including 1x/2x/4x,
  CRT interaction and visual scaling quality; requires user F5. No shader preset changes were made.

## 2026-12-04 - YODA: In-RAM menu Resume option when returning from a game

- **Intent:** prevent losing running game state when the player taps `View` to open the UWP emulator
  menu, without modifying user savestate slots 0-9 or introducing disk I/O.
- **Implementation:**
  - Added port-owned `src/ui/uwp/resume.rs` holding an in-RAM `SavestateData` snapshot and a one-shot
    restore flag (`has_snapshot`, `request_resume`, `clear`, `capture`, `maybe_restore`). Skips
    capture if `device.vi.elapsed_time <= 0.0`, netplay is active, or RetroAchievements Hardcore mode
    is enabled.
  - Added minimal `#[cfg(target_vendor = "uwp")]` hooks in `src/savestates.rs` (`capture_in_memory`)
    and `src/device.rs` (`maybe_restore` before `cpu::run`, `capture` after `cpu::run` before
    tearing down video/RA), plus C ABI exports `gopher64_uwp_has_resume`,
    `gopher64_uwp_request_resume`, `gopher64_uwp_clear_resume` in `src/ui/uwp/entry.rs`.
  - Added `Action::Resume` and `ShellOptions::can_resume` in `uwp/shell/shell.{h,cpp}`: when a
    suspended game snapshot exists, **Resume** appears at row 0 of the sidebar with a procedural
    play icon and receives initial focus on return from gameplay.
  - Wired `uwp/host/main.cpp` to track the staged ROM + title while suspended, relaunch with resume
    on `Action::Resume`, and clear the snapshot when launching a fresh game, opening a ROM via picker,
    on error, or on host exit.
  - Updated the hook inventory in `docs/xbox-port/00-upstream-fidelity-rules.md`.
- **Tests on YODA:**
  - `scripts/uwp/build.ps1 -Configuration Release`: PASS after one transient first-attempt cargo
    error (did not reproduce on 2nd/3rd run); `gopher64.lib` SHA-256
    `BFE1292A47D7D0F954CF66069612923BBD355408E0C0DF5852BACD9DC2DF21A0`.
  - `scripts/uwp/build-host.ps1 -Configuration Release -SkipDependencies -DozenDir out/uwp-dozen`:
    PASS after one transient `LNK1201` PDB lock on 1st attempt; `audit-imports.ps1` clean.
    `gopher64-uwp.exe` SHA-256 `FE036D52EE043935B7D66998DAC2B6B2E8B5BC03DD4EDF7C1EAC1ABFF8716D15`,
    MSIX SHA-256 `8069949A38AC43D20027FF23FF15693FD14105AD57AD959B5F545EF65C8BF62A`.
  - Desktop `cargo fmt --check` clean on all files touched by this task (only pre-existing unstaged
    formatting diff in `src/ui/config.rs`); desktop `cargo test --lib --no-default-features` blocked
    only by pre-existing unused-function warning-as-error `rdp_set_scaling_filter` in workspace.
  - Left uncommitted because the git index already holds staged user/prior-session changes.
- **Untested:** live PC/Xbox F5 verification of `View` -> menu -> **Resume** (including RDP/audio
  state restoration on Dozen and multiple consecutive pause/resume cycles); requires user F5.

## 2026-12-05 - YODA: Netplay investigation & post-stabilization plan (doc 25)

- **Intent:** investigate what is required to enable upstream netplay on the Xbox/UWP port and
  record a phased plan for a future release after the current stabilization milestone.
- **Findings (read-only code & dependency inspection):**
  - Upstream netplay has two layers: in-game `src/netplay.rs` (`ggrs 0.13` lockstep + `matchbox_socket 0.15`
    WebRTC P2P, already wired to 4 CLI flags in `src/lib.rs` + `cache_dir/ice_config.json`) and
    lobby `src/ui/netplay.rs` (`tokio-tungstenite 0.30` binary `postcard` WebSocket + lobby ping,
    currently coupled to Slint `cfg(feature = "gui")`).
  - `uwp/Package.appxmanifest.in` already grants `internetClient` and `privateNetworkClientServer`.
  - Two primary risks to de-risk before any UI work:
    1. `wss://netplay.gopher64.com` authenticates with `Authorization: SHA256(NETPLAY_ID + ts)_ts`
       where upstream CI injects a private `secrets.NETPLAY_ID` (`.github/workflows/build.yml:19`),
       while fork builds default to `"gopher64"` (`build.rs:377`) and send a fork `GIT_DESCRIBE`.
    2. `matchbox_socket 0.15` pulls `webrtc 0.21.1` (`quinn-udp 0.6.3`, `smol 2.0.2`/`async-io`/`polling 3.11`,
       `rtc-mdns`), which needs a UWP build + `scripts/uwp/audit-imports.ps1` spike and real Xbox UDP/ICE
       verification.
- **Changes:**
  - Added [25 — Netplay on UWP / Xbox (Post-Stabilization Plan)](25-netplay-plan.md) and indexed it
    in `docs/xbox-port/README.md`.
- **Tests:** none (documentation-only; deferred per user request until after stabilization).
- **Remaining:** execute Phases 0–3 of doc 25 after the current stabilization release ships.

## 2026-12-05 - YODA: Remove default `G64_VI_DUMP_FRAMES` host env default

- **Intent:** eliminate the 5 automatic BMP frame dumps (`300,600,900,1200,1800`) that caused
  periodic disk-write hitches during the first 30 s of gameplay on Xbox/PC.
- **Changes:**
  - `uwp/host/main.cpp`: removed `{ L"G64_VI_DUMP_FRAMES", L"300,600,900,1200,1800" }` from
    `g64_env_defaults` (retaining `G64_UBERSHADER=0`; `G64_VI_DUMP_FRAMES` remains opt-in via
    `LocalState/env.txt`).
- **Tests on YODA:**
  - `scripts/uwp/build-host.ps1 -Configuration Release -SkipDependencies -SkipRust -DozenDir out/uwp-dozen`:
    PASS (0 errors, 1 expected `APPX0006` warning, `audit-imports.ps1` clean, package `0.2530.794.17862`).
- **Untested:** live Xbox F5 confirmation that no VI BMP dumps are written and no hitches occur;
  next stabilization items are (2) `2x` performance / `nobindless` A/B and (3) video filters (CRT /
  Sharp Bilinear).

## 2026-12-05 - YODA: Sharp Bilinear scanout filter + CRT row reorder in Settings -> Video

- **Intent:** add a low-cost smoothing option between Nearest and Bilinear that avoids Vaseline blur
  while preventing non-integer scaling shimmer, and place `Apply CRT shader` directly below
  `Scaling Filter` in `Settings -> Video`.
- **Changes:**
  - Added port-owned `uwp/compat/g64_sharp_bilinear_spirv.h` (GLSL 450 compiled with `glslang 16.6.0`
    for `vulkan1.1`, 513 SPIR-V words): snaps texel interiors and blends across 1 output pixel with
    1 hardware `LinearClamp` tap using the existing `Push` (`SourceSize`/`OutputSize`) layout.
  - `parallel-rdp/interface.cpp`: gated `#ifdef GOPHER64_UWP` path uses the Sharp Bilinear program
    for the game quad when `!gfx_info.crt && g64_scaling_filter == 2`, then restores `program`
    before OSD/FPS/indicator draws so overlays stay crisp.
  - `uwp/shell/shell.cpp`: added `{2, "Sharp Bilinear"}` to `Scaling Filter` in order
    `Nearest (0)` / `Sharp Bilinear (2)` / `Bilinear (1)` (preserving existing `config.json` IDs),
    and moved `Apply CRT shader` immediately after `Scaling Filter`.
  - Updated `docs/xbox-port/00-upstream-fidelity-rules.md` hook inventory.
- **Tests on YODA:**
  - `scripts/uwp/build.ps1 -Configuration Release -SkipDependencies`: PASS (`gopher64.lib`, 0 new warnings).
  - `scripts/uwp/build-host.ps1 -Configuration Release -SkipDependencies -SkipRust -DozenDir out/uwp-dozen`:
    PASS (0 errors, 1 expected `APPX0006` warning, `audit-imports.ps1` clean, package `0.2530.812.53501`).
  - `scripts/uwp/shell-preview.ps1`: PASS (`ra_test` passed; visually verified `shell-11-settings.png`
    showing `Scaling Filter` followed immediately by `Apply CRT shader`).
- **Untested:** live PC/Xbox F5 visual verification of Sharp Bilinear (and CRT interaction) in real
  N64 gameplay across 1x/2x and non-integer TV resolutions; requires user F5.

## 2026-12-05 - YODA: Enriched live HTTP probe for performance & config diagnostics (`/perf`, `/config`, `probe.ps1 diag`)

- **Intent:** enable low-overhead slowdown diagnosis on Xbox/PC (especially `2x` upscaling) by
  exposing active graphics/env settings, persisted `config.json`, and per-stage frame timing
  (`frame_total`, `rdp_sync`, `scanout`, `rdp_cmd`, `blit`, `present`, `cpu/pacing`) over HTTP.
- **Changes:**
  - `uwp/compat/g64_diag.{h,cpp}`: added 120-frame QPC ring buffer (zero hot-path heap allocs),
    active `G64UwpGfxConfig` + `emu_fps`/`emu_vi_per_sec` tracking, `g64_uwp_probe_get_perf` (avg,
    min, p50, p95, max per stage + RDP cmd/sync counts + `dominant_stage` + `?reset=1`), and live
    `scaling_filter` override (`-1`/`0`/`1`/`2`).
  - `parallel-rdp/interface.cpp`: minimal `#ifdef GOPHER64_UWP` QPC hooks around `scanout`, blit
    submit, `wsi->end_frame`/`begin_frame`, `wait_for_timeline`/`idle`, and `rdp_process_commands`,
    plus `g64_uwp_note_gfx_config` in `rdp_init` and `g64_uwp_note_emu_fps` in `rdp_set_fps`.
  - `uwp/host/probe_server.cpp`: added `GET /config` (reads `LocalState\config\config.json`),
    `GET /perf[?reset=1]`, expanded `host.env` in `/status`, bumped `core_buf` to 4096 bytes, and
    added `?scaling_filter=` to `/mode`.
  - `scripts/uwp/probe.ps1`: added `config`, `perf [-Reset]`, `diag` (formatted slowdown summary),
    and `-ScalingFilter` for `mode`.
- **Tests on YODA:**
  - `scripts/uwp/build.ps1 -Configuration Release -SkipDependencies`: PASS (`gopher64.lib`, 0 new warnings).
  - `scripts/uwp/build-host.ps1 -Configuration Release -SkipDependencies -SkipRust -DozenDir out/uwp-dozen`:
    PASS (0 errors, `audit-imports.ps1` clean, package `0.2530.1266.20523`).
  - PowerShell syntax check of `scripts/uwp/probe.ps1`: verified below before commit.
- **Untested:** live HTTP queries (`/status`, `/config`, `/perf`, `probe.ps1 diag`) against a
  running Xbox F5 session; requires user F5.

## 2026-12-06 - YODA: Live Xbox perf/filter verification + stop loading stale `env.txt`

- **Live Xbox measurements (SM64, Release, `pkg=0.2531.1232.19445`, queried via live probe):**
  - **Sharp Bilinear (`filter=2`):** toggled live via `/mode?scaling_filter=2`; compiled once
    (`25.1 ms` one-frame spike), then ran at `0.09 ms` p50 (`0.12 ms` p95), matching Nearest/Bilinear.
    User compared `0`/`1`/`2` on TV and confirmed Sharp Bilinear looks best.
  - **Audio stutter root cause in first 30 s:** stale `LocalState/env.txt` on Xbox still set
    `G64_VI_DUMP_FRAMES=300,600,900,1200,1800`, causing 5 BMP dumps (`underrun=2738`/`656`) on top
    of initial shader compile stalls (~410 ms compute + 5 graphics compiles). After frame 1800 in
    `1x` / light `2x`, audio settled at `underrun=0` for 20+ seconds straight.
  - **SM64 Bob-omb Battlefield `1x` vs `2x` (`/perf` 120-frame window):**
    - `1x` (`640x240`): **60.0 VI/s** (`frame_total=16.69 ms`, `rdp_cmd=1.50 ms`, `scanout=1.46 ms`,
      `blit=0.09 ms`, `present=3.97 ms`, `cpu/pacing=9.67 ms`, `rdp_sync=0.00 ms`).
    - `2x` (`1280x480`): **44.0–47.6 VI/s** (`frame_total=20.90 ms avg / 27.02 ms p95`,
      `rdp_cmd=4.33 ms avg / 7.11 ms p95` — ~3x higher, `scanout=1.92 ms`, `present=2.65–4.54 ms`
      with `9.90 ms` spikes, `cpu/pacing=11.67 ms` with no sleep, `rdp_sync=0.00 ms`, causing audio
      underruns because emulation fell below 60 VI/s).
  - Observed `DZN_DEBUG` duplicating `no16bit,nobindless` on in-process game relaunch.
- **Changes:**
  - `uwp/host/main.cpp`: removed `host_log_apply_env_file(root_path / L"env.txt")` so stale
    `LocalState/env.txt` files on Xbox are ignored (live HTTP `/mode` + GUI settings replace it).
  - `uwp/compat/dozen_loader.cpp`: avoid duplicating `no16bit,nobindless` in `DZN_DEBUG` across
    in-process game launches.
- **Tests on YODA:**
  - `scripts/uwp/build.ps1 -Configuration Release -SkipDependencies`: PASS.
  - `scripts/uwp/build-host.ps1 -Configuration Release -SkipDependencies -SkipRust -DozenDir out/uwp-dozen`:
    PASS (0 errors, `audit-imports.ps1` clean, package `0.2531.1246.17800`).
- **Untested:** live Xbox F5 confirmation that `env.txt` is ignored and no VI BMP dumps happen on
  a fresh boot; `2x` optimization experiments remain pending.

## 2026-12-06 - YODA: Shell fixes (MRC/Star Fox 64 covers, description marquee + R-Stick, grid focus bug)

- **Changes:**
  - `uwp/shell/metadata.cpp`: added CamelCase word splitting (e.g. `StarFox 64` -> `Star Fox 64`),
    `"Multi "` -> `"Multi-"` hyphenation, and GoodN64/internal-header aliases (`MRC` /
    `MRC - Multi Racing Championship` -> `MRC - Multi-Racing Championship`, `STARFOX64` -> `Star Fox 64`),
    verified against Libretro `Named_Boxarts` HTTP 200 responses.
  - `uwp/shell/shell.{h,cpp}`:
    - Fixed game-grid D-pad scroll enlarging extra tiles: removed unconditional `ImGui::IsItemHovered()`
      from tile focus (now only moves focus on active mouse motion, and suppresses stale focus on the
      departing tile during `grid_moved_this_frame`).
    - Added smooth vertical auto-marquee (2 s pause at top/bottom, 24 px/s) + on-demand R-Stick
      vertical scroll (`ImGuiKey_GamepadRStickUp/Down`, 3 s auto-pause after manual input) + subtle
      scrollbar indicator and `R-Stick: Scroll Description` footer hint on the Home details card.
- **Tests on YODA:**
  - `scripts/uwp/shell-preview.ps1`: PASS (`ra_test` passed; visually verified `shell-07-home.png`
    and `shell-15-home-scrolled.png` showing single enlarged tile).
- **Untested:** live Xbox F5 verification of MRC/Star Fox 64 cover refresh (`X`), R-Stick scrolling,
  and D-pad grid scrolling; MSIX rebuild deferred until Carbon's background performance audit
  completes.

## 2026-12-06 - YODA: Xbox performance & stability optimization batch (Carbon audit)

- **Intent:** recover frame time on Xbox Series (especially `2x` Bob-omb Battlefield 47.6 VI/s and
  heavy `1x` 49 VI/s) and fix port-induced audio/shutdown bugs identified by Carbon's read-only audit.
- **Changes:**
  - `uwp/compat/rdp_environment.h` + `parallel-rdp/interface.cpp`:
    - Enabled multi-threaded `CommandRing` worker on UWP (`PARALLEL_RDP_SINGLE_THREADED_COMMAND=0`,
      with `G64_SINGLE_THREADED_RDP=1` escape hatch), `wsi->init_simple(2, handles)`, and
      `Util::register_thread_index(1)` on the emulator thread (slot 0 = `CommandRing`, slot 1 = emulator).
    - Enabled 3 `PerFrame` contexts (`wsi->get_device().init_frame_contexts(3)`) to avoid stalling
      on frame `N-1` GPU fences in `wsi->begin_frame()`.
    - Replaced `std::getenv` in UWP `rdp_init` (`G64_SHOW_FPS`, `G64_GAME_TITLE`) with
      `g64_uwp_rdp_getenv`.
  - `scripts/uwp/build.ps1`: added `--config profile.release.codegen-units=1` for UWP Release staticlib.
  - `build.rs`: defined `NDEBUG` on UWP Release C/C++ builds (`parallel-rdp`, `volk`, `rcheevos`, `g64_xaudio2`).
  - `src/device/rdram.rs`: stored pre-aligned `NonNull<u8>` + `len` in `AlignedRdram` with
    `#[inline(always)]` on `deref`/`deref_mut` to eliminate per-access bounds checks.
  - `src/ui/uwp/time.rs`: cached waitable timer handle in a `thread_local!` (`CachedTimer`) and
    bumped `SPIN_TAIL` to `1800` µs.
  - `uwp/audio/g64_xaudio2.cpp`:
    - Fixed AB-BA shutdown deadlock in `g64_audio_close` by detaching `source`/`mastering`/`engine`
      under `audio->mutex` and calling `Stop`/`FlushSourceBuffers`/`DestroyVoice`/`Release` outside.
    - Mirrored upstream `-0.0005` `freq_ratio` nudge down on underrun in `resample_locked` so ratio
      cannot stay ratcheted at `1.005`.
  - `uwp/compat/g64_diag.cpp`: added atomic `req_pending` fast-path in `g64_uwp_probe_tick` (zero
    per-frame mutex lock when idle) and replaced `std::getenv("G64_PRESENT_COPY")` with
    `GetEnvironmentVariableA`.
  - `src/ui/config.rs`: set `Sharp Bilinear` (`2`) as default `scaling_filter` for fresh UWP
    configs while keeping `#[serde(default)]` = `0` (`Nearest`) for old configs.
- **Tests on YODA:**
  - `scripts/uwp/build.ps1 -Configuration Release -SkipDependencies`: PASS (`codegen-units=1`, `NDEBUG`).
  - `scripts/uwp/build-host.ps1 -Configuration Release -SkipDependencies -SkipRust -DozenDir out/uwp-dozen`:
    PASS (0 errors, 1 expected `APPX0006` warning, `audit-imports.ps1` clean, package `0.2531.1272.42728`).
  - `rustfmt --edition 2024 --check`: clean on `src/device/rdram.rs`, `src/ui/uwp/time.rs`, `build.rs`.
- **Untested:** live Xbox F5 verification of `1x` and `2x` SM64 Bob-omb Battlefield `/perf` gains,
  `CommandRing` multi-thread stability, audio underrun/shutdown stability, and shell fixes (`4e9ceb1`);
  requires user F5.

## 2026-12-06 - YODA: Baseline tags + Carbon perf batches 1 (gopher64 CPU) & 2 (`../mesa-uwp` Dozen)

- **Live Xbox verification of `cae2b6b` (`pkg=0.2531.1273.43867`):**
  - SM64 `2x` (`Sharp Bilinear`, `VSync=On`, busy Bob-omb Battlefield `845 cmds/frame`): **60.0 VI/s**,
    **0/120 slow frames > 20 ms**, `frame_total=16.79 ms` (max `18.59 ms`), `rdp_cmd=0.43 ms` (down
    10x from `4.33 ms`), `present=2.96 ms`, `rdp_sync=0.00 ms`.
  - SM64 `1x` during dialog boxes (`1421 cmds/frame`): dropped to `48.5 VI/s` because `rdp_sync`
    (`staging_readback` CPU read on `WRITE_COMBINE`) spiked to `3.58 ms avg / 8.30 ms p95 / 10.49 ms max`.
  - Cruis'n USA `1x` (`52 VI/s`, `cpu/pacing=17.21 ms avg / 26.42 ms p95`) and `2x` (`37.2 VI/s`,
    `cpu/pacing=18.57 ms`): pure CPU-interpreter ceiling on Zen 2 (`GPU/Dozen = 4.16 ms`).
- **Safety tags created (local, unpushed):**
  - `gopher64`: `uwp-pre-perf-batch-20261206` (at `cae2b6b`).
  - `../mesa-uwp`: `gopher64-pre-perf-batch-20261206` (at `0dba19b733d`).
- **Batch 1 — `gopher64` (`1334c6e`, from Carbon #2 CPU audit):**
  - `scripts/uwp/build.ps1`: moved `--crate-type staticlib` before `--` and set
    `profile.release.lto='fat'` (previously Cargo disabled LTO silently because `rlib` was in `Cargo.toml`).
  - `.cargo/config.toml` + `build.rs` + `uwp/gopher64-uwp.vcxproj`: added `-Z tune-cpu=znver2`
    (Rust), `-mtune=znver2` (`clang-cl` x86_64), and `/arch:AVX2` (host Release), keeping `x86-64-v3`
    ISA compatibility for Intel PCs.
  - `src/ui/uwp/diag.rs` + `src/ui/video.rs` + `parallel-rdp/interface.cpp`: added a 256-byte
    L1D-resident 4 KiB dirty-page bitset (`G64_UWP_RDRAM_DIRTY_PAGES[32]`) + `G64_UWP_RDRAM_SYNC_ACTIVE`
    fast-path in `check_framebuffers` to bypass FFI and the 128 KiB `std::vector<bool>` scan on clean
    pages, plus `SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST)` on the emulator thread.
  - `uwp/audio/g64_xaudio2.cpp`: switched ring buffer to power-of-2 `32768` with `std::memcpy` in
    `ring_push` and lock-free `ring_count_atomic` for `g64_audio_queued()`.
- **Batch 2 — `../mesa-uwp` (`533a26e1dd8` on `gopher64/dzn-xbox`, from Carbon #1 Mesa audit):**
  - `src/microsoft/vulkan/dzn_device.c`: dropped `VK_MEMORY_PROPERTY_HOST_COHERENT_BIT` from Memory
    Type 2 (`HOST_CACHED`) under `_XBOX_UWP`, enabled `allow_write_back = true` (keeping
    `cache_coherent_uma = false` so uploads/`hidden_rdram`/`tmem` stay `WRITE_COMBINE` while
    `staging_readback` gets `WRITE_BACK`), implemented `dzn_FlushMappedMemoryRanges` /
    `dzn_InvalidateMappedMemoryRanges` with 64-byte `_mm_clflush` + `_mm_mfence()`, and gated
    `EXT_external_memory_host = false` on `_XBOX_UWP`.
  - `src/microsoft/vulkan/dzn_sync.c`: fast-path `GetCompletedValue()` check before waiting +
    `__declspec(thread)` reusable Win32 event handle in `dzn_sync_wait`.
  - `src/microsoft/vulkan/dzn_cmd_buffer.c`: under `_XBOX_UWP`, dropped global `ALIASING(NULL, NULL)`
    and redundant per-buffer UAV barriers when a global NULL UAV barrier was already emitted.
  - `src/vulkan/wsi/wsi_common_win32.cpp`: stripped `VK_PRESENT_MODE_IMMEDIATE_KHR` and
    `ALLOW_TEARING` flags under `_XBOX_UWP`.
- **Artifacts & Tests on YODA:**
  - Previous `vulkan_dzn.dll` (`282DC5F2...`) backed up to `out/uwp-dozen/vulkan_dzn.282DC5F2.bak`.
  - New `out/uwp-dozen/vulkan_dzn.dll` SHA-256: `9FFA84CF0A3ABD1DF4F78E8D95B37C136A5B3988965D54F634D34158CDA3C2F8`.
  - `scripts/uwp/tests/dozen-storage.tests.ps1` (`DZN_DEBUG=no16bit,nobindless,legacycaps`): **PASS**.
  - `scripts/uwp/build.ps1 -Configuration Release -SkipDependencies`: **PASS** (`lto='fat'`, `znver2`).
  - `scripts/uwp/build-host.ps1 -Configuration Release -SkipDependencies -SkipRust -DozenDir out/uwp-dozen`:
    **PASS** (0 errors, `audit-imports.ps1` clean, package `0.2531.1360.29254`).
  - `rustfmt --edition 2024 --check` on `src/ui/uwp/diag.rs`, `src/ui/video.rs`, `build.rs`: **PASS**.
- **Untested:** live Xbox F5 verification of Batch 1 + Batch 2 (`R-02` self-test with `WRITE_BACK`
  readback, SM64 dialog `rdp_sync` drop, Cruis'n USA / GoldenEye CPU gain, framebuffer effects with
  256 B dirty-page fast-path); requires user F5.

## 2026-12-07 - YODA: Live Xbox validation of Batch 1+2 + VR4300 Dynarec plan (doc 26)

- **Live Xbox verification (`pkg=0.2531.1413.16783`, `vulkan_dzn.dll` `9FFA84CF...`):**
  - Boot integrity: **`R-02 cpu-write visibility: ok (16384 words)`**, `ssbo16_plain: 0/64`,
    `ssbo16: 0/64/0/64/0/64` — `WRITE_BACK` `HOST_CACHED` readback + `_mm_clflush` verified on Xbox.
  - GoldenEye 007 (`1x`, `2154 cmds/frame`): `rdp_sync` dropped to **`0.04 ms` avg (`0.28 ms` p95)**,
    proving the Mesa `WRITE_BACK` fix eliminated readback stalls; ran `43.2 VI/s` (`cpu/pacing = 16.07 ms avg / 20.15 ms p50`).
  - Cruis'n USA (`1x` race, `5760 cmds/frame`): `37.5 VI/s` (`cpu/pacing = 20.63 ms avg`, `GPU/Dozen = 6.53 ms`).
  - Confirmed external ceiling: CPU-extreme titles hit single-core Zen 2 pure-interpreter limits;
    further meaningful gains for those titles require a VR4300 dynarec.
- **Changes:**
  - Added [26 — x86_64 Dynarec (JIT) Feasibility & Engineering Plan](26-dynarec-plan.md) (from
    Carbon's read-only audit) and indexed it in `docs/xbox-port/README.md`.
- **Tests:** none for doc 26 (documentation-only; deferred post-stabilization).
- **Remaining:** user game QA pass on the current stabilization build (SM64 dialogs, MRC/Star Fox 64
  covers, marquee/grid, more titles) before cutting the stable release.

## 2026-12-07 - YODA: End-of-session handoff checkpoint

- **User confirmation on retail Xbox (`pkg=0.2531.1413.16783`, `vulkan_dzn.dll` `9FFA84CF...`):**
  all items requested across this campaign (Sharp Bilinear, CRT row placement, `env.txt` ignored,
  enriched `/perf` + `/config` live probe, MRC/Star Fox 64 covers, description vertical marquee +
  R-Stick scroll, D-pad grid single-tile focus fix, `CommandRing` multi-threading + 3 frame
  contexts + fat LTO + `znver2` tuning + 256 B RDRAM dirty fast-path + XAudio2 fixes + Mesa
  `HOST_CACHED` `WRITE_BACK` readback) are **tested and working cleanly** on Xbox.
- **Only remaining known performance gap:** CPU-intensive N64 titles (GoldenEye 007, Cruis'n USA)
  hitting the single-core Zen 2 pure-interpreter ceiling — explicitly parked for post-stabilization
  VR4300 dynarec ([26 — Dynarec plan](26-dynarec-plan.md)).
- **Repo state (both clean, unpushed):**
  - `gopher64` (`uwp/main`): ahead of `origin/uwp/main` (through this handoff commit), local safety
    tag `uwp-pre-perf-batch-20261206` at `cae2b6b`.
  - `../mesa-uwp` (`gopher64/dzn-xbox`): ahead 1 (`533a26e1dd8`), local safety tag
    `gopher64-pre-perf-batch-20261206` at `0dba19b733d`.
- **Canonical VS entry:** `Gopher64UWP.slnx` (Release | x64) at repository root.
- **Next session:** continue game compatibility QA for the stabilization release, push both repos
  once user approves, then pick up [25 — Netplay](25-netplay-plan.md) and/or
  [26 — Dynarec](26-dynarec-plan.md).


## 2026-12-11 (YODA) | Windows Codex CLI hooks

- Investigated hook failures across Codex CLI 0.174.0 sessions. Reproduced Peon Ping exiting 1 when an outer PowerShell expanded variables in its inline command. Updated all seven registrations in the backed-up global hook file to use an encoded PowerShell command.
- Reproduced RTK 1.2.1 returning a Claude-format command rewrite without Codex's required decision field. Switched its Bash hook to RTK's native Codex mode and verified its JSON rewrite. No project hook, permission policy, or console setup was changed.
- Direct hook checks in PowerShell and CMD passed after the fixes. The first read-only CLI smoke turn completed, but Git ran outside the repository in its sandbox. A second turn ran a harmless PowerShell command successfully and replied with a greeting. No new legacy notification failure appeared in the logs reviewed.
- Older Computer Use notification paths were missing. The currently configured executable exists. End-to-end execution of the changed hooks after interactive trust review, the interactive resume picker, and Xbox runtime were untested.

## 2026-12-11 - YODA: OpenCode agent model assignments

- Intent: record model assignments for the nine repository OpenCode agent definitions.
- Changes: updated doc 24 and `AGENTS.md`; model identifiers and variants were catalog-verified.
- Assignments: Luna low for scout, builder, and scribe; Sol medium for both researchers
  and log-reader; Astra high for fidelity roles and upstream-sync.
- Evidence: caller reported the nine definitions and catalog verification.
- Tests: no builds or Xbox tests; runtime of all nine agents is untested.
- Failed attempt: the original scout could not start with the unavailable Go model. The replacement scout returned source locations.
- Pending: runtime verification of all nine agents. No emulator changes; no push.

## 2026-12-11 - YODA: VR4300 implementation checklist

- Reviewed the December 7 handoff and doc 26 against the CPU retirement loop, cache fetch and frame residual calculation. Moved differential testing ahead of optimization and made hardware feasibility an open gate.
- R10 against local `main`: 18 files, 1,166 insertions, 104 deletions. Resolve incremental hooks before coding. First task: checklist 0a.
- Verification: `opencode debug agents --standalone` resolved all nine provider/model/variant triples. No emulator build, ROM run or Xbox test; documentation and agent routing only.

## 2026-12-11 - YODA: agent-rule and upstream-budget review

- Reviewed `AGENTS.md`, `CLAUDE.md`, the fidelity rules, OpenCode agent instructions, and the live-probe skill. No emulator or rule changes were made.
- R10 against local `main`: 18 upstream-owned files, 1,166 insertions and 104 deletions (1,270 changed lines); the 20-file ceiling is close and the 400-line ceiling is already exceeded. The fidelity rules still report a stale 2026-11-24 total of 16 files and about 924 lines.
- Proposed, not approved: keep platform safety, data compatibility, upstream sync, and scoped diff review; replace the cumulative 20/400 pass/fail budget with a measured baseline and review of each new upstream hunk. Update the inventory and the dynarec checklist together if approved.
- Found stale text: `CLAUDE.md` describes only three agents and says no JIT exists; its latter claim is true for the current implementation but will need updating when the planned dynarec lands. The handoff has 1,609 lines despite its roughly 400-line compaction policy; the `g64-live-probe` skill still describes visual-distortion diagnostic modes as active triage.
- Verification: documentation review and `git diff --numstat` only. No builds, ROM runs, or Xbox actions. Pending: user decision on rule revision and separately approved dynarec work.
