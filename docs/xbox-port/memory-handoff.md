# Cross-machine work journal

This is the shared handoff for agents working on the Xbox port. Read this file,
`README.md`, and the detailed [P2 implementation handoff](17-p2-implementation-handoff.md)
when relevant. Append an English dated entry only when the user explicitly requests a handoff, or
at a completed milestone with durable cross-machine facts that would otherwise be lost. Include
the machine name from `$env:COMPUTERNAME` (PowerShell) or `hostname` (elsewhere), evidence,
actual test outcomes and remaining work. Do not record routine replies, intermediate edits or
retries. Do not include credentials, console addresses, commercial ROMs or machine-specific
absolute paths. Commit only at completed milestones or on explicit request; do not stage unrelated
user files or push unless requested.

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
- **YODA storage:** `out` and `target` were junctions to H: on 2026-11-05. On 2026-12-11,
  both are ordinary directories in the repository. The older `gopher64-build-backup-20261105`
  backup has not been rechecked; do not delete it without user approval.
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

## Current state (2027-01-01, YODA)

- The first public UWP release is published as `uwp-v1.2.6.926` with assets attached. It includes `gopher64:` URI activation; the public parameter, encoding, lifecycle and limitation contract is documented in `docs/xbox-port/URI_PROTOCOL.md`.
- `uwp/main` and `origin/uwp/main` are at `54ad198`; `main`, `origin/main` and `upstream/main` are restored to `abbcbe3`.
- No Xbox deployment or launch was performed for this release; Xbox runtime validation for maintenance tooling is untested and irrelevant to this release validation.

## Earlier state (2026-12-14)

- **VR4300 + RSP x86_64 Dynarec (`src/ui/uwp/dynarec/{arena,emit_x64,jit,rsp_jit}.rs`, D-28, D-29):** **live-verified on retail Xbox (`0.2539.1304.8741`).**
  - Fixed D-28 black-screen boot (`nor` REX.WB register typo, 64-bit `addi`/`addiu` sign-extension, mid-block savestate PC guard) and fixed mid-race capacity-reset crash (`epoch` invalidation when attaching `single_handler`/`multi_handler` + `128 MiB` Dual-View RW/RX section).
  - **Dual-View RW/RX code arena (`dynarec_rx_to_rw = 3`):** `128 MiB` VR4300 section + `32 MiB` RSP section (`CreateFileMappingFromApp(PAGE_EXECUTE_READWRITE)` mapped twice as RW + RX, adopted from `../dosbox-pure-uwp` `a2fdf8d`), `0` `VirtualProtectFromApp` flips, `0` arena flushes.
  - **VR4300 JIT:** multi-line blocks (`1..4` I-Cache lines), register-pinned `COP0_COUNT`, scratch GPR cache, inline KSEG0 DCache loads/stores, inline SSE2 single-precision COP1, inline `mfc0`/`mtc0 Status`, in-place RW `patch_rel32` direct block linking (same-line zero-load entry + 1-branch cross-line signature guard), and 1,024-entry KSEG0 `jr_cache`.
  - **RSP Block JIT (`rsp_jit.rs`):** 1,024-slot L1D table + 4-way per-PC IMEM opcode-span cache (`IMEM_WRITE_EPOCH` guard), compile-time 2-bit dual-issue cycle table, inline scalar SU/DMEM/branches, and inline SSE2/SSSE3/SSE4.1 LWC2/SWC2 + 24 VU vector ops.
  - **Live Xbox Cruis'n USA main race track (`169` frames, `1x`, bilinear):** rose from **`35.2–40.5 VI/s` (`25.59 ms` avg frame, `9.37 ms` RSP)** to **`48.5–55.1 VI/s` (`19.57 ms` avg frame, `19.05 ms` p50, `4.64 ms` RSP, `0` arena flushes, `57.1 MB` arena)** — only **`~2.9 ms/frame` short of locked `60.0 VI/s` (`16.67 ms`)**.
  - **PC verification:** `47/47` unit tests + `300,002,194` differential lockstep instructions across 6 ROMs (`Cruis'n USA`, `Bomberman 64`, `SM64`, `MK64`, `GoldenEye 007`, `Perfect Dark`) with `0` divergences; Release headless speedups: `Cruis'n USA 1.92x`, `GoldenEye 1.78x`, `Perfect Dark 3.14x`, `SM64 1.62x`, `MK64 1.53x`.
  - **R10 baseline:** 22 upstream-owned files, `+1,216 / -104` (`1,320` changed lines); live `/mode?dynarec=0|1` kill switch controls both VR4300 and RSP JITs.
- **Xbox (`SraKmd_arden`, UWP Release | x64, `Gopher64UWP.slnx`):** **pixel-perfect rendering and clean audio.**
  - Visual distortion is **CLOSED / FIXED** (Mesa `0dba19b733d` DXIL `atomicBinOp`/`atomicCompareExchange` `readnone` fix + `G64_UBERSHADER=0`).
  - Live-verified on retail Xbox (`vulkan_dzn.dll` `9FFA84CF...`):
    - **Boot probes:** `R-02` ok (16384 words), `ssbo16_plain` 0/64, `ssbo16` 0/64/0/64/0/64.
    - **SM64 `2x` (`Sharp Bilinear`, `VSync=On`, busy Bob-omb Battlefield):** **60.0 VI/s**, 0/120 slow frames > 20 ms (`rdp_cmd=0.43 ms`, `rdp_sync=0.00 ms`).
    - **Readback stalls eliminated:** Mesa `533a26e1dd8` (`HOST_CACHED` `WRITE_BACK` + `_mm_clflush`) dropped `rdp_sync` to `0.04 ms` avg (`0.28 ms` p95).
    - **Audio & shell verified by user on console:** XAudio2 clean (`env.txt` ignored, zero BMP dumps, shutdown deadlock fixed, power-of-2 ring + underrun drift fix), Sharp Bilinear (`0.09 ms`, default for new configs), CRT option right below Scaling Filter, MRC & Star Fox 64 covers, description vertical marquee + R-Stick scroll, D-pad grid single-tile focus fix, in-RAM menu Resume.
- **Mesa fork (`../mesa-uwp`, `marcelofrau/mesa-uwp`, branch `gopher64/dzn-xbox`):**
  - Active `out/uwp-dozen/vulkan_dzn.dll` SHA-256: `9FFA84CF0A3ABD1DF4F78E8D95B37C136A5B3988965D54F634D34158CDA3C2F8` (commit `533a26e1dd8`, local safety tag `gopher64-pre-perf-batch-20261206` at `0dba19b733d`; `dxil.dll` SHA-256 `DB108FFEF7BCECB984BDCCF2B4725719D65B2CE7F1EBC40019DBE6C5A7016E09`).
- **gopher64 (`uwp/main`):**
  - Synced to `origin/uwp/main` through this handoff commit (local safety tag `uwp-pre-perf-batch-20261206` at `cae2b6b`).
  - Live HTTP probe (port 8765) supports `/status`, `/config`, `/perf[?reset=1]`, `/logs`, `/mode` (including `dynarec` and `scaling_filter`), `/analyze`, `/dump`, `/mem`, `/probe`, plus `scripts/uwp/probe.ps1 diag`.
- **Next session roadmap:**
  1. **Close the final `~2.9 ms/frame` on Cruis'n USA main track (`51–55 -> 60 VI/s`):** reduce the `24,201` VR4300 `superloop_entries`/frame (`669` `miss_exits`/frame) by inlining D-Cache `CACHE` ops, `COP1` float compare + `bc1f`/`bc1t`, and `mult`/`multu`/`mflo`/`mfhi` in `emit_x64.rs`; and inline remaining RSP clipping/pack VU ops (`vcl`/`vch`/`vcr`, `vlt..vge`, `vmov`, `lpv`/`spv`, `luv`/`suv`) + XMM accumulator caching in `rsp_jit.rs`.
  2. Run Xbox A/B validation on GoldenEye 007 and Perfect Dark with the Dual-View VR4300 + RSP dynarec stack.
  3. Post-stabilization feature parked: [25 — Netplay plan](25-netplay-plan.md).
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
- **2026-11-12 to 2026-12-06** ([archive](handoff-archive/2026-11-12-12-06.md)):
  - Dozen diagnostics isolated the Xbox visual fault to dropped 8/16-bit SSBO atomics; the
    Mesa DXIL attribute fix and split RDP pipelines restored correct output.
  - Built the shell, live probe, scaling filters, in-RAM Resume and performance fixes.
    Later Xbox runs validated clean SM64 rendering at 60 VI/s; individual outcomes remain
    in the dated archive entries and the December 7 checkpoint.

- **2026-12-07 to 2026-12-14, YODA** ([archive](handoff-archive/2026-12-07-14.md)):
  - Planned the VR4300 dynarec, set the upstream drift policy (D-19) and assigned the OpenCode agents.
  - Took the dynarec from the W^X package smoke test to cached x64 blocks, then to dual-view VR4300
    and RSP block JITs validated on Xbox in Cruis'n USA (D-23 to D-29).

## Recent entries

## D-35 handoff — 2026-12-19 (YODA)

### Goal
Reach 60 VI/s in Cruis'n USA without changing emulation timing or rendering.

### Where we are
Xbox D-34: 52.8 VI/s, 18.98 ms/frame, audio underruns. See doc 26. D-35 is uncommitted on `uwp/main` (`0b528e0`); preserve unrelated shell changes and untracked files. No D-35 Xbox test.

### Next step
Resolve `LNK1201` in `$env:TEMP/opencode/d35host.log` (check PDB locks, rename the generated Release PDB when unlocked), rebuild `scripts/uwp/build-host.ps1 -Configuration Release -SkipDependencies`, then alternate `scripts/uwp/tests/vi-cache.tests.ps1` with and without `-Driver` pointing to the candidate beside matching `dxil.dll`. Validate the new 16-pass RDP test against stock first. Isolated MSBuild succeeded (59 warnings, 0 errors): `../mesa-d35/out/mesa-build/src/microsoft/vulkan/vulkan_dzn.dll`, SHA-256 `45D4070293CE541ADCFD9743C04C17B4BC04308B787A1BA05E0F520E576A991D`.

### Key files
- `uwp/compat/{frame_source.rs,dozen_timing.h}` split pool timings and count indirect dispatches. Mock probe passed pt-BR/en-US.
- `../mesa-d35` is a detached worktree at `533a26e1dd8`. Preserve its five modified files. Stock `../mesa-uwp` has an unrelated stray `s`. Packaged DLL unchanged.
- `src/ui/uwp/dynarec/{emit_x64,jit}.rs`: experimental `FLAG_NO_EDGE`; 55 tests passed, four ignored. Benchmark `GOPHER64_OLD_EDGE_LOOKUP=1` versus unset; rerun six-game lockstep. RSP remains open.

### Open questions
Does avoiding 64 KiB allocations per indirect dispatch reduce the 1.086 ms pool interval? Verify `NumWorkGroups` fallback and cache hits. Require local gains and parity before requesting user F5.

### Context that would be lost
User requests MAI Code 2 Flash for builds, lookups, offline logs and bookkeeping; MAI Code 2 for research and milestone review. Parallelize independent tasks; request terse evidence. Main agent owns code, decisions and live probing.

### Suggested skills
`performance-optimization` for A/B; `g64-live-probe` after user confirmation only.

## D-35 retail validation - 2026-12-19 (YODA)

Tag `uwp-d35-cruisn-usa` pairs the Gopher64 and Mesa forks. Rebuild Dozen from the matching Mesa source. User F5 Release `0.2544.1054.37003` loaded driver `8CE75729`. Cruis'n USA V1.2 at 1x Nearest, SSAA off, VSync on reached 59.81 VI/s over 1,685 race frames. Pools averaged 0.0271 ms vs 1.086 ms on D-34. The user heard rare audio skips despite zero sampled underruns. Audio remains open. The PDB issue was resolved and `FLAG_NO_EDGE` was dropped. Other games remain unverified on D-35 Xbox. The tag excludes unrelated local shell work present at F5.

## D-37 handoff — 2026-12-19 (YODA)

### Goal
Sustain nominal VI speed, smooth presentation and continuous audio on Xbox without changing guest timing.

### Where we are
Paused for quota. D-35 is published; D-36 and D-37 are local, uncommitted on `uwp/main` (`60fdc79`). D-36 covered six Xbox games. D-37 passed 56 default tests and seven 500M locksteps. User tested Mario Kart, Cruis'n World, GoldenEye and Perfect Dark. See doc 26 for individual captures. Perfect Dark remains slow even without arena resets. Audio concealment covered only 5.35% of its deficit.

### Next step
Confirm D-38 scope before implementation. First compare 128 vs 256 MiB locally at fixed entry cap, measuring resets, compilation cost and memory. Then profile pending delay slots and RSP synchronization separately. Research pitch-preserving time stretching. D-38 is untested.

### Key files
- `src/ui/uwp/dynarec/{arena,jit,emit_x64,rsp_jit,oracle,tests}.rs`: capacity, execution and A/B tests.
- `uwp/audio/g64_xaudio2.cpp`: short-gap recovery.
- `uwp/compat/g64_diag.cpp`, `scripts/uwp/probe.ps1`: cadence and counters.

### Open questions
Which stalls persist after warmup? Audible quality remains unconfirmed. Live scenes differed; boot benchmarks cannot predict gameplay.

### Context that would be lost
Keep Dozen `8CE75729`. Preserve unrelated shell, SFX, assets, host, project, preview and Mesa edits. Use MAI routing per doc 24. Only the user deploys or launches. Require local gains before another F5.

### Suggested skills
`performance-optimization` for A/B; `g64-live-probe` only after user confirmation.

## D-44 milestone - 2026-12-26 (YODA)

Tag `uwp-d44-perfect-dark` closes D-36 to D-44: pacing, audio stretching, mapped jumps, RSP wait handling, remote probe control and code layout. It also includes the shell, sound effect and icon work. The Dozen source is unchanged by this step.

- Desktop: 62 default tests, seven 500M locksteps, Clippy without default features and the UWP Release build passed.
- Xbox: before D-43, the Perfect Dark hall ran at about 47.8 VI/s with audio gaps. With D-43 the user reported a clear improvement. No matched-scene measurement was taken.
- The user ran D-44 (`0.2551.1317.33509`) and accepted the milestone. The live A/B of its code layout (`dynarec=1` vs `dynarec=2`) was not done, so its gain is unproven.
- First GoldenEye reading on D-44: about 22% of sampled superloop time was in generated code. The rest includes events, RSP, video and pacing. Separate those before choosing the next target.
- Package versions are now the `Cargo.toml` version plus a local build counter. `build-host.ps1` keeps three packages and three import audits.
- Open: `input`, `say`, `exit` and `resume` over the probe on Xbox, and the RDP/Dozen review.

## Session handoff - 2026-12-27 (YODA)

### Goal
Start a new investigation and feature work. The user will choose the topic. The performance phase is closed for now.

### Where we are
- `uwp/main` at `90eee7e` and mesa-uwp `gopher64/dzn-xbox` at `00b0f45` are pushed, both tagged `uwp-d44-perfect-dark`. No release was made.
- Package `1.2.6.893` is the milestone build. It has not been confirmed on Xbox; the user planned to share it with a friend. The last build seen running there was `0.2551.1317.33509`, with the same emulator code apart from formatting.
- Results and evidence: D-44 milestone above, [doc 26](26-dynarec-checklist.md), and D-36 to D-44 in [doc 03](03-decisions.md).

### Next step
Ask the user which feature to investigate, then check [doc 10](10-roadmap-checklist.md) for existing items. Many older boxes there are stale, so verify against the code.

### If performance is resumed
1. In the Perfect Dark hall with pillars, compare `probe.ps1 mode -Dynarec 1` (split layout) with `-Dynarec 2` (old layout), using `measure` for each. Each switch flushes the block cache, so let it warm up. End on 1. Drop the split if it does not help.
2. Split the superloop time spent outside generated code into events, RSP, video, pacing and dispatch.

### Context that would be lost
- The PC cannot predict Xbox speed: its boot traces never reach the slow scenes and its cache is much larger.
- The probe has no password. Keep it to trusted networks.
- A build fails with `LNK1201` while Visual Studio is debugging the app. Ask the user to stop it.
- Build numbers come from `out/uwp-host/build-number.txt`, local to each machine. Only `build-host.ps1` prunes old packages, not F5.
- An interrupted install on 2026-12-25 may have left the app and up to three ROM copies on YODA. Ask before removing them.
- Only the user installs or launches, on Xbox and on this PC, unless they say otherwise.

### Suggested skills
`g64-live-probe` once the user confirms the app is running; `investigate-first` for unknown causes.

## Release handoff - 2026-12-28 (YODA)

### Goal
Publish the first public release of the Xbox/UWP port. The user considers the features ready and wants this session to manage the version and the release.

### Where we are
- Everything is pushed: `uwp/main` (last code commit `8332910`), mesa-uwp `gopher64/dzn-xbox` at `f73a118f147`, and the tag `uwp-d46-before-pc-gfx-fix`. The fork has no GitHub release yet; `uwp-v0.0.1` and `uwp-v0.0.2` are old checkpoint tags, so do not reuse them.
- Netplay rooms work ([D-46](03-decisions.md)). User-run Xbox to PC games, two players, build `139f285`: Cruis'n USA through a phone relaying home Wi-Fi, and AeroGauge over real 5G by code for about 3 minutes. Both had 0 desyncs.
- The user confirmed on Xbox that 3D is fine with the new Dozen and that load state works.
- After that build: redesigned netplay pages, new menu/netplay/player icons, covers picked from the real file list by region, 16 README screenshots. The user saw the new look on PC and approved it. Shell preview tests pass and five corrected covers were seen downloaded on PC. **None of this was tested on Xbox.**
- `ad7f6f5` copies hidden RDRAM through the GPU for savestates. PC: 1154 us to 630 us, equal data. **Xbox gain unmeasured**; the average there was 39 ms per save.

### Next step
1. Fix the stale version text. A build of `8332910` reported `d32141b`: `build.rs` sets `GIT_DESCRIBE` but does not rerun when only git HEAD changes. Netplay compares this text, so different builds can pass as equal. Keep the fix gated to UWP, rebuild twice across a commit and check `/netplay` `version` on the probe.
2. Get the decisions below from the user, then prepare the package.
3. Ask for one Xbox F5 (Release x64) of the release candidate, with the PC on the same commit. Read `savestate: hidden RDRAM direct` and the save average after a netplay game.

### Decisions the user has not made
1. Live probe: it is always on, has no password, and can launch games and read emulated memory from the network. Suggested: off by default in public builds.
2. Identity: the package is `Gopher64.UWP.Dev`, publisher `CN=CMake Test Cert`, description "development build". Suggested name: `Gopher64.UWP`. A new name installs beside the old app and does not see its `LocalState`, so settle it before the first release.
3. Version: the package says 1.2.6.x while upstream has v1.2.8. Suggested: keep 1.2.6.x, the code it is based on, and mark it as a pre-release.
4. Nintendo marks: some icons, the background and the spinning logo show the N64 logo or text. Publishing them has some risk.
5. GitHub default branch: still `main`, upstream's mirror. Visitors do not see the port's README until it is changed to `uwp/main`.

### Release mechanics
- Use a new `uwp-v*` tag. `v*` tags and pushes to `main` start upstream's workflow.
- Pass `--repo marcelofrau/gopher64` to `gh`, which otherwise may pick upstream.
- Ship the msix, cer, x64 VCLibs, licenses (including Dozen and SDL) and an install guide.
- Create the tag or the release only after the user approves the final files and notes.

### Not tested
New pages and icons on Xbox, a complete netplay game with the new pages, player 2 input from PC to Xbox, 3 or 4 players, Xbox to Xbox, the room list between two devices, scanning the QR code.

### Context that would be lost
- Netplay compares the full `git describe` text, so even a documentation commit or a dirty tree makes two builds incompatible. Rebuild both sides from one commit.
- Two test copies exist on YODA, `Gopher64.NetplayTest1` and `Gopher64.NetplayTest2`, with files in `out/netplay-pc`. Only copy 1 (probe 8765) can accept local connections now, by an elevated `CheckNetIsolation LoopbackExempt -is`; copy 2 cannot host. Ask the user, then remove both copies and the exemption when testing ends.
- Those copies need new assets copied from `docs/assets/exported` into their `shell` folder; replacing the exe is not enough.
- MRC and Mission: Impossible covers looked transparent to the user. Both files are fully opaque; the original box art is the likely reason. The user did not ask for a change.
- `out/uwp-dozen/vulkan_dzn.dll` starts with SHA-256 `5BE5809A`.
- Avoid building while the user runs F5: it fails with `LNK1201`.

### Suggested skills
`shipping-and-launch` for the release; `g64-live-probe` once the user confirms the app is running.

## 2027-01-01 - YODA: public UWP release 1.2.6.926

- Intent: publish completed maintenance release and preserve branch, tag and CI state.
- Changes: `uwp/main` and `origin/uwp/main` are at `5ac4f5f`; `main`, `origin/main` and
  `upstream/main` are restored to `abbcbe3`. Pushed tag `uwp-v1.2.6.926`.
- Evidence: GitHub Release is published as Latest at
  https://github.com/marcelofrau/gopher64/releases/tag/uwp-v1.2.6.926.
  Assets: `gopher64-uwp_1.2.6.926_x64.zip` and its symbols zip.
- Tests: Actions run `53127489154` succeeded, including Rust unit tests,
  C++/PowerShell tests, UWP MSIX build and import audit.
- Failed attempts: none reported.
- Pending: no new Xbox validation; deployment and launch remain unperformed.
  Prior user validation is accepted, while Xbox runtime validation of these maintenance
  tooling changes is untested and irrelevant. OpenCode title/tab/status global config
  changed and remains uncommitted.
