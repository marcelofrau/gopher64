# Xbox black screen / hang: diagnose properly, make the Dozen work reproducible

Machine for this work: `W11-4NSYSB4` (the user calls it "Opus"). The VS 2026 + Xbox machine is YODA.

## Context

- **Current state** (handoff 2026-11-06, YODA, Release on Xbox):
  - Swapchain, RDP init, audio and gamepad all come up.
  - It enters the CPU loop and compiles 2 compute shaders (`2f444097f40d7813`, `eb43f456d4421d5b`).
  - Then the screen stays black. No sound, no further logs.
  - The user reports it looked frozen or extremely slow. In an earlier session an exception appeared only after a long wait.
- **Reasons this is a hang or a crawl, not just "rendering black":**
  - Audio counters are logged from `g64_audio_put` (`uwp/audio/g64_xaudio2.cpp:327`) every ~5 s. They are logged from the emulator thread, and none appeared.
  - With M-01 alone (write-back memory invisible to the GPU), the game would keep running and play sound.
- **Do we really need Mesa? Yes, for paraLLEl-RDP.** Verified by research:
  - paraLLEl-RDP hard-requires `storageBuffer8BitAccess`/`storageBuffer16BitAccess` (`parallel-rdp/.../rdp_renderer.cpp:168-178`) and has no fallback. Only `shaderInt8/16` are optional (`:213-226`).
  - Xbox D3D12 reports `native16=0`. Stock Dozen ties storage to that flag (`../mesa-uwp/src/microsoft/vulkan/dzn_device.c:728-743`), so stock Dozen will not run RDP on Xbox.
  - No workspace sibling runs Vulkan on Xbox. Cemu, XBSX2, dolphin, xenia and xemu are native D3D12. Azahar and scummvm use Mesa only for GL.
  - Every external Dozen-on-Xbox project patches Mesa.
  - The one known paraLLEl-RDP-on-Dozen success is desktop "Vkon12": it started working once Microsoft emulated 8/16-bit storage (Themaister/parallel-rdp #56).
  - The alternative is a different renderer (native D3D12 RDP or RT64). That is a new project, out of scope.
- **YODA's direction is right; the execution has gaps:**
  1. **D-17 not followed.** It patched a 25.3.3 tree locally. There is no Mesa fork, so nobody else can rebuild the DLL (violates R4).
  2. **It went to Xbox with an unexplained PC crash.** The storage candidate access-violates on PC in `vulkan_dzn` compute pipeline creation from `resolve_coherency_host_to_gpu`. Because lowering is forced on all GPUs, the PC exercises the same shader path. The PC is the cheap place to debug this.
  3. **M-01 is missing.** `deduce_heap_properties_from_memory` (`dzn_device.c:2589-2591`) makes every host-visible type `WRITE_BACK` on CacheCoherentUMA. OnyxEMU `0014` shows this gives black frames on Series. The plan marks it a critical P3 blocker.
  4. **No driver-side visibility.**
     - There is no M-06 log hook and no device-removed reason. Mesa's own messages never reach `gopher64-host.log`.
     - smash4-xbox found that Dozen silently produces a NULL PSO ("Shader uses native 16bit ops…", `dzn_pipeline.c:423-427`), and D3D12 then draws nothing with no error.
     - A missing compute stage like that, or a removed device, fits our symptom.
  5. **No heartbeat.** There is no periodic marker, so the next run cannot distinguish a hang from extreme slowness (per-PSO compiles of 0.4–0.7 s, a huge ubershader, sub-dword stores lowered to atomics).

## Plan (in order; stop at each result)

### 1. Make the driver reproducible (Mesa fork, R4 / D-17)
- **User:** create the GitHub fork `marcelofrau/mesa-uwp` of `SternXD/mesa-uwp`. This is an outward action, so only the user does it.
- Add the fork as a remote in `../mesa-uwp`. Branch `gopher64/dzn-xbox` from `uwp-26.2.2` (`34732bbc207`), per D-17. Do not touch the existing `uwp-26.2.2` branch.
- **YODA:** push its experimental patch as commits on a temp branch so this machine can read it. The patch has three parts:
  - storage exposure and forced `lower_int16` (`dzn_device.c`, `dzn_pipeline.c`);
  - the PSV `minor_version >= 6` guard (`nir_to_dxil.c`);
  - validator diagnostics (`dxil_validator.cpp`).
- Re-apply them on 26.2.2 as numbered, separately reviewable commits. Reimplement; don't copy Cosmo's unlicensed tree. Use its commit `82804960ac` only as a checklist (narrow subgroup lowering, 16-bit casts, widening loads).

### 2. Driver patches in the fork (one commit each)
1. **M-06 log hook.** Route Mesa logging and our `G64-DZN-DIAG` lines to a callback. gopher64's `uwp/compat/dozen_loader.cpp` registers it to forward into `gopher64_uwp_log_native`. Also log `GetDeviceRemovedReason` on any failed submit or wait.
2. **Loud PSO failure.** If a pipeline would be NULL (native-16 rejection, DXIL validation, `CreatePipelineState`), log stage + HRESULT. Never return a silent no-op.
3. **M-01.** Under `_XBOX_UWP`, use `WRITE_COMBINE` for host-visible types without `HOST_CACHED`, even on CacheCoherentUMA. Keep cached readback types `WRITE_BACK`.
- Build `vulkan_dzn.dll` here with `../meson-uwp` and the recipe in `docs/xbox-port/22-dozen-storage-investigation.md` §Reconstructing. Python 3.14 and meson-uwp exist on this machine; the build itself is unproven here. If it fails, YODA builds from the fork.
- Ship a PDB with the DLL so crashes symbolize.

### 3. gopher64-side diagnostics (port-owned, gated hooks only)
- **Heartbeat.** In the existing UWP block of `rdp_update_screen` (`parallel-rdp/interface.cpp`), every ~2 s log frames presented, VI count and time since the last pipeline compile.
- **Watchdog thread.** A host-side thread (`uwp/host/main.cpp`) logs "no heartbeat for N s" so a hang is visible without a debugger.
- **R-02 self-test** (planned P3 smoke test, `uwp/compat/`). Once, after Granite device creation:
  - fill a host-visible buffer from the CPU;
  - `vkCmdCopyBuffer` it to a device buffer and back to a cached buffer;
  - compare, and log `R-02 cpu-write visibility: ok|FAIL`.
  - This proves or kills the M-01 hypothesis on the console in one run.
- Reuse the existing logging bridges (`[rdp]`, `gopher64_uwp_log_native`) and the existing `#ifdef GOPHER64_UWP` blocks. Run `fidelity-reviewer` before committing.

### 4. Kill the PC crash first (YODA, PC F5, forced lowering = Xbox shader path)
- Run SM64 Release on PC with the fork DLL + PDB. Expect a symbolized stack for the `resolve_coherency_host_to_gpu` access violation, or a clean run.
- Fix it in the fork. Do not go to Xbox until the PC runs the title screen with the fork DLL.

### 5. Xbox run (user only)
- Collect the full Output: heartbeat, watchdog, `R-02`, Mesa/PSO/device-removed lines.
- If it hangs, use VS **Break All** and copy every thread's stack.
- Decide next by the evidence:
  - `R-02 FAIL`: M-01 fix is wrong or incomplete.
  - PSO NULL logged: fix that lowering case.
  - Heartbeat present but slow: M-04/M-05 (PSO stalls, pipeline cache) and re-check the forced ubershader.
  - Device removed: M-03.

## Files
- **New, in the Mesa fork:** `src/microsoft/vulkan/dzn_device.c`, `dzn_pipeline.c`, `src/microsoft/compiler/nir_to_dxil.c`, `dxil_validator.cpp`, plus the log-hook export.
- **gopher64:** `uwp/compat/dozen_loader.cpp` (log hook), new `uwp/compat/g64_r02_selftest.*`, `parallel-rdp/interface.cpp` (existing UWP blocks only), `uwp/host/main.cpp` (watchdog), `build.rs` (compile new port-owned file in the `uwp` block).
- **Docs:** `docs/xbox-port/22-dozen-storage-investigation.md` (fork + patch series), `memory-handoff.md` (dated entry naming W11-4NSYSB4), `10-roadmap-checklist.md` P3 items M-01/M-06.

## Verification
- **PC (this machine):** `cargo fmt --check`, both clippy profiles, `cargo test --lib --locked`, UWP staticlib `cargo check`. Fork DLL builds and passes `scripts/uwp/tests/dozen-storage.tests.ps1`.
- **PC (YODA):** SM64 title screen with the fork DLL, heartbeat lines, `R-02 ok` on NVIDIA.
- **Xbox (user):** the step-5 log set. Success = heartbeat advancing + first touched swapchain frame + audible audio.

Not checked: upstream Mesa main (GitLab blocked the fetch) may already emulate storage; RetroArch Xbox N64 forum reports; whether this machine can complete the meson-uwp build.
