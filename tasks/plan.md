# Implementation Plan: VR4300 Dynarec 0c Timing Baseline

## Overview

Measure interpreter CPU cost without claiming VR4300 execution has been isolated. 0c uses opt-in UWP-only timers and existing VI-pulse, RSP and `/perf` boundaries.

## Scope

- SM64, Mario Kart 64 and GoldenEye 007 at 1× scaling.
- Three warmed runs per game, 30–60 seconds per run, with temporary UWP-only instrumentation active in this diagnostic build.
- Record VI/s, frame-time p50/p95, RSP wall-time, pace-wait wall-time, renderer wait and residual.
- Label residual `CPU + unmeasured work`, never isolated VR4300 time.
- No JIT, dynarec, renderer, RSP compiler or desktop behavior change.

## Architecture Decisions

- Use existing `src/device/vi.rs::vertical_interrupt_event` as the VI interval anchor.
- Add a gated wall-time scope around `src/device/rsp_interface.rs::do_task`.
- Add a gated wall-time scope around `src/device/vi.rs::speed_limiter` wait path.
- Feed counters through `src/ui/uwp/diag.rs` and the existing C++ `/perf` bridge.
- Compile temporary timing hooks directly into UWP diagnostic builds; no runtime marker, file or probe endpoint.
- Keep counters outside serialized `Device` state and remove instrumentation after 0c.

## Task List

### Phase 1: Plan and gates
- [ ] Task 1: Add D-21 decision and update 0c checklist wording.
- [ ] Task 2: Inventory exact upstream hooks and measured incremental drift.
- [ ] Checkpoint: plan and fidelity review pass.

### Phase 2: Instrumentation
- [ ] Task 3: Add opt-in RSP wall-time counter in `rsp_interface.rs` delegated to `src/ui/uwp/diag.rs`.
- [ ] Task 4: Add opt-in pacing wall-time counter in `vi.rs` delegated to `src/ui/uwp/diag.rs`.
- [ ] Task 5: Extend the port-owned `/perf` JSON with RSP, pacing and residual aggregates.
- [ ] Checkpoint: PC checks and Release UWP staticlib/host/MSIX pass.

### Phase 3: Retail timing
- [ ] Task 6: User runs the hardcoded diagnostic build in three games.
- [ ] Task 7: Record three 30–60 second warmed runs per game in the handoff.
- [ ] Task 8: Remove temporary timing instrumentation after 0c evidence is captured.
- [ ] Checkpoint: stop and decide whether residual is enough for 1b.

## Acceptance Criteria

- Runs use the same ROM, scene, 1× scaling and warmed state.
- Each game has three runs and p50/p95 frame times.
- RSP and pacing values separate nested and wait work.
- Renderer wait comes from the existing `/perf` stage accounting.
- Residual is explicitly incomplete, not VR4300-only time.
- Timing overhead stays isolated to the temporary UWP diagnostic build.

## Risks

- Warming and timing jitter invalidate short samples: use 30–60 second runs and preserve raw logs.
- RSP wall-time overlaps CPU work: report RSP separately and never subtract it twice.
- Pacing sleep can include scheduling variance: report p50/p95 and same-scene comparison.
- Residual may remain too small or noisy: stop at 0c and reject dynarec work.

## Rollback

- Disabled instrumentation restores interpreter behavior.
- No savestate, ROM, config or renderer format changes.
