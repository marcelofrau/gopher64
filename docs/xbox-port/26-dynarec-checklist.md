# VR4300 dynarec: implementation checklist

Planning baseline: `9400efa`, 2026-12-11. No implementation gate has passed. [Doc 26](26-dynarec-plan.md) gives the design background. This file defines the order of work. Maintain it in place.

## What the evidence supports

The [December 7 handoff](memory-handoff.md) records 43.2 VI/s for GoldenEye and 37.5 VI/s for Cruis'n USA at 1×. Neither run measured VR4300 execution separately. Do not equate residual frame time with CPU execution. Executable memory, package installation with the new capability, estimated speedups and the four-game compatibility claim still require tests.

The oracle is `src/device/cpu.rs::run`. Translation failure skips the normal retirement path. Cached fetch in `src/device/cache.rs::icache_fetch` **executes** the selected handler. Calling it to inspect a word and then running generated code would execute the instruction twice. Cache fill and writeback charge cycles. A compiler must not fetch future instructions speculatively through side-effecting handlers.

At the planning baseline, R10 against local `main` reports 18 files, 1,166 insertions and 104 deletions (1,270 changed lines). The residual calculation lives in `uwp/compat/g64_diag.cpp`; `src/device/rsp_interface.rs::do_task` calls the RSP runner. Use these sites to establish timer boundaries.

## Working agreement

Work in order, one checkbox per change. Keep the interpreter default; keep generated code, pointers and counters outside serialized state. Do not change desktop release behavior. A PC-only test entry is acceptable; it must exercise the same emitter as UWP. No new dependency, renderer change or RSP compiler is required for the first VR4300 block.

For code changes, run the focused regression and existing `cargo test --lib --locked` with the pinned toolchain. Build the Release UWP staticlib with `scripts/uwp/build.ps1`, then the host with `scripts/uwp/build-host.ps1`; inspect the import audit and distinguish skipped targets from passes. Only the user performs F5 through `Gopher64UWP.slnx` (Release | x64). Record commit, package, machine, scene, settings, expected/actual result and first divergence in the handoff. Leave a checkbox open if its required evidence is missing.

### 0 — Prove the platform and establish a baseline

- [x] **0a — Hook inventory (2026-12-11, YODA; planning only).** Run R10 from [the fidelity rules](00-upstream-fidelity-rules.md). Record the cumulative baseline and proposed incremental files/lines; list each new hook, its gate and delegation. D-19 retired the old 20/400 pass/fail ceilings, not the requirement to justify and review each hunk. Update the inventory before changing upstream code; request a separate decision first if a hook needs another exception. The proposal and open approval are below; this checkbox does not approve any hook or unblock 0b without the user's go-ahead.
- [x] **0b — Package smoke (2026-12-12/13, YODA).** The Release package declares `codeGeneration` and runs the fixed W^X arithmetic startup test automatically. Retail Xbox package `0.2538.633.6746` logged `jit-smoke: PASS (ret=142)` before normal game boot. No LocalState marker is required.
- [x] **0c — Timing (2026-12-13, YODA).** Temporary UWP-only RSP/pacing timers were verified in the final package and on retail Xbox. Fresh 120-sample windows were captured for SM64, Mario Kart 64, Cruis'n USA, GoldenEye 007 and Perfect Dark. CPU-plus-unmeasured work dominates slow games; RSP and renderer work do not. The residual is not isolated VR4300 time. Evidence below supports advancing to the 1a oracle, not skipping it or enabling a JIT. No runtime file, environment toggle or marker endpoint was used.

#### 0b PC build complete; retail gate open (2026-12-11, YODA)

The host runs the fixed x64 test automatically during every startup. It writes a six-byte `mov eax, ecx; add eax, 42; ret` sample to a new RW allocation, changes it to RX, flushes the instruction cache, calls it with 100, checks 142 and releases the allocation. Any failed API, unexpected prior protection or wrong return value logs `jit-smoke: FAIL step=...` and exits before game launch; cleanup failure is also logged. A successful test logs `jit-smoke: PASS (ret=142)` and then follows the normal boot path. No LocalState marker is required; do not uninstall the app or delete its `LocalState`.

The `codeGeneration` declaration was found **exactly once inside the built MSIX** (`0.2536.1039.54448`, SHA-256 `DCB80E1C529C1B29FCF83BF1BF97F6B64C23E6E3838AAE00F1DA547168D75675`). Release staticlib, Release host/MSIX, import audit, the focused manifest/startup test, pinned-toolchain Clippy and 9 Rust library tests passed on YODA. Module audit is not Xbox API validation. `cargo fmt --check` reports a pre-existing, untouched formatting hunk in `src/ui/config.rs:167`; this change did not touch it. See the [dated handoff](memory-handoff.md) for the initial toolchain mismatch and existing build warnings.

**Retail result:** package `0.2538.633.6746` ran on the Xbox, logged
`jit-smoke: PASS (ret=142)`, and booted normal games. 0b passed.

**0c retail evidence (one fresh 120-sample window per game, decision gate):**

| Game | VI/s range / current | frame p50/p95 | CPU+unmeasured p50/p95 | RSP µs/call | Result |
|---|---:|---:|---:|---:|---|
| Super Mario 64 | ~60 / 60 | 14.46 / 24.95 ms | 7.61 / 18.41 ms | 3.364 | Stable with short drops |
| Mario Kart 64 | ~59.5 / 59.5 | 15.57 / 34.57 ms | 8.18 / 29.48 ms | 2.728 | Tail is CPU residual |
| Cruis'n USA | 32–52 / 51.5 | 19.94 / 20.49 ms | 16.51 / 16.72 ms | 1.572 | CPU-bound, pacing nearly absent |
| GoldenEye 007 | 31.5–47.5 / 42.7 | 19.67 / 31.53 ms | 14.11 / 19.64 ms | 3.078 | CPU-bound |
| Perfect Dark | ~35 / 35 | 28.21 / 35.60 ms | 18.28 / 23.30 ms | 1.122 | CPU-bound |

RSP and renderer stages do not explain the slow games. These windows prove a CPU-plus-unmeasured
bottleneck sufficient to justify the oracle/JIT investigation; they do not isolate VR4300 time
and do not satisfy a three-run statistical performance claim.

#### 0a inventory and proposed R10 decision (2026-12-11)

Measured, not estimated: on `uwp/main` at pre-change `HEAD` `53876be`, the exact R10 `git diff --numstat main...uwp/main` exclusions in [the fidelity rules](00-upstream-fidelity-rules.md#r10--measure-drift-review-each-increment) give **18 upstream-owned files, +1,166 / -104 = 1,270 changed lines**. This matches the last measurement; the difference is **zero**. This is a local `main` baseline, not a comparison with an unmerged remote. This 0a documentation change adds **0 upstream-owned files, +0 / -0**. The baseline inventory in doc 00 remains unchanged; add the proposed rows only when the hooks actually land.

| Later step | Upstream-owned hook site and symbol | Why; port-owned alternative/delegation | Estimated upstream delta |
|---|---|---|---|
| 0b package smoke | **None.** | The separately approved startup smoke lives in `uwp/host/main.cpp`, and the capability lives in `uwp/Package.appxmanifest.in`. The later compiler's memory layer belongs under `src/ui/uwp/dynarec/`. No core, renderer or import-audit hook is justified. | 0 files, +0 / -0. 0a did not authorize manifest work; the user authorized 0b separately. |
| 0c frame interval / CPU residual | **No new upstream hook.** | The existing gated `src/device/vi.rs::vertical_interrupt_event` call to `src/ui/uwp/diag.rs::note_vi_pulse` can anchor warmed VI-to-VI intervals. Subtract separately measured RSP, pacing and renderer waits; label the remainder **CPU plus unmeasured work**, not VR4300 execution. Do not instrument every interpreted instruction or claim isolated CPU time without a proven need and separate hook review. | 0 files touched, +0 / -0 lines. |
| 0c RSP time | `src/device/rsp_interface.rs::do_task`, immediately around `rsp_cpu::run` (new upstream file in R10). | A gated port-owned scope/timer measures actual RSP wall time, not the returned guest-cycle `timer`; `src/ui/uwp/diag.rs` accumulates it. Instrumenting only the host or `/perf` cannot distinguish nested RSP execution from VR4300 time. | ~+4–8 / -0 lines. |
| 0c pacing | `src/device/vi.rs::update_screen`, around its existing `speed_limiter(device)` call (already in R10). | A gated port-owned scope measures limiter wait, without changing its behavior; the existing `src/ui/uwp/time.rs::precise_sleep` is an alternative for UWP sleep alone, but misses limiter work and other timing paths. Existing `uwp/compat/g64_diag.cpp::g64_uwp_probe_get_perf` holds frame, scanout, blit, present and RDP waits; extend it and the port-owned diagnostic bridge, not `parallel-rdp/interface.cpp`. Report unmeasured time as **residual**, not proven VR4300 time. | ~+5–10 / -0 lines. |
| 1b first native instruction | `src/device/cpu.rs::map_instructions` (new upstream file in R10). | One guarded delegation to `src/ui/uwp/dynarec/` conditionally replaces **one** decoded handler (candidate: nontrapping `ori`), preserving `cpu::run`'s translation, cached/uncached fetch, branch state and retirement. The port handler uses the original interpreter handler when disabled or native execution fails. Port-only `device.rs::run_game` could wrap `cpu::run`, but would duplicate its fetch/retirement loop or execute twice; do not use it. `cache.rs::icache_fill` and `savestates.rs::load_savestate` both call `decode_opcode`, which uses the installed handler table; validate reset/load and interpreter fallback in 1a/1b. | 1 file touched, 1 new in R10; ~+2–4 / -0 lines; **not** part of 0a or 0b. |

Every proposed Rust hook needs `#[cfg(target_vendor = "uwp")]`, a `UWP-PORT` marker with a **newly recorded, approved decision ID**, and delegation into `src/ui/uwp/`. Do not reuse D-19 as authorization for JIT code. Keep opt-in timers, code cache, handler state and counters outside serialized `Device`; preserve the interpreter default and desktop/Android behavior. No hooks are proposed in `cpu_instructions.rs`, `cache.rs`, `savestates.rs`, `rdram.rs`, DMA, TLB or COP0 for the smoke test or first native instruction. Reassess reuse/invalidation hooks only in later checklist items, after evidence; do not preapprove them.

**Estimates only:** 0c would touch **2 upstream-owned files**, add **1 new file** to R10, and change ~+9–18 / -0 lines. The later 1b candidate would touch **1 upstream-owned file**, add **1 new file** to R10, and change ~+2–4 / -0 lines. If both were implemented unchanged, R10 would be **20 files, +1,177–1,188 / -104 = 1,281–1,292 changed lines**; these figures are not measured diffs and must be replaced with actual incremental `--numstat` and a hook-by-hook review before each code change. Port-owned lines and the later manifest edit are outside R10.

**Decision requested, not granted:** approve or revise this minimal, positively gated hook inventory under R10/D-19 before implementation. Record a separate decision for the JIT hooks before adding any marker; if a hook cannot obey R1–R9/R11, request an explicit exception decision before editing that upstream file. Approval of 0a does not prove executable-memory support or authorize advancing to 0b without its separate go-ahead.

### 1 — Prove one instruction before compiling a block

- [x] **1a — Interpreter oracle on PC (2026-12-13, YODA).** The test-only oracle runs the real `ori` dispatch through `cpu::run`, compares PC, branch state, GPRs, HI/LO, COP0/COP1 and the canonical serialized `Device` state, and verifies the 33-cycle fetch/retire result. A translation-fault fixture proves zero normal retirements, the 0x80000180 vector and two fault cycles. A controlled GPR mismatch reports guest PC, opcode, first field and both values. Focused oracle tests and the full pinned `cargo test --lib --locked --no-default-features` suite pass 12/12. Production interpreter and savestate encoding are unchanged. D-22 authorizes this test-only oracle; 1b remains blocked until its native-instruction/fallback design is separately approved.
- [x] **1b — First native instruction (2026-12-13, YODA).** `D-23` generates one x64 `ori` handler with strict W^X and unconditional interpreter fallback. PC tests pass normal, immediate-boundary/source=destination, setup-failure fallback, disabled fallback and zero-register reset cases. Retail package `0.2538.768.28441` booted SM64 with JIT explicitly off at 60 VI/s; live enable then executed `1,673,290` native `ori` calls with zero fallbacks, normal visual/gameplay/audio reported by the user, and 60 VI/s before restore to off. No blocks, reuse, linking, raw guest-byte execution or savestate changes exist. This does not claim speedup or validate any other opcode. After this retail proof, UWP defaults `ori` native to on; `/mode?dynarec=0` remains the live kill switch and automatically falls back on setup failure.
- [x] **1c — Interpreter exit (2026-12-13, YODA; D-24).** PC tests compare the JIT-installed and interpreter-only tables for reserved `ori`-adjacent dispatch in uncached and cached fetch paths. A TLB fetch fault redirects to the exception vector before dispatching the faulting opcode; the sentinel observes no dispatch at the original PC. Event tests cover equality (no trigger) and one cycle past the deadline (trigger), proving the original strict `>` boundary. Five focused 1c tests and the full 22-test suite pass with no production CPU hook or new native opcode.
- [ ] **1d — Grow integer coverage.** Cruis'n profiling (`0.2538.829.39121`, 2,420 frames) selected `addiu` as the next opcode: `p09=223,751,396` executions. `lw` and `sw` are more complex memory operations; `s00` is common but includes shift semantics. Implement the first safe integer family: `addiu`, `sll`, `addu`, `subu`, `and`, `or`, `xor` and `nor`, with 32-bit sign/wrap, 64-bit bit operations, shift-edge and zero-register tests. Keep memory/control ops interpreted and add no block/reuse. Existing `ori` remains native. Then reprofile one slow game; block construction remains out of scope until integer instruction coverage and oracle evidence pass.
- [x] **1d+ — Straight-line cached ALU blocks.** D-27 fused same-line ALU, but Xbox showed no useful speed gain because it still called native handlers per instruction. Keep its oracle/event tests as regression coverage.
- [ ] **2a — Cached native basic blocks.** D-28 compiles 2–8 supported instructions into one W^X x64 function. Inline ALU; call authoritative handlers for `lw/sw` and `mfc0/mtc0`; include `j/jal/beq/bne/jr/jalr` plus one delay slot. Stop at unsupported, cross-line, nested control flow or exception. Check events after each instruction, validate the i-cache signature, bound page/cache use and expose block/compile counters. Differential tests cover ALU, memory, TLB fault, branch delay and event exit.
- [ ] **2b — Profile block impact.** Run one Xbox package for Cruis'n against the 34.5 VI/s block-stage baseline. Require nonzero compiled/block counters and compare CPU residual before expanding cross-line linking or FPU.
- [ ] **1e — Control flow and memory.** Add branches and delay slots first; then add memory through existing translation/cache handlers. Compare taken, not-taken, branch-likely annulment, delay-slot fault (EPC/BD), cached miss, unaligned access and MMIO side effects. Keep unsupported combinations interpreted.

### 2 — Prove reuse before optimizing

- [ ] **2a — Stale code.** Before enabling reuse, key or validate against the guest-visible instruction source and translation context. Test same virtual address after remap, cached versus uncached aliases, CPU and DMA writes, I-cache invalidation and cheats. Cached execution must retain old instructions for exactly as long as the interpreter does. If coverage is incomplete, disable reuse for that path.
- [ ] **2b — Lifetime and compatibility.** Discard compiled state on ROM exit, reset, state load and backend switch at a CPU safe point. Test A→B→A ROM changes, existing savestate load, cross-backend save/load and menu Resume. Verify repeated arena exhaustion falls back cleanly; never publish partial blocks.
- [ ] **2c — Xbox parity.** User boots SM64, Mario Kart 64, GoldenEye and Cruis'n USA with each backend. Record gameplay, audio, saves and per-game outcome. A boot screen alone does not pass. Compare the same scenes used in 0c before proceeding.
- [ ] **2d — Optimize one cost at a time.** Profile fallback and miss counts. Try register caching, D-cache hit path, soft TLB and writable link slots as separate changes only where measured. Test helper spills, dirty writeback/DMA, ASID/permission faults and invalidated linked targets respectively. Rerun parity and warmed A/B for each; drop changes with no repeatable benefit. Report the 60 VI/s and p95 targets as met or missed.

### 3 — COP1 and release decision

- [ ] **3a — COP1.** Keep the interpreter helper until native instructions match under CU1/FR changes, rounding modes, NaNs, exceptions and flag updates. Test each family against raw register bits and control flags. Leave failing cases interpreted.
- [ ] **3b — Long run.** Accumulate at least 10 million compared blocks across deterministic workloads. Record counts per workload, native coverage, fallback rate and zero unexplained mismatches. Repeat the four-game retail matrix with diagnostics off for the final timings. Report cold compile stalls separately from steady state.
- [ ] **3c — Review.** Present correctness, memory ceiling, performance, savestate and fallback evidence. User decides whether to ship opt-in or change the default. Phase 4 (RSP) needs separate approval and measured `rsp_ms > 3.5 ms` after Phase 3.

## Prompt for the next implementation session

Use the current main-session model for bounded implementation items. Delegate lookups and build receipts per [doc 24](24-opencode-agents-and-models.md). Escalate unresolved ABI, exception-timing or cache-coherence decisions to `github-copilot/mai-code-2#medium` or higher with the failing fixture and first divergence; never weaken the gate to fit the model.

> Read `AGENTS.md`, `CLAUDE.md`, the current handoff and this checklist. Implement only the first authorized open item whose prerequisites passed. Start with 0a if none have passed. Name its files, test and expected evidence before editing. On a mismatch, save the smallest reproducer and stop expanding opcode coverage. If a hardware gate is pending, report the exact F5 test and leave the gate open. Update this checklist and the English handoff, run fidelity review, commit only your changes, and report the next item in Portuguese. Do not push.
