# VR4300 0c Timing Tasks

- [x] D-21: record 0c timing authorization and compile-time-only boundaries.
- [x] Update `docs/xbox-port/26-dynarec-checklist.md` 0c evidence/status.
- [x] Add RSP wall-time hook in `src/device/rsp_interface.rs` with UWP delegation.
- [x] Add pacing wall-time hook in `src/device/vi.rs` with UWP delegation.
- [x] Add temporary UWP aggregate counters to `src/ui/uwp/diag.rs`.
- [x] Extend existing port-owned `/perf` JSON only; no renderer hunk.
- [x] Run focused marker-removal test and format checks for changed Rust files.
- [x] Build UWP staticlib and Release host/MSIX; run import audit and binary checks.
- [ ] Fidelity review and logical commit.
- [ ] User runs three warmed 30–60 s samples for SM64, Mario Kart 64 and GoldenEye at 1×.
- [ ] Record per-game VI/s, frame p50/p95, RSP ms, pacing ms, renderer ms and residual.
- [ ] Remove temporary 0c instrumentation after evidence is captured.
- [ ] Stop: approve 1b only if evidence supports isolated-cost decision.
