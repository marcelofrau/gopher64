# VR4300 1b — First Native Instruction

## Goal

Execute only MIPS `ori` through one generated x64 handler. Keep every other instruction on the interpreter. Keep native execution disabled by default and fall back before side effects on allocation, protection, flush or dispatch failure.

## Scope

- One generated `ori` handler; no blocks, cache, reuse, linking or chaining.
- UWP Win64 W^X: RW allocation -> emit -> RX protection -> flush -> execute.
- PC Win32 test path uses the same bytes and W^X lifecycle.
- The handler keeps the original Win64 ABI intact and returns to the interpreter loop.
- Native state stays outside `Device` and savestates.

## Verification

- Native `ori` equals interpreter for normal, immediate boundary, source=target and destination zero.
- Run two instructions through `cpu::run` for destination zero and verify the next read sees zero.
- A disabled backend or failed code allocation calls `cpu_instructions::ori` exactly as before.
- Oracle reports first divergence with PC/opcode/field/values.
- Pinned Rust tests, UWP staticlib, host/MSIX and import audit pass.
- Xbox: compare JIT off/on on the same scenes; no raw guest byte execution.

## Files

- `src/ui/uwp/dynarec/jit.rs`: W^X page and `ori` bytes.
- `src/ui/uwp/dynarec/oracle.rs`: native/interpreter tests.
- `src/device/cpu.rs`: one UWP-positive delegation for opcode handler 13 after D-23.
- Port-owned diagnostics and existing probe endpoint only if a temporary on/off control is required.
- Decision, checklist and R10 inventory updates.

## Stop gate

Do not expand past `ori`, add block reuse or remove fallback until 1b PC and Xbox evidence pass. Any mismatch, crash, ABI failure or state-format change ends 1b.
