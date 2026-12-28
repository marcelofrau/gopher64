# 00 — Upstream Fidelity Rules (mandatory)

> **These rules override convenience.** Every new change on `uwp/main` must follow them. Historical exceptions are recorded below, not permission to extend them. If a task needs another exception, stop and record a decision in [03-decisions.md](03-decisions.md) first.

## Why

The fork exists to run **upstream gopher64** on Xbox — not to become a different emulator. Upstream releases often (v1.1.42 at the time of writing, with several PRs per week). Every hour spent resolving merge conflicts is an hour not spent on the port. So the port must be an **additive layer** on top of upstream that can absorb any upstream release with a routine merge.

```mermaid
flowchart TB
    subgraph UP["Upstream gopher64 (source of truth — untouched)"]
        CORE["src/device/** · savestates · cheats · netplay logic<br/>parallel-rdp submodule · rcheevos submodule"]
        UI["src/ui/** · build.rs · Cargo.toml · interface.cpp"]
    end
    subgraph HOOKS["Upstream-owned changes (new work: tiny, cfg-gated hooks)"]
        H["18 upstream files at D-19 baseline<br/>UWP hooks plus recorded exceptions"]
    end
    subgraph OWN["Port-owned files (upstream never touches)"]
        O["uwp/** · scripts/uwp/** · src/ui/uwp/**<br/>docs/xbox-port/** · .github/workflows/uwp.yml · CLAUDE.md"]
    end
    UI --- H
    H --> O
```

## The rules

### R1 — Upstream is the source of truth

- `main` is a **fast-forward-only mirror** of `upstream/main`. No port commit ever lands on `main`.
- When our code and upstream disagree, **upstream wins**. We adapt our hook, never upstream's logic.
- We do not "fix", refactor, rename, reorder, reformat or modernise upstream code on `uwp/main`. Propose generic upstream fixes to the fork maintainer for human-written submission (R8), then pull accepted fixes in through a sync. Historical exceptions are listed below.

### R2 — New files over edits

Port code lives in files upstream will never touch:

| Location | Content |
|----------|---------|
| `uwp/**` | C++ host, manifest, assets, CMake, compat headers |
| `scripts/uwp/**` | build / package / deploy / audit scripts |
| `src/ui/uwp/**` | Rust UWP platform modules (entry point, dirs, audio FFI, `precise_sleep`, stubs). Note: `src/compat/` is **upstream-owned** (sse2neon, `aarch64.c`) — do not add files there |
| `docs/xbox-port/**` | This documentation |
| `.github/workflows/uwp.yml` | Fork-only CI |
| `CLAUDE.md` | Agent rules pointer (fork-only) |

If a new file needs to exist in an upstream directory, prefer a module file (`src/ui/uwp/mod.rs`) wired by **one** `mod` line over editing an existing file body.

### R3 — Edits to upstream files are hooks, not implementations

When an upstream file must change:

1. **Minimal hunk.** The upstream file gets a `cfg`/`#ifdef` gate and a one-line call into port-owned code. The logic lives in the port-owned file.
2. **Positive gating only.** Gate on `cfg(target_vendor = "uwp")` (Rust) / `#ifdef GOPHER64_UWP` (C/C++) / `CARGO_CFG_TARGET_VENDOR == "uwp"` (`build.rs`). Never change behaviour for desktop or Android, never use `not(uwp)` to *alter* upstream paths (only to *exclude* deps from UWP).
3. **Marker comment** on every hook so they can be listed with one grep:
   ```rust
   #[cfg(target_vendor = "uwp")] // UWP-PORT: storage root injected by host (D-10)
   return ui::uwp::dirs::get_dirs();
   ```
   ```cpp
   #ifdef GOPHER64_UWP // UWP-PORT: load Dozen directly (D-07)
     PFN_vkGetInstanceProcAddr gipa = g64_uwp_load_dozen();
   #else
   ```
   `git grep -n "UWP-PORT"` must list every **new hook** in upstream files. The recorded historical non-gated exceptions below remain visible in the cumulative diff.
4. **No interleaving.** Hook blocks are contiguous; never sprinkle `cfg` across many lines of an upstream function. If that seems necessary, the function needs a delegation point instead (and possibly an upstream PR adding one — R8).
5. **Formatting.** Format only the lines we touch. No `.clang-format` exists upstream → never run clang-format on upstream C/C++ files. Rust: upstream enforces `rustfmt` — our hunks must already be rustfmt-clean so `cargo fmt --check` produces no diff on upstream lines.

### R4 — Never modify submodules or vendored code

`parallel-rdp/parallel-rdp-standalone`, `retroachievements/rcheevos`, `src/compat/sse2neon`, `android-project/libadrenotools` stay at the commit upstream pins. Workarounds use force-included headers (`/FI uwp/compat/g64_uwp_compat.h`), wrappers, or patches proposed to the submodule's own upstream. Mesa/SDL changes go to **our forks of those projects**, not into gopher64.

### R5 — Desktop and Android must stay byte-for-byte equivalent in behaviour

On every commit to `uwp/main`, all upstream checks still pass unchanged:

```bash
cargo fmt --check
cargo clippy -- -Dwarnings
cargo clippy --no-default-features -- -Dwarnings
cargo build --release
```

Default features, CLI arguments, config schema, save formats and savestate formats are **not** changed. UWP must read and write the same `config.json`, save and state files as desktop (users can move saves between PC and Xbox).

### R6 — Dependencies follow upstream

- Never bump, downgrade or add features to an upstream dependency for the UWP build in the shared tables. UWP-only differences live in the `[target.'cfg(target_vendor = "uwp")'.dependencies]` table.
- When upstream bumps a crate that appears in our target tables, mirror the bump there in the same sync.
- `Cargo.lock`: on conflict take upstream's file, then let Cargo re-resolve our UWP-only crates (`cargo update -p <crate>`). Never hand-merge the lock file.
- `rust-toolchain.toml`: always upstream's. CI installs `rust-src` for whatever version it pins (D-03).

### R7 — Syncs are routine, frequent and merge-based

- Sync at least **weekly**, and immediately when upstream touches a hook file (see the inventory below) or bumps the parallel-rdp submodule.
- `main` ← fast-forward from `upstream/main`; `uwp/main` ← `git merge main`. **No rebases and no force-pushes** of `uwp/main` (history and tags stay valid).
- A sync is complete only when: R5 checks pass, the UWP build passes (`scripts/uwp/build.ps1`), the import audit passes, and — if parallel-rdp moved — the P0 Dozen regression on PC passes ([13](13-testing-debugging.md)).
- Conflict resolution order: (1) take upstream's version of the hunk, (2) re-apply our hook on top, (3) if the hook no longer fits, move the logic further into port-owned code rather than editing more upstream lines.

### R8 — Upstream-first for anything generic

If a change would make sense for upstream (Cargo features for netplay/discord, a sleep abstraction, a Vulkan-loader override hook, a `get_dirs` override), record it as an **upstreaming proposal** in [12 §4](12-upstream-sync.md#4-upstreaming-candidates). When upstream gains an equivalent, **delete our version** in the next sync. The goal over time is a shrinking hook inventory.

> ⚠ **Upstream contribution policy.** Upstream's README states: *"PRs that are vibe coded and/or co-authored by AI agents (Plan/Agent mode) are not permitted. If you are going to submit a PR, it should be scoped to a single feature/improvement."* Therefore agents **never** open PRs, issues or comments on `gopher64/gopher64`, and agent-written code is never submitted upstream. Any upstream contribution is written by hand by the fork maintainer, scoped to a single improvement.

### R9 — Commit hygiene

- Port commits are prefixed `uwp:` (e.g. `uwp: add XAudio2 backend`), sync merges are `Merge upstream vX.Y.Z (<short-sha>)`.
- A commit that touches an upstream file touches **only** the hook needed for its purpose, and its message names the decision (`D-xx`) it implements.
- No unrelated changes in sync merge commits.

### R10 — Measure drift; review each increment

The upstream-file diff is tracked in the inventory below and checked on every sync:

```bash
# all changes to files that exist upstream (port-owned paths excluded)
git diff --stat main...uwp/main -- . \
  ':(exclude)uwp/**' ':(exclude)scripts/uwp/**' ':(exclude)src/ui/uwp/**' \
  ':(exclude)docs/xbox-port/**' ':(exclude)docs/assets/**' \
  ':(exclude).github/workflows/uwp.yml' ':(exclude)CLAUDE.md' ':(exclude)AGENTS.md' \
  ':(exclude)Gopher64UWP.slnx' ':(exclude).claude/**' ':(exclude).opencode/**'
git grep -n "UWP-PORT"
```

For exact per-file insertion/deletion counts, run the same `git diff` command with `--numstat`
instead of `--stat`. Use the same path exclusions for incremental comparisons.

**Historical baseline (2026-12-11, local `main...uwp/main`):** 18 upstream-owned files; 1,166 insertions and 104 deletions (1,270 changed lines). The old 400-line ceiling was exceeded and the 20-file ceiling was nearly exhausted; neither is a pass/fail gate. [D-19](03-decisions.md#d-19) records why.

**Current baseline (2026-12-19, `uwp/main`):** 25 upstream-owned files; 1,292 insertions and 106 deletions. See the R10 inventory below.

**Previous baseline (2026-12-14, `uwp/main`):** 22 upstream-owned files; 1,216 insertions and 104 deletions (1,320 changed lines). Relative to the 2026-12-13 baseline (20 files, +1,188 / -104), D-29 adds I-Cache refill notification in `src/device/cache.rs` (+5 / -0), RSP block-dynarec delegation in `src/device/rsp_cpu.rs` (+10 / -0), IMEM write notifications + `begin_rsp_scope` cleanup in `src/device/rsp_interface.rs` (+12 / -0 net), `/.env` exclusion in `.gitignore` (+1 / -0), and `pub(crate)` visibility on the D-22 test-only oracle seam in `src/ui.rs` (+1 / -1).

For **every proposed change**, measure both the cumulative R10 result and the incremental upstream-owned files and added/deleted lines against the pre-change commit. Review each new hunk for necessity, positive UWP gating, marker, delegation, desktop/Android parity, and upstream sync risk; update the inventory when a hook changes. A growing diff is not automatically acceptable: first reuse an existing port-owned seam or remove obsolete hooks. If a new change cannot meet R1–R9 or R11, stop for a specific decision record **before** editing; do not hide it in the historical baseline. The reviewer reports the incremental delta and any violations, not a failure solely because the baseline is over the old limit.

### R11 — Machine-independent: no absolute paths

The repo must build and work the same on any machine with the workspace layout `<workspace>/gopher64` + sibling repos.

- Sibling repositories are referenced relative to the repo root: `../Ymir`, `../mesa-uwp`, `../SDL3-uwp`, `../meson-uwp`, … Never `D:\…` or any drive/user path.
- Tools are discovered at runtime (`vswhere`, `PATH`, `rustup`, `git rev-parse --show-toplevel`), not hard-coded.
- Machine-specific inputs come from environment variables (`GOPHER64_ROMS`, `XBOX_IP` in the git-ignored `scripts/uwp/xbox.env`) with documented defaults.
- Files that must contain absolute paths (Cargo `links` overrides in `.cargo/uwp-links.toml`, CMake caches, `out/`) are **generated** by scripts and **git-ignored**.
- Check: `git grep -nE '[A-Za-z]:[\\/]'` over port-owned files must return nothing except console-side examples (e.g. `E:\gopher64` drive probes) and documentation of standard install locations via environment variables.

## Upstream-file inventory (R10 current baseline, 2026-12-19)

**D-46 (YODA, 2026-12-28).** Relative to `uwp-d45-before-netplay`, without `Cargo.lock`: six upstream files, +60 / -13. `src/netplay.rs` enters the inventory with UWP-only hooks for the room socket, the wait screen and rollback statistics. The D-09 stub and its gate in `src/lib.rs` are gone, so a sync now has to compile the real netplay module on UWP. On sync, verify the `matchbox_socket` signaller trait, the `ggrs` request and event names, and that `CommandProcessor::hidden_rdram` still exists: `uwp/compat/gpu_memory_read.h` reaches that private member.

**D-45 (YODA, 2026-12-27).** Five upstream files, +47 / -1 relative to `06df579`. `vi.rs` calls `src/ui/uwp/pause.rs` after pending savestates. `interface.cpp` draws the overlay last in the swapchain pass and applies the blit-only settings. `savestates.rs` keeps the current cheats on load, `retroachievements.c` exposes its client and `build.rs` compiles the achievement list. On sync, verify that order, that `GFX_INFO` gained no field that needs live handling, and that the hotkey events (user codes 1 to 3, F12, Alt+digit) still work.

**D-36 (YODA).** One upstream file, +5 / -0 relative to D-35. The offline UWP limiter delegates to `src/ui/uwp/time.rs`. On sync, verify that the first field enters the limiter, host toggles reset its deadline, and rollback bypasses it.

**D-30 through D-35 (YODA).** Relative to `0b528e0`: 9 upstream files, +110 / -6. Against `main`: 25 files, +1,287 / -106. Only desktop unit tests omit RDRAM renderer waits. Review the TLB mirror against map/unmap and state restoration on sync.

Every file below differs from `main`. Counts are insertions/deletions from `git diff --numstat main...uwp/main` with R10 exclusions; update the relevant row after each change. These counts include existing exceptions, not just clean hooks. Port-owned files, including `Gopher64UWP.slnx`, are excluded.

| Upstream-owned file | UWP purpose / exception | + / − |
|---|---|---:|
| `.cargo/config.toml` | UWP compiler target (D-05, D-14) | 10 / 0 |
| `.gitignore` | Generated output and local `.env` exclusions (D-02, D-29) | 7 / 0 |
| `Cargo.toml` | UWP dependency tables (D-05, D-09, D-11, D-15, D-46) | 43 / 9 |
| `README.md` | Port section and screenshots (not gated, documentation only) | 22 / 0 |
| `build.rs` | UWP native build, Dozen, XAudio2, VI allocation and frame timing wrappers, pause menu achievements, git HEAD/tag rerun for `GIT_DESCRIBE` (D-02, D-07, D-08, D-14, D-32, D-33, D-45, D-46) | 124 / 14 |
| `parallel-rdp/interface.cpp` | Dozen, scanout, OSD, probes, inactive renderer guard, Vulkan timing scopes, RDRAM command copy, pause menu overlay and savestate copy (D-02, D-04, D-07, D-12, D-18, D-30, D-45, D-46) | 381 / 2 |
| `parallel-rdp/interface.hpp` | UWP scanout API (D-07) | 4 / 0 |
| `parallel-rdp/wsi_platform.cpp` | CoreWindow WSI and SDL input timing (D-07, D-18, D-33) | 53 / 1 |
| `src/device.rs` | UWP run/resume, TLB mirror initialization and ROM-error handling; non-gated exception below (D-07, D-10, D-14, D-30) | 231 / 33 |
| `src/device/cache.rs` | VR4300 dynarec I-Cache line refill notification + PC oracle test seam (D-22, D-29) | 5 / 0 |
| `src/device/cop0.rs` | Non-serialized TLB mirror (D-30) | 4 / 0 |
| `src/device/cpu.rs` | Native safe-ALU handler installation plus cached block runner (D-23, D-26, D-27, D-28) | 8 / 0 |
| `src/device/events.rs` | Event timing and reuse of valid minimum after insertion or dispatch (D-21, D-31) | 18 / 0 |
| `src/device/rdram.rs` | Aligned RDRAM; non-gated exception below | 146 / 8 |
| `src/device/rsp_cpu.rs` | RSP x86_64 block dynarec fast-path delegation + PC oracle test seam (D-22, D-29) | 10 / 0 |
| `src/device/rsp_interface.rs` | UWP timing, IMEM notifications and checked single-row DMEM transfers (D-21, D-22, D-29, D-31) | 35 / 0 |
| `src/device/tlb.rs` | Mirror TLB map and unmap operations (D-30) | 15 / 0 |
| `src/device/vi.rs` | UWP pacing, VI counter, 0c timing scope, offline field deadlines and pause menu (D-07, D-21, D-36, D-45) | 22 / 0 |
| `src/lib.rs` | UWP entry gating (D-02) | 13 / 1 |
| `src/netplay.rs` | Room socket, wait screen and rollback statistics (D-46) | 27 / 0 |
| `src/retroachievements.rs` | Discord gating (D-09) | 19 / 0 |
| `retroachievements/retroachievements.c` | Client accessor for the pause menu (D-45) | 5 / 0 |
| `src/savestates.rs` | In-RAM menu Resume, cheats kept on load (D-14, D-45) | 27 / 0 |
| `src/ui.rs` | UWP platform, dirs, audio handle and desktop-only test hooks (D-04, D-08, D-10, D-11, D-22, D-29, D-46) | 31 / 2 |
| `src/ui/audio.rs` | XAudio2 shim selection (D-08) | 32 / 24 |
| `src/ui/config.rs` | UWP scaling filter and write errors (D-02, D-10) | 43 / 5 |
| `src/ui/input.rs` | Gamepad delegates and remote input (D-04, D-42) | 15 / 0 |
| `src/ui/video.rs` | UWP window, diagnostics, scanout filter and desktop headless test seam (D-02, D-07, D-09, D-14, D-30) | 64 / 7 |

**D-31 working tree measurement (YODA, 2026-12-19).** Against local `main`, the complete workspace including pre-existing changes has 25 upstream-owned files, +1,238 / -103. This increment adds 15 lines in `events.rs` and 18 in `rsp_interface.rs`, with no deletions. The UWP and desktop test hooks delegate to `src/ui/uwp/dynarec/scheduling.rs`. On sync, check every writer of the event array and verify that RDP checks precede copies and that the DMA register and timing tail remains shared.

**2026-12-19 video increment (YODA).** The UWP-only additions to `parallel-rdp/interface.cpp` add 16 lines relative to the D-31 workspace. They identify timing stages, count DPC input and delegate RDRAM command copies to `uwp/compat/rdp_batch.h`. Recheck alignment, destination capacity, ring wrapping and the 64-bit length unit on sync. The workspace total against local `main` is 25 files, +1,254 / -103. No submodule changes.

**D-32 (YODA, 2026-12-19).** The UWP `build.rs` selection and include path add 10 lines and replace one. The workspace against local `main` totals 25 upstream-owned files, +1,264 / -104. `uwp/compat/vi_source.rs` generates a build-only VI translation unit in Cargo `OUT_DIR` and checks both allocation sites. On sync, review the descriptors, first-use barriers, frame retirement and any change to AA/Divot lifetime. The submodule stays untouched. Other targets still compile its original source.

**D-33 (YODA, 2026-12-19).** The UWP build selects a generated Granite timing unit (`build.rs` +6 / -1). `parallel-rdp/wsi_platform.cpp` (+7 / -1) times the unchanged `SDL_PumpEvents()` call. Workspace total against `main`: 25 files, +1,277 / -106. Review the `PerFrame::begin` wait and cleanup boundaries on sync, and confirm frame fences still cover both compute and graphics before reusing the VI fetch image. Submodules remain unchanged.

### Fidelity deviations requiring ongoing review

**2026-11-05 review:** before the final ignore cleanup, the reviewer found 16 previously existing
files and 881 changed lines, over the 400-line budget against local `main`. The upstream remote was not configured, so that is not
an authoritative upstream comparison. Existing shared ROM/RDRAM fixes remain open exceptions.
Recent gamepad implementation was moved into port-owned files with marked UWP-only hooks; this
reduces new drift but does not resolve the historical budget breach. Prior nonconforming commit
subjects are preserved because the history is already published; future commits use `uwp:`.

**2026-11-24 re-measurement (YODA):** the `upstream` remote is now configured
(`https://github.com/gopher64/gopher64`), and `git merge-base --is-ancestor main upstream/main`
passes: `main` carries no port commits. `main` is 86 upstream commits behind `upstream/main`;
that is pending sync work, not a purity problem. The R10 command above now excludes
port-owned non-code additions (`docs/assets/**`, `AGENTS.md`, `Gopher64UWP.slnx`,
`.claude/**`, `.opencode/**`) so the budget measures only files that exist upstream.
At that date the total was 16 upstream files and about 924 changed lines. The current R10 baseline is in the inventory above.
The breach is historical (P2/P3 instrumentation in `device.rs`, `rdram.rs`, `interface.cpp` and
`video.rs`); reducing it means reviewing now-obsolete diagnostic hooks without disrupting the
verified Xbox rendering path.

Some P2/P3 changes committed on this branch are **not pure cfg-only hooks**. A 2026-11-05 cleanup
pass added the missing `UWP-PORT` markers (C++ Dozen/WSI blocks, `video.rs`/`device.rs` gated
blocks, `config.rs`, `rdp_device_uwp.cpp`) and tagged the genuine non-gated bug fixes in-code as
**upstream-PR candidates** rather than reverting them (reverting would reintroduce bugs that only
reproduce on Xbox, which this machine cannot test). What remains to reconcile:

- **Upstream-PR candidates (non-gated, affect desktop/Android, keep for now, propose upstream by
  hand):**
  - `src/device/rdram.rs` `AlignedRdram`: fixes a real UB/heap crash (a 64 KiB-aligned pointer was
    freed through a byte-aligned `Vec<u8>` layout). Savestate postcard bytes are preserved — proven
    by the `previous_savestate_encoding_round_trips` test. In-code note added at the struct.
  - `src/device.rs` `swap_rom` / `get_rom_contents` / `run_game`: return `None`/`Result` instead of
    panicking on short/odd/missing/malformed input and on video-init failure. Changes the
    desktop/Android failure path. In-code notes added. `src/ui/config.rs` also reports previously
    ignored save-write errors (same spirit).
- **Resolved in the cleanup (now marked, lower concern):**
  - `parallel-rdp/interface.cpp`, `wsi_platform.cpp`: Dozen WSI + native-logging blocks now each
    carry a `UWP-PORT` marker; logic unchanged.
  - `src/ui/video.rs`, `src/device.rs`: UWP bring-up diagnostics and the gated error-vs-panic
    branches now carry markers. These logs supported P3 console validation; the visual distortion
    is fixed. Remove only after checking no live diagnostic still depends on them.
  - `uwp/compat/rdp_device_uwp.cpp`: clarified — it does **not** modify the submodule; it is a
    translation unit that `#define`s `getenv` to a Win32 lookup and then `#include`s the unmodified
    submodule `rdp_device.cpp`. `build.rs` compiles it instead of the submodule file on UWP. R4 is
    not violated (no submodule edit); marker added.
- **Still open:** `scripts/uwp/SDL3-pointer-access.patch` applies a local patch to an isolated
  generated SDL snapshot, not the sibling repo or submodule. Should be upstreamed to the SDL fork,
  not treated as a permanent exemption (owned by the console/VS machine that produced it).

The cumulative upstream diff exceeded the former 400-line ceiling because of the above.
These deviations remain tracked, not newly approved; see D-19 and
[17](17-p2-implementation-handoff.md) for reproduction and historical validation.

## PR / commit checklist for `uwp/main`

- [ ] Logic lives in port-owned files; upstream files only received hooks
- [ ] Every upstream hook has a `UWP-PORT:` marker with a decision ID
- [ ] No submodule pointer changes except those coming from upstream
- [ ] No formatting/renaming/reordering of upstream code
- [ ] `cargo fmt --check`, both `cargo clippy … -Dwarnings`, `cargo build --release` pass
- [ ] UWP build + import audit pass
- [ ] Hook inventory above updated if an upstream file was touched
- [ ] R10 cumulative and incremental file/line counts recorded; every new upstream hunk justified and inventoried
