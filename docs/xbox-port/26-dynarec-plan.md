# 26 — x86_64 Dynarec (JIT) Feasibility & Engineering Plan

> **Status:** Design study only. No executable-memory or VR4300 JIT test on retail Xbox yet. For implementation, follow the [execution checklist](26-dynarec-checklist.md); its gates supersede the preliminary estimates below.
> **Date:** 2026-12-07 (investigated on `YODA`)
> **Target:** Xbox Series X|S (`x86_64-uwp-windows-msvc`, AMD Zen 2 @ ~3.6 GHz, UWP Dev Mode)
> **Related rules & decisions:** [00 — Upstream Fidelity Rules](00-upstream-fidelity-rules.md), [D-01](03-decisions.md#d-01), [D-02](03-decisions.md#d-02), [D-03](03-decisions.md#d-03), [R-05](09-risks.md)

---

## Executive Summary

**Candidate design:** preserve the interpreter, fork fidelity rules and existing savestates. None of the speedups, CPU percentages, hook counts or JIT compatibility claims below are measured results.

1. **Phase 0 tests whether Xbox UWP Dev Mode permits x86_64 JIT** when `<rescap:Capability Name="codeGeneration" />` is added to `uwp/Package.appxmanifest.in` and executable memory uses strict **W^X** transitions (`VirtualAllocFromApp` `PAGE_READWRITE` -> `VirtualProtectFromApp` `PAGE_EXECUTE_READ` -> `FlushInstructionCache`). `PAGE_EXECUTE_READWRITE` is rejected by `VirtualProtectFromApp`. All required symbols already resolve through `windowsapp.lib` into `api-ms-win-core-*` forwarders that pass `scripts/uwp/audit-imports.ps1` unchanged.
2. **Hypothesis: VR4300 dominates CPU time, with additional TLB lookup cost in Rareware titles.** GoldenEye 007 (`43.2 VI/s`, `other_ms = 16.07 ms avg / 20.15 ms p50`) executes game code from TLB-mapped virtual addresses (`0x7F00_0000..0x7FFF_FFFF`), causing `FxHashMap<u64, TlbLut>` lookups (`src/device/tlb.rs:254,261`) on **every instruction fetch** plus loads/stores. RSP already pre-decodes IMEM and uses AVX2/SSSE3 intrinsics (`-C target-cpu=x86-64-v3 -Z tune-cpu=znver2`). Phases 1–3 should target **VR4300 only**.
3. **Zero `Device` layout or savestate churn.** Rust 1.99.1 supports compile-time `std::mem::offset_of!(device::Device, ...)`, so the JIT can address `Device` fields directly without adding `#[repr(C)]` to upstream structs. Keeping JIT state external to `Device` (owned by `src/ui/uwp/dynarec/`) preserves byte-identical `postcard` savestates by design; exact hooks still need D-19 incremental review.

---

## 1. Xbox UWP Dev Mode Feasibility

### 1.1 Manifest Capability (`uwp/Package.appxmanifest.in`)

- `xmlns:rescap` and `IgnorableNamespaces="uap rescap"` are **already declared** (`uwp/Package.appxmanifest.in:4-5`).
- `<Capabilities>` (`uwp/Package.appxmanifest.in`) declares `internetClient`, `privateNetworkClientServer`, `uap:removableStorage`, `rescap:runFullTrust`, `rescap:broadFileSystemAccess`, `rescap:expandedResources` and, since 0b, `rescap:codeGeneration`.
- **0b package verification on YODA:** the built Release MSIX declares `rescap:codeGeneration` exactly once:
  ```xml
  <rescap:Capability Name="codeGeneration" />
  ```
- Both `scripts/uwp/prepare-host.ps1:54-58` (`Gopher64UWP.slnx` / `uwp/gopher64-uwp.vcxproj:82,97`) and `uwp/CMakeLists.txt:16` stamp `Package.appxmanifest` from `uwp/Package.appxmanifest.in`, so no build-script changes are needed.

### 1.2 Required Win32 / AppContainer APIs & W^X Rules

| API | Header | Import Lib | Resolved Runtime DLL (`WindowsApp.lib`) | UWP / Xbox Constraint |
|-----|--------|------------|-----------------------------------------|-----------------------|
| `VirtualAllocFromApp` | `memoryapi.h` | `windowsapp.lib` | `api-ms-win-core-memory-l1-1-3.dll` | Allocates `MEM_RESERVE \| MEM_COMMIT` with `PAGE_READWRITE` (or reserves `PAGE_NOACCESS`). **Cannot** pass `PAGE_EXECUTE*` at allocation time. |
| `VirtualProtectFromApp` | `memoryapi.h` | `windowsapp.lib` | `api-ms-win-core-memory-l1-1-3.dll` | Requires `rescap:codeGeneration`. Allows `PAGE_EXECUTE` and `PAGE_EXECUTE_READ`. **`PAGE_EXECUTE_READWRITE` and `PAGE_EXECUTE_WRITECOPY` always fail.** |
| `FlushInstructionCache` | `processthreadsapi.h` | `windowsapp.lib` | `api-ms-win-core-processthreads-l1-1-1.dll` | Required by contract after writing machine code and switching pages to `PAGE_EXECUTE_READ`. |
| `VirtualFree` | `memoryapi.h` | `windowsapp.lib` | `api-ms-win-core-memory-l1-1-0.dll` | Releases or decommits the code cache on ROM exit. |

### 1.3 W^X Code-Cache Strategy (Zero Steady-State Syscall Overhead)

**Frontier-page arena (32 MiB reserved, 4 KiB committed pages):**
1. Reserve 32 MiB via `VirtualAllocFromApp(nullptr, 32 << 20, MEM_RESERVE, PAGE_NOACCESS)`.
2. Emit each newly compiled basic block into a stack/heap scratch buffer (`[u8; 4096]` in normal `RW` memory) first.
3. Copy finished block bytes into the **active 4 KiB frontier page** of the code cache:
   - Toggle **only** the frontier 4 KiB page `PAGE_EXECUTE_READ -> PAGE_READWRITE`, `memcpy` the block, toggle `PAGE_READWRITE -> PAGE_EXECUTE_READ`, and call `FlushInstructionCache(GetCurrentProcess(), dst, len)`.
   - All previously filled 4 KiB code-cache pages stay permanently `PAGE_EXECUTE_READ`.
4. **Block linking under W^X:** Route exits through a `PAGE_READWRITE` jump-pointer table (`jmp qword ptr [r14 + slot*8]`, 1 indirect branch predicted by Zen 2's BTB) instead of patching sealed `RX` pages.
5. Once a scene's working set compiles (~1,500–3,000 blocks = ~512 KiB–1.5 MiB), `VirtualProtectFromApp` calls drop to **0 per frame**.

### 1.4 `audit-imports.ps1` & Win64 ABI Requirements

- **Import audit:** `scripts/uwp/audit-imports.ps1:28-29` blocks desktop/debug CRT DLLs. `uwp/gopher64-uwp.vcxproj:60` already links `windowsapp.lib`. The `api-ms-win-core-memory-l1-1-*` and `api-ms-win-core-processthreads-l1-1-1.dll` imports **pass `audit-imports.ps1` unchanged**.
- **Later Rust FFI link rule (if the compiler reaches Phase 1):** Bind these 4 APIs in Rust via `#[link(name = "windowsapp")] unsafe extern "system"` under `cfg(target_vendor = "uwp")` (standard `kernel32` `VirtualAlloc`/`VirtualProtect` on desktop for PC lockstep tests). The opt-in Phase 0 smoke runs in the existing C++ host instead; no Rust JIT API binding is needed for it.
- **Win64 stack & unwind:** UWP builds with `-Zbuild-std=std,panic_abort`, so dynamic `.pdata` unwind registration is unnecessary as long as Rust helper trampolines are `extern "C"` with `panic = "abort"`. The JIT prologue must keep `RSP` 16-byte aligned and reserve 32 bytes of Win64 shadow space before every `call`.

---

## 2. gopher64 Architecture Fit (VR4300 vs RSP)

### 2.1 Exact VR4300 Execution Loop & Hardware Semantics

Every iteration of `device::cpu::run` (`src/device/cpu.rs:253-307`) executes:
1. `device.cpu.gpr[0] = 0` (`cpu.rs:256`).
2. Address translation (`cpu.rs:258-265`, `tlb.rs:246-272`): KSEG0/KSEG1 mask `phys = pc & 0x1FFF_FFFF`; all other segments (including GoldenEye's `0x7F00_0000..0x7FFF_FFFF` code) do an `FxHashMap<u64, TlbLut>` lookup per instruction fetch.
3. Instruction fetch (`cpu.rs:267-276`, `cache.rs:64-74`): 512-line direct-mapped `memory.icache` or uncached `memory_map_read`.
4. Branch & delay-slot state machine (`cpu.rs:278-301`, `exceptions.rs:160-168`): 7 `BranchState::State` variants; any faulting callout from a delay slot must materialize `cpu.pc = branch_pc + 4` and `DelaySlotTaken`/`DelaySlotNotTaken` so `COP0_CAUSE_BD` and `COP0_EPC_REG` stay exact. Idle-loop fast-forward (`cpu_instructions.rs:51-73`) should be preserved in JIT branch compilation.
5. Cycle accounting & event scheduler (`cpu.rs:302-305`, `events.rs:74-93`): the interpreter checks `COP0_COUNT_REG > next_event_count` after each retired instruction. Block-boundary checks alone can deliver an interrupt late.
6. **Data cache & RDRAM endianness (`cache.rs:121-150`, `rdram.rs:187-236`):** Upstream emulates a real 512-line (16 KiB) write-back `memory.dcache`. Phase 2's fast-path must **inline the direct-mapped `dcache` tag hit check** (`((phys >> 4) & 0x1FF)`) rather than bypassing `dcache` directly to `rdram.mem`, so `CACHE` writebacks and DMA coherency never break. 32-bit words are host little-endian (no `bswap` needed for `lw`/`sw`).
7. **Self-modifying code & invalidation sites:** `CACHE` opcodes (`cpu_instructions.rs:638-765`), `rdram::write_mem` / `write_mem_repeat` (`rdram.rs:217,238`), PI/SP/SI DMA writes (`pi.rs:95`, `rsp_interface.rs:150`, `si.rs:102`), `savestates::load_savestate` (`savestates.rs:349`), `cheats::execute_cheats` (`cheats.rs:93,101`), `tlb::write` (`tlb.rs:124`), and `COP0_STATUS_REG` `FR`/`CU1` changes (`cop0.rs:224`).

### 2.2 VR4300 vs RSP Cost

- **RSP (`src/device/rsp_cpu.rs:126-192`):** Pre-decodes all 1,024 IMEM instructions on SP DMA, has no virtual addressing/cache tags, and runs vector ops on x86-64-v3 AVX2/SSSE3 intrinsics.
- **VR4300 hypothesis:** ~75–85% of CPU time (~13–17 ms in GoldenEye / Cruis'n USA) is unmeasured, not an isolated VR4300 timing result. Phases 1–3 would target **VR4300 only**. Phase 0c proposes RSP, pacing and renderer aggregate timers; the remaining interval stays a residual, not an exact `vr4300_ms` split.

### 2.3 Rust x86_64 Codegen Backend Choice

**Recommended:** Custom pure-Rust x86_64 byte emitter (~600 LoC in `src/ui/uwp/dynarec/emit_x64.rs`).
- Zero new Cargo dependencies (`Cargo.lock` untouched, +0.1 s compile time, +20–30 KiB binary size).
- Sub-microsecond per-block compilation (no overlay DMA compile hitches like Cranelift's 100–500 µs/block).
- Expected VR4300 speedup: **4×–8×**.
- Runner-up: `iced-x86` (`code_asm` feature) in `[target.'cfg(target_vendor = "uwp")'.dependencies]` if typed encoding + built-in disassembly is preferred.

### 2.4 Preserving 100% Savestate & Upstream Fidelity

- Use compile-time `std::mem::offset_of!(device::Device, ...)` (stable in Rust 1.99.1) — zero `#[repr(C)]` churn on upstream structs.
- All JIT state lives outside `Device` in `src/ui/uwp/dynarec/` (excluded from the R10 upstream-owned diff); `postcard` savestates and UWP in-RAM menu Resume stay byte-identical.
- Candidate hook sites (count cumulative and incremental R10 files/lines and review each new hunk before coding) (`cpu.rs`, `cpu_instructions.rs`, `rdram.rs`, `pi.rs`/`rsp_interface.rs`/`si.rs`, `tlb.rs`/`cop0.rs`, `savestates.rs`/`cheats.rs`).

---

## 3. Phased Implementation Roadmap (Phases 0–4)

### Phase 0 — Xbox `codeGeneration` W^X Smoke Test & VR4300/RSP Split Telemetry (~0.5–1 day, ~150 LoC)
1. Add `<rescap:Capability Name="codeGeneration" />` to `uwp/Package.appxmanifest.in`.
2. Measure RSP wall time around `rsp_cpu::run` (`src/device/rsp_interface.rs:474`) and separate pacing and renderer waits; label the remainder as CPU plus unmeasured work, not isolated `vr4300_ms` (see checklist 0c).
3. Run a fixed arithmetic startup smoke in the existing C++ host (`uwp/host/main.cpp`): `VirtualAllocFromApp` -> write the fixed six-byte `mov eax, ecx; add eax, 42; ret` -> `VirtualProtectFromApp(PAGE_EXECUTE_READ)` -> `FlushInstructionCache` -> call -> `VirtualFree`. Keep the actual dynarec memory layer for the later compiler phase. No LocalState marker is required.
4. Verify `audit-imports.ps1` passes and retail Xbox logs `jit-smoke: PASS (ret=142)`.

### Phase 1 — Minimal Basic-Block VR4300 JIT + Universal Interpreter Trampoline (~5–7 days, ~1,400–1,800 LoC)
1. Build `src/ui/uwp/dynarec/{mod,emit_x64,decoder,dispatcher}.rs` with runtime toggle (`config.emulation.dynarec` + live HTTP probe `/mode` toggle for instant A/B testing).
2. Pin `r15 = *mut Device`, `r14 = *mut JitCtx`, pre-allocate 32-byte Win64 shadow space in the dispatcher frame.
3. Any uncompiled opcode falls back to the existing `fn(&mut Device, u32)` Rust handler (requires full fetch, exception, timing and retirement parity).
4. Emit 32/64-bit ALU/shifts, branches/jumps + delay slots + idle-loop skip, and loads/stores via thin `extern "C"` Rust helpers.
- **Exit gate:** SM64, Mario Kart 64, GoldenEye 007, Cruis'n USA boot/play identically; ~1.8×–2.5× VR4300 speedup.

### Phase 2 — Register Allocation, Inline DCache Fast-Path, Soft-TLB LUT & Block Linking (~5–8 days, ~1,000–1,300 LoC)
1. Intra-block GPR register allocation (`rbx`, `rbp`, `rdi`, `rsi`, `r12`, `r13` + `r8`–`r11`), known-zero & sign-ext tracking, lazy flush.
2. Flat 4 MiB Soft-TLB LUTs (`tlb_r`, `tlb_w`) covering KSEG0, KSEG1, and mapped TLB pages (`0x7F00_0000` in GoldenEye).
3. Inline direct-mapped `memory.dcache` tag-hit check on cached RDRAM loads/stores (preserving 100% DMA/`CACHE`/`check_framebuffers` coherency).
4. W^X-safe block linking via `PAGE_READWRITE` jump-slot table + 4 KiB RDRAM code-presence bitmap (`[u64; 32]`) to avoid false SMC invalidations.
- **Exit gate:** GoldenEye 007 (1×) and Cruis'n USA (1× race) sustain **60.0 VI/s** (`other_ms < 10 ms p95`) on retail Xbox Series.

### Phase 3 — Native COP1 FPU Emission & PC Differential Lockstep Verifier (~4–6 days, ~900–1,200 LoC)
1. Headless PC differential lockstep verifier comparing JIT block state vs upstream interpreter (`pc`, `gpr`, `hi`/`lo`, `cop0.count`, `cop1`, `dcache`) on N64 test ROMs and commercial boots.
2. Native scalar SSE2 COP1 FPU emission specialized on `(CU1, FR)` with parity-flag fallback for unordered NaN traps.
- **Exit gate:** 10M+ blocks verified with 0 mismatches; 5×–8× VR4300 speedup (unlocking 2× upscale on CPU-heavy titles).

### Phase 4 (Optional) — RSP IMEM JIT (~5–7 days, ~1,200–1,600 LoC)
- Only execute if post-Phase-3 Xbox telemetry still shows `rsp_ms > 3.5 ms` in any target game.

---

## 4. Key Risks Summary

- **R-JIT-1 (open until Phase 0 passes):** Confirm the packaged smoke test executes on retail Xbox Dev Mode under `rescap:codeGeneration`.
- **R-JIT-2:** Exact delay-slot exception state (`EPC = pc - 4`, `CAUSE_BD`) for TLB-heavy games like GoldenEye; guarded by differential checks starting with the first native instruction.
- **R-JIT-3:** Never bypass `memory.dcache` directly to `rdram.mem`; inline the direct-mapped `dcache` check instead.
- **R-JIT-4:** Avoid per-frame W^X stalls by only toggling the active 4 KiB frontier page and filtering SMC invalidations with a 4 KiB code-presence bitmap.
- **Total estimated scope (Phases 0–3):** ~3,500–4,500 port-owned Rust LoC (+~25 hook LoC upstream), ~3–4 focused weeks.
