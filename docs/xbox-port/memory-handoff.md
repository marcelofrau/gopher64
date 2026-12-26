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

## Current state (2026-12-26, YODA)

Performance work is paused at **D-44 milestone** below. Use [doc 26](26-dynarec-checklist.md) for measurements and [doc 24](24-opencode-agents-and-models.md) for MAI routing.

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

## Recent entries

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

## 2026-12-11 - YODA: upstream drift policy and agent-instruction cleanup (D-19)

- User approved revising the 20-file/400-line ceilings and simplifying the agent instructions.
- Added D-19: R10 now records cumulative and incremental upstream drift and reviews every new
  hook. The 18-file, 1,270-line baseline is not permission for new ungated edits. Updated the
  inventory, fidelity agents, dynarec checklist, and cross-references.
- Aligned OpenCode/Claude instructions and live-probe policy. Console access remains limited
  to the main agent querying an already running app after the user's confirmation. No agent
  deployed, installed, or launched anything on Xbox.
- Archived 1,444 dated entry lines from November 12 through December 6. Preserved their
  contents except three machine-specific path descriptions and one relocated relative link.
  Kept December 7/11 in the main handoff. Verified `out` and `target` are ordinary directories
  on YODA.
- Verification: documentation/diff review and line-count checks; emulator build, ROM run,
  and Xbox runtime untested. Pending: incremental dynarec step 0a and user-run hardware gates.

## 2026-12-11 - YODA: VR4300 dynarec checklist 0a inventory

- On `uwp/main` at pre-change `HEAD` `53876be`, re-ran R10 against local `main` with the exact doc 00 exclusions: 18 upstream-owned files, +1,166 / -104 = 1,270 changed lines. No change from the prior measurement. The 0a documentation delta is zero upstream-owned files and lines.
- Checked `cpu::run`, `cpu::map_instructions`, `cache::icache_fetch`/`icache_fill`, `rsp_interface::do_task`, `vi::update_screen`/`vertical_interrupt_event`, `savestates::load_savestate`, and the port-owned `/perf` residual implementation. The checklist now separates zero upstream hooks for 0b, two proposed 0c hook sites (one new upstream-owned file), and one later 1b hook in `cpu.rs` (one more new file). The existing VI pulse hook can anchor warmed intervals; unmeasured time is residual, not isolated VR4300 time. Projections are estimates, not measured code changes.
- Fidelity review found a wrong pre-change commit reference and an unnecessary proposed `cpu::run` timer; corrected the reference and removed that hook before commit.
- Decision pending: user review of the minimum R10 hook set and a separate, named JIT decision before code changes. D-19 is a review rule, not approval of JIT hooks or any ungated exception. 0b and all later boxes remain open.
- Verification: source inspection and `git diff --numstat` only. No build, ROM run, manifest change, executable-memory test, retail Xbox test or console action; all remain untested. No failed test attempts. Next: await the user's explicit go-ahead for 0b and hook decision; only the user performs F5 through `Gopher64UWP.slnx` (Release | x64).

## 2026-12-11 - YODA: VR4300 0b opt-in W^X package smoke (PC build)

- User approved continuing from 0a to 0b. Added the `codeGeneration` restricted capability to the existing host manifest and an opt-in `LocalState/jit-smoke.txt` test in `uwp/host/main.cpp`. The host writes fixed x64 arithmetic bytes in RW memory, changes to RX, flushes the instruction cache, executes with input 100, checks 142 and frees memory on all post-allocation exits. Failed operations log their step and error; no CPU, renderer, submodule or other upstream file changed.
- R10 measured against pre-change `a71b4bc`: **0 newly touched upstream-owned files, +0 / -0**. Cumulative `main...uwp/main` remains 18 upstream-owned files, +1,166 / -104; no new hook inventory row is needed.
- Test-driven check: `scripts/uwp/tests/jit-smoke.tests.ps1` initially failed before the manifest/host change. After the change its first green attempt exposed an invalid PowerShell `$Host` assignment; renamed the variable and the focused test passed. The test checks the restricted declaration and the opt-in source contract, not execution on Xbox.
- YODA verification: `scripts/uwp/build.ps1 -Configuration Release` built the UWP staticlib; `scripts/uwp/build-host.ps1 -Configuration Release -SkipRust -SkipDependencies` built Release MSIX `0.2536.1039.54448` and passed the import audit. Read the packaged `AppxManifest.xml` directly from the MSIX: exactly one `rescap:codeGeneration`; package SHA-256 `DCB80E1C529C1B29FCF83BF1BF97F6B64C23E6E3838AAE00F1DA547168D75675`. `scripts/uwp/tests/audit-imports.tests.ps1` passed. With `RUSTC` pinned to rustup 1.99.1, `cargo test --lib --locked` passed 9/9; invoking the pinned toolchain's `cargo-clippy.exe` directly passed `--locked -- -Dwarnings`. Expected imports include `api-ms-win-core-memory-l1-1-3.dll` and `api-ms-win-core-processthreads-l1-1-1.dll`; import checks do not prove Xbox runtime support.
- Failed/limited checks: the initial desktop Rust test used a standalone Rust 1.100.1 `RUSTC` and failed with `E0514`; pinning `RUSTC` resolved it without clearing existing artifacts. The first Clippy attempt also failed with `E0514` because PATH resolved `cargo-clippy` to the standalone 1.100.1 version despite a pinned `RUSTC`; invoking the 1.99.1 `cargo-clippy.exe` resolved it. `cargo fmt --check` failed on an already-existing formatting difference in untouched `src/ui/config.rs:167`. UWP build emitted existing third-party deprecation/sign-compare warnings; host build reported existing `NOMINMAX` redefinition and `APPX0006` for `runFullTrust`, with 0 errors. No PC app install or runtime launch was attempted. Retail deployment, normal interpreter boot, executable-memory test and Xbox API support are **untested**.
- Next: the user builds and runs `Gopher64UWP.slnx` (Release | x64) via VS F5 on Xbox, first with no marker to check interpreter boot, then with the empty marker in existing app `LocalState` to obtain `jit-smoke: PASS (ret=142)` and another boot. Preserve LocalState; do not uninstall. Collect `gopher64-host.log` and any deployment error. Keep 0b open and do not start 0c if the package or smoke fails. No push.

## 2026-12-11 - YODA: Cheap-model routing for routine port work

- Intent: route mechanical commits and routine work to cheaper MAI models.
- Changes: set seven cheap agents to the MAI routing documented in D-20: `g64-scout`,
  `g64-builder`, `g64-scribe`, `g64-committer`, `g64-log-reader`, `g64-researcher` and
  `port-researcher`.
- Changes: left `g64-fidelity`, `fidelity-reviewer` and `upstream-sync` unchanged as high-risk
  agents. Added D-20 in `docs/xbox-port/03-decisions.md` and live-probe identity rules in doc 24.
- Evidence: `git diff --check` passed. Exact routing assertions passed for all seven cheap agents
  and all three unchanged high-risk agents. No code build was needed.
- Runtime: `g64-scribe` at MAI Code 2 Flash low produced this handoff entry.
- Pending: high-effort `g64-fidelity` review remains pending. `g64-committer` read-only dry-run
  passed on `uwp/main` with exact allowed git branch/status/cached-name/config identity commands;
  identity is Marcelo Frau <marcelofrau@gmail.com> and the index is empty.
- The initial committer dry-run failed because deny-all fallback overrode exact allow rules.
  Fallback was switched to ask, with explicit deny rules for git add/push/reset/clean/checkout/switch
  and only fixed `git commit -F .git/G64_COMMIT_MSG` allowed. No commit or push occurred;
  final commit and fidelity review remain untested.
- Xbox: user confirmed the app running. Main agent used only read-only `probe.ps1 diag`, `status`
  and `logs`; no install, launch, mode change or mutation occurred.
- Xbox observed package 0.2536.1355.25981, Super Mario 64, `2x`, Sharp Bilinear, CRT/SSAA/VSync
  enabled, `DZN_DEBUG=no16bit,nobindless`, and `G64_UBERSHADER=0`.
- Evidence: installed `vulkan_dzn.dll` SHA-256 matches the tracked Mesa artifact:
  `9FFA84CF0A3ABD1DF4F78E8D95B37C136A5B3988965D54F634D34158CDA3C2F8`.
- Evidence: `dxil.dll` SHA-256:
  `DB108FFEF7BCECB984BDCCF2B4725719D65B2CE7F1EBC40019DBE6C5A7016E09`.
- `prepare-host.ps1` lines 46-49 generate a fresh UTC-based package version unless
  `Gopher64PackageVersion` is supplied.
  Xbox 0.2536.1355.25981 and prior MSIX 0.2536.1039.54448 do not prove stale code.
- VS2026 F5 ran the Xbox app, live HTTP was previously confirmed running, and SM64 interpreter
  booted. Main agent updated the doc 26 checklist with the exact user-run Device Portal
  LocalState upload steps for an empty marker.
- Microsoft 2016 App File Explorer documentation supports uploading files to app LocalState.
  Xbox host identity remains unverified until VS Output names the development package version;
  compare it with `/status` and require live log `jit-smoke` proof of the marker test.
- 0b remains not passed: no log `jit-smoke` proof was recorded, no VR4300 JIT exists, and 0c
  timing and compiler work remain undone. The user must upload the marker, run F5, then
  remove only the marker from existing LocalState.
- Probe showed a recent 60 vi/s interval and a prior ~53 vi/s heartbeat interval with audio
  underruns. A later snapshot showed last_frame_age_ms=2453 and emu_vi_per_sec=48; do not claim
  uninterrupted 60 vi/s.
- Delegation: user asked whether Xbox HTTP calls could be delegated. Existing `g64-live-probe`
  policy prohibits delegation; main agent proposed separate read-only approval, not yet given.
  No console subagent connection occurred. No address, secret or absolute path was recorded.

## 2026-12-12 - YODA: VR4300 0b passed; 0c revised to compile-time instrumentation

- Machine: YODA. Live Xbox probe package `0.2536.1389.21754` booted Super Mario 64 at 60.0 fps / 60.0 vi/s.
  Host log contained `jit-smoke: PASS (ret=142)` before normal boot. Marker state was false after consumption.
  This passed 0b; it did not implement a dynarec or prove 1b/1c behavior.
- Direction: user rejected runtime txt/marker dependencies for 0c and requested a temporary `#ifdef`-style design.
  Revised 0c plan to `g64_uwp_timing` compile cfg enabled by `G64_TIMING_BUILD=1` and
  `scripts/uwp/build.ps1 -TimingInstrumentation`. Default builds remain unchanged.
  No `timing.txt`, timing marker endpoint, or general file API remains.
- Work started: opt-in RSP wall-time and pacing wall-time hooks in upstream UWP-gated sites,
  counters in `src/ui/uwp/diag.rs`, and existing `/perf` bridge exposure. A duplicate desktop sleep
  introduced during editing was found and removed.
- Build-host wiring now passes `Gopher64TimingInstrumentation` to MSBuild; the vcxproj passes
  `-TimingInstrumentation` to `build.ps1`. Build, Rust tests, fidelity review and retail 0c runs are pending.
- Xbox: no deployment or launch was performed by the agent; the user ran F5 and confirmed the running app.
  Probe reads used the existing live HTTP endpoint. No console IP or absolute machine path was added to files.

## 2026-12-13 - YODA: remove Xbox runtime test markers and prove final 0c package

- Machine: YODA. User rejected LocalState txt files and other manual activation steps for Xbox tests.
  Changed the 0b W^X smoke to run automatically at every startup. Removed the `/markers` endpoints
  and `probe.ps1 marker-*` actions. Removed legacy P2/P3 marker paths from `uwp/host/main.cpp`
  (`p2-probe.txt`, `p2-rom-test.txt`, `p2-debug-wait.txt`, `p3-dozen-probe.txt`); legacy PC helper
  scripts remain for a later separate cleanup decision.
- The 0c RSP/pacing counters are temporary hardcoded UWP instrumentation, with no runtime file,
  environment toggle, marker endpoint or general file API. `/perf` reset still resets these counters.
- Root cause of missing 0c console fields: Cargo produced hashed
  `target/x86_64-uwp-windows-msvc/release/deps/gopher64-<hash>.lib`, while the MSBuild host linked
  stable `gopher64.lib` left from 2026-12-06. Old alias and new hashed artifact had different sizes
  and SHA-256 values. `scripts/uwp/build.ps1` now finds the newest hashed staticlib and atomically
  replaces the stable alias; the temporary forced-relink `Delete TargetPath` workaround was removed.
- Verification: focused `jit-smoke.tests.ps1` passed after failing first on the old marker contract.
  Release UWP staticlib built. Hashed and alias staticlib SHA-256 matched exactly
  (`7C56A97675AFD3A8009F4BD5CFA655EF86C3E2B5EF8B24C256F4E2FD921C6D59` at the proof point);
  `llvm-nm` found all four timing exports and `strings` found `rsp_ms` and `pace_ms` in the alias.
  Release host build and import audit passed with 0 errors (existing `NOMINMAX` and `APPX0006`
  warnings). Final exe contains `jit-smoke: PASS (ret=142)`, `rsp_ms` and `pace_ms`.
- Canonical VS entry: `Gopher64UWP.slnx`, Release | x64. Final local package
  `0.2538.591.21714`; MSIX SHA-256
  `DA944333646152F301672168BF207EE6794DF1AA93E5E169A162A01E553B21B7`; exe SHA-256
  `CE106288A12B39350BFCD4C578F268312F7BF958B89C0BEA8FA6DBB836BCAC09`.
- Tests not run: Xbox package deployment, automatic W^X smoke runtime, normal ROM boot and live
  `/perf` timing fields. Agent did not deploy, install or launch Xbox. Remaining: user runs one F5,
  confirms `/status` package and reports log `jit-smoke: PASS`, then main agent may read `/perf` and
  `/logs` after the user confirms the app is running. Legacy P2/P3 helper scripts await separate
  removal/update, and temporary 0c timing should be removed after valid retail evidence.

## 2026-12-13 - YODA: 0c retail evidence and 1a PC oracle

- Machine: YODA. Retail package `0.2538.633.6746` logged the automatic
  `jit-smoke: PASS (ret=142)` and exposed `/perf.timing` for fresh reset windows.
- Xbox evidence: SM64 reached 60 VI/s; Mario Kart 64 reached 59.5 VI/s. Cruis'n USA ran near
  32–52 VI/s, GoldenEye 007 near 31.5–47.5 VI/s, and Perfect Dark near 35 VI/s. CPU-plus-unmeasured
  work dominated slow titles; RSP was only 1.12–3.36 µs per call and renderer stages stayed low.
  Perfect Dark's frame p95 was 35.60 ms with CPU residual p95 23.30 ms. This supports a VR4300
  oracle/JIT investigation but does not isolate VR4300 time or prove a JIT speedup.
- 1a is complete on PC. A test-only port-owned oracle runs the real `ori` path through `cpu::run`,
  compares PC, branch state, GPRs, HI/LO, COP0/COP1 and canonical serialized `Device` state, and
  reports injected mismatches with guest PC, opcode, field and both values. A TLB fault fixture
  proves zero normal retirements. Focused tests pass 3/3; full pinned
  `cargo test --lib --locked --no-default-features` passes 12/12. The initial debug cache was rebuilt
  because stale 1.100.1 artifacts conflicted with pinned Rust 1.99.1.
- No native emitter, executable-memory allocation in Rust, production CPU hook or savestate change
  landed in 1a. Next: separately approve 1b's one-instruction native path and explicit interpreter
  fallback. Remove 0c timing only after the milestone is committed; Xbox tests are still required
  for any later JIT behavior.

## 2026-12-13 - YODA: 1b native `ori` package ready for Xbox verification

- Machine: YODA. D-23 added one disabled-by-default x64 `ori` handler with strict
  RW -> RX -> Flush W^X and unconditional interpreter fallback. The only upstream production
  hook is the UWP-gated installation in `src/device/cpu.rs`; no block, reuse, linking, raw guest
  bytes, `Device` layout or savestate format changed.
- The temporary live A/B path is `/mode?dynarec=0|1` (CLI: `probe.ps1 mode -Dynarec 0|1`).
  `/status` exposes `dynarec_enabled`; `/perf.timing` exposes native/fallback calls. Perf reset
  clears those counters. Disabled mode calls the original interpreter handler without recording
  fallback as a failure; native setup failure increments fallback and executes interpreter `ori`.
- PC evidence: focused 1b tests pass 5/5 for normal OR, full immediate/source=target, injected setup
  failure, disabled fallback and destination-zero followed by a read after the CPU loop resets GPR0.
  Full pinned `cargo test --lib --locked --no-default-features` passes 17/17. Release UWP staticlib
  and host/MSIX build pass with existing `APPX0006` only; import audit passes.
- Final local package `0.2538.738.12837`; exe SHA-256
  `95496D2EDB0A50A7BB49EB487A4CB86FD2C9EBF8178E33280C594302D2AA5DB7`; MSIX SHA-256
  `C9C389AFB3CC09D69F2E560468CEFE30B8AA3C56D75D062FF3F60A075C278485`.
- Xbox runtime passed for 1b: user F5ed package `0.2538.768.28441` and confirmed SM64 normal for
  the required boot/JIT-off phase (`60.0 VI/s`, `dynarec_enabled=false`, zero native calls). Main
  agent then enabled only generated `ori`; the user reported no visual, control or audio side effect.
  `/perf` recorded `1,673,290` native calls, zero fallbacks, 60.0 VI/s and frame p50/p95 of
  14.63/23.46 ms. The logs showed recovery to 60 after a short 52.5-58.5 interval and a 6,717-frame
  audio underrun sample, then clean 60 intervals. The main agent restored dynarec off and verified
  `dynarec_enabled=false`; no deployment, launch or app close was performed by the agent.
- 1b result proves only `ori` W^X/ABI execution and fallback accounting, not speedup or other
  instructions. Next checkpoint is 1c interpreter exit/fault correctness before expanding coverage.

## 2026-12-13 - YODA: 1c interpreter-exit tests

- Machine: YODA. D-24 added only test-owned 1c coverage; no production opcode, hook or CPU-loop
  change landed. Tests compare reserved-opcode dispatch with JIT installed versus interpreter-only
  on uncached KSEG1 fetch and cached KSEG0 fetch. A TLB fault confirms the faulting opcode is not
  dispatched before the exception-vector redirect. Event tests cover equality and one cycle past
  the deadline, proving the interpreter's strict `count > next_event_count` check.
- Verification: 5/5 focused 1c tests passed on the pinned toolchain, and the full suite passed
  22/22. Fidelity review found only stale evidence wording, corrected in this entry. Next remains
  1d only after 1c review: add no second opcode and no block behavior without a separate decision.

## 2026-12-13 - YODA: D-25 profile selects D-26 safe ALU family

- Machine: YODA. Temporary D-25 profiler was built and reset during one fresh Cruis'n USA run.
  Top execution classes after 2,420 frames were `s00=312,908,022`, `p35 lw=235,001,068`,
  `p09 addiu=223,751,396`, `p43 sw=144,877,976`, `s08 jr=103,405,570`, `p03 jal=102,920,762`,
  `s37 or=100,988,137` and `p16 cop0=97,989,048`. The profiler was removed immediately after
  capture so it does not ship as overhead.
- D-26 expands one-instruction native coverage to the safe integer family `ori`, `addiu`, `sll`,
  `addu`, `subu`, `and`, `or`, `xor` and `nor`. Tests cover 32-bit wrap/sign extension, shifts at
  0/31, 64-bit bit operations, zero destination and fallback. Full pinned suite passes 25/25.
- Release UWP staticlib and host/MSIX build pass. Local package `0.2538.848.10651` contains no
  opcode profiler. Xbox A/B performance for the expanded family remains pending; no claim is made
  until a same-scene Cruis'n capture is collected. D-26 still has no blocks, branches, TLB, memory,
  COP/FPU or savestate changes. D-25/D-26 leave the live kill switch in place.
- Pre-commit fidelity review caught that D-26 installed SPECIAL handlers before the interpreter
  table was assigned and that injected setup failure always fell back to `ori`. Fixed by installing
  after all tables and passing each opcode's original handler to fallback. Mapped-dispatch and
  per-opcode failure tests now pass; full suite is 27/27. The first D-26 commit/tag is replaced by
  this corrected milestone before any Xbox test.

## 2026-12-13 - YODA: D-27 straight-line cached ALU blocks

- Machine: YODA. D-27 fuses 2–8 supported ALU instructions from one 32-byte cached i-cache line.
  It resets GPR0, advances PC/physical PC/cycles, and checks events after every retirement. It
  stops before unsupported, branch, page, uncached or non-`Step` paths; it performs no linking,
  reuse, TLB or memory work. PC/state canonical comparison and a mid-block compare-event test pass.
- Verification: full pinned suite passes 29/29; UWP staticlib, host/MSIX and import audit pass.
  Local package is `0.2538.963.51456`; Xbox runtime for block fusion remains pending. Fidelity
  review passed with cumulative R10 20 upstream files, +1,188 / -104; incremental CPU hook is
  +5 / -0. JIT remains default-on with the live kill switch.
- First Xbox D-27 capture used package `0.2538.981.50815`. Cruis'n over 120 samples fell to
  24.8 VI/s, frame 40.18 ms average and CPU residual 30.99 ms with 566,169,013 native calls and
  zero fallback. Root cause was a `Vec` allocation and growth on every cached ALU block lookup;
  the hot path was changed to direct count/index iteration with zero allocation. Focused block
  tests pass and package `0.2538.986.30247` builds. Corrected package `0.2538.1206.55466` returned
  Cruis'n to 34.5 VI/s, 29.49 ms average frames and 23.48 ms CPU residual, approximately the 34–37
  VI/s pre-block baseline. Per-instruction native handlers therefore proved insufficient for gain.

## 2026-12-13 - YODA: D-28 cached x64 basic blocks

- Machine: YODA. D-28 replaces D-27 per-retirement dispatch with one W^X x64 function per
  physical/virtual-PC cached i-cache slice. It supports 2–8 same-line instructions, inline ALU,
  authoritative `lw/sw` and `mfc0/mtc0` helpers, and `j/jal/beq/bne/jr/jalr` plus one delay slot.
  It preserves GPR0, strict `COUNT > next_event_count`, exception PC/cycles, unsupported fallback,
  code-signature invalidation, 4 KiB generated-page limit and 4,096-block cache bound. `/perf` adds
  compiled-block and block-call counters; no cross-line linking or FPU/COP1 is claimed.
- Full pinned suite passes 37/37, including ALU canonical state, load/store, TLB fault, strict event
  boundary, GPR0 after load, virtual-alias cache keys, `mfc0`, and all supported branch/delay paths.
  UWP staticlib, host/MSIX and import audit pass. Release package is `0.2538.1258.37313`.
  Xbox runtime remains untested; required first check is Cruis'n same-scene A/B plus nonzero
  `dynarec_block_calls` and `dynarec_compiled_blocks` counters. R10 remains 20 upstream files,
  +1,188 / -104; the existing `cpu.rs` gate remains the only upstream-owned production delta.
- Visual Studio exposed a Release-only `dead_code` error for two helpers used only by tests.
  Added `#[cfg(test)]` to those helpers, reran 37/37 and the complete host/MSIX/import build. The
  corrected package is `0.2538.1258.37313`; the D-28 tag is moved to the corrected commit before Xbox.
- Xbox package `0.2538.1259.30092` executed 8,459,924 native instructions in 2,242,678 block calls but
  showed black screen; RSP/RDP commands stayed zero. Root cause: D-28 emitted x64 `and/or/xor
  rax,imm32`, which sign-extends immediate bit 15, unlike MIPS zero-extended `andi/ori/xori`.
  The emitter now loads a zero-extended 16-bit immediate into `rcx`; the oracle includes 0x8000 and
  0xffff. Full 37/37 and package `0.2538.1278.4013` build pass. Xbox retest remains pending.

## 2026-12-14 - YODA: Dual-view RW/RX VR4300 + RSP block dynarecs & live Xbox Cruis'n USA validation (D-29)

- **Root causes fixed on YODA:**
  1. **D-28 black-screen boot:** `BlockOp::Nor` in `jit.rs` emitted `REX.WB` (`0x49`) and inverted `r8` instead of `REX.W` (`0x48`) on `rax`, diverging at SM64 instruction `20,988,685` (`0x80279604`); `addi`/`addiu` truncated 64-bit sign-extension; mid-block `VI_ORIGIN_REG` savestate load could overwrite restored `pc`.
  2. **Retail Xbox W^X ceiling & mid-race `0xC0000005` crash:** retail Xbox blocked `VirtualProtectFromApp(PAGE_EXECUTE_READ -> PAGE_READWRITE)`, and when the initial `32 MiB` Dual-View arena wrapped (`frames=4354`), `lookup_or_compile` copied `existing` before `compile_raw` reset the arena, leaving a dangling `single_handler` pointer. Fixed via `epoch`-guarded handler attachment, `FlushInstructionCache` on RX views, and expanding VR4300 Dual-View capacity to `128 MiB` (`65,536` blocks).
- **Architecture landed (`src/ui/uwp/dynarec/{arena,emit_x64,jit,rsp_jit}.rs`, D-29):**
  - Adopted `../dosbox-pure-uwp` (`a2fdf8d`) Dual-View RW/RX section mapping (`128 MiB` VR4300 + `32 MiB` RSP; `dynarec_rx_to_rw = 3`, `jit-dualview: PASS`).
  - Expanded VR4300 block JIT (multi-line `1..4` I-Cache spans, pinned `COP0_COUNT`, scratch GPR cache, inline KSEG0 DCache `lb..sw`/`lwc1`/`swc1`, inline SSE2 single-precision COP1, inline `mfc0`/`mtc0 Status`), added in-place RW `patch_rel32` direct block linking (same-line zero-load entry + 1-branch cross-line `line_sig` guard), and added a 1,024-entry KSEG0 `jr_cache`.
  - Added RSP x86_64 basic-block dynarec (`rsp_jit.rs`): 1,024-slot L1D dispatch table, 4-way per-PC IMEM span cache (`IMEM_WRITE_EPOCH` guard), compile-time 2-bit dual-issue cycle table, inline scalar SU/DMEM/branches, and inline SSE2/SSSE3/SSE4.1 LWC2/SWC2 + 24 VU vector ops.
  - R10 delta vs `750dba3`: 2 new upstream-owned hook files (`src/device/cache.rs` `+5/-0`, `src/device/rsp_cpu.rs` `+10/-0`) plus `.gitignore` (`+1/-0`), `src/device/rsp_interface.rs` (`+15/-3`), and `src/ui.rs` (`+1/-1`); cumulative `main...uwp/main` is 22 upstream-owned files, `+1,216 / -104`.
- **Verification (YODA PC + user-run retail Xbox):**
  - PC: `47/47` unit tests PASS; `300,002,194` differential lockstep instructions across 6 ROMs (`Cruis'n USA`, `Bomberman 64`, `SM64`, `MK64`, `GoldenEye 007`, `Perfect Dark`, `1,722,277` RSP JIT runs) with `0` divergences; Release headless speedups `1.92x` Cruis'n USA, `1.78x` GoldenEye, `3.14x` Perfect Dark, `1.62x` SM64, `1.53x` MK64; `clippy -D warnings`, `rustfmt --check`, `audit-imports.ps1`, and `jit-smoke.tests.ps1` PASS. Local build `0.2539.1281.45897` MSIX SHA-256 `1055FD908326D23CE5FCB7BB02F7A683388E94A20AE3A4C1E057FB2DCDBE9EF8`.
  - Retail Xbox (`pkg=0.2539.1304.8741`, Cruis'n USA main race track, `169` frames, read-only probe after user F5): **`48.5–55.1 VI/s`** (`frame_ms.avg = 19.57 ms`, `p50 = 19.05 ms`, `p95 = 22.91 ms`, `0` frames > 33 ms, `869.8 MB` RAM, past `5,722` frames with zero crashes), **`rsp_ms` halved from `9.37 ms/frame` to `4.64 ms/frame`**, `dynarec_rx_to_rw = 3`, `dynarec_arena_flushes = 0` (`57,170 KB` used).
- **Remaining / untested:**
  - GoldenEye 007 and Perfect Dark Xbox runtime A/B on D-29 are **untested**.
  - Cruis'n USA main track needs `~2.9 ms/frame` more to lock `60.0 VI/s` (`16.67 ms`): next session should attack VR4300's `24,201` `superloop_entries`/frame (`669` `miss_exits`/frame) and remaining non-inline RSP clipping/pack VU ops.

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
