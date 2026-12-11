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

- [ ] **0a — Hook inventory.** Run R10 from [the fidelity rules](00-upstream-fidelity-rules.md). Record the cumulative baseline and proposed incremental files/lines; list each new hook, its gate and delegation. D-19 retired the old 20/400 pass/fail ceilings, not the requirement to justify and review each hunk. Update the inventory before changing upstream code; request a separate decision first if a hook needs another exception.
- [ ] **0b — Package smoke.** In the existing host, add the manifest capability and an opt-in fixed arithmetic self-test. Use the documented write-then-execute lifecycle, check each result, free on every exit. Verify final manifest, import audit, normal interpreter boot and `jit-smoke: PASS (ret=142)` on retail Xbox. If denied, log the failing operation and error; stop here. Do not relax page protections.
- [ ] **0c — Timing.** Instrument the existing CPU/RSP paths with opt-in aggregate timers. Separate RSP, pacing and renderer waits; identify any remainder as residual. Compare instrumentation off/on in the same scene. Record three equal-duration warmed runs per game at 1×, VI/s and frame-time p50/p95. If VR4300 is not a material cost, return to the user before building the compiler.

### 1 — Prove one instruction before compiling a block

- [ ] **1a — Interpreter oracle on PC.** Start identical deterministic guest states; compare after a bounded retirement unit. Compare PC, branch state/target, GPRs, HI/LO, COP0, COP1, cycles, next event, cache lines and touched memory. Include a translation fault with zero normal retirements. Inject one mismatch and verify the report names guest PC, opcode, first differing field and both values.
- [ ] **1b — First native instruction.** Start with one nontrapping integer operation, no block reuse or chaining. Check normal and zero-register destinations, including a following read of zero. Compare through the oracle; check host ABI preservation and stack alignment. No raw guest bytes may be executed as host instructions.
- [ ] **1c — Interpreter exit.** For unsupported operations return before side effects so the interpreter performs exactly one complete fetch, dispatch and retirement. Compare unsupported first/middle/last instructions, cached/uncached fetch and a fetch fault. Verify JIT-off and failed cache allocation run the interpreter.
- [ ] **1d — Grow blocks.** Add integer families separately. Stop at unknown, page, fetch-mode or control-flow boundaries. Until fetch equivalence is proved, use one-instruction blocks. Test overflow traps versus wrapping operations and an event becoming due halfway through a block; match the interpreter's strict `>` comparison.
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

For bounded implementation items, select `openai/gpt-6.2-sol#medium` as the main session model. Delegate lookups and build receipts per [doc 24](24-opencode-agents-and-models.md). Escalate unresolved ABI, exception-timing or cache-coherence decisions to `openai/gpt-6.2-astra#high` with the failing fixture and first divergence; do not let the smaller model weaken the gate.

> Read `AGENTS.md`, `CLAUDE.md`, the current handoff and this checklist. Implement only the first authorized open item whose prerequisites passed. Start with 0a if none have passed. Name its files, test and expected evidence before editing. On a mismatch, save the smallest reproducer and stop expanding opcode coverage. If a hardware gate is pending, report the exact F5 test and leave the gate open. Update this checklist and the English handoff, run fidelity review, commit only your changes, and report the next item in Portuguese. Do not push.
