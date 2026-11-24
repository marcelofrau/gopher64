# Evidence: Xbox visual distortion, 2026-11-24 (YODA)

Case: SM64 on Xbox (`SraKmd_arden`) shows a deterministic per-scanline horizontal scrambling
inside the 4:3 viewport. Everything else works (60 VI/s, audio, OSD). PC renders correctly
under the exact measured console caps.

## Files

- `2026-11-24-pc-f600-rdram.bmp` / `-scanout.bmp`: PC reference (clean image on TV), RTX 4070
  SUPER, `DZN_DEBUG=legacycaps`, `DZN_G64_MAX_SHADER_MODEL=0x64`, Dozen `9CD131D1...`.
- `2026-11-24-xbox-f600-rdram.bmp` / `-scanout.bmp`: same frame number on console, same
  Dozen `9CD131D1...`. Screen at that moment was distorted.
- `2026-11-24-xbox-mesa-caps.log`: real console caps (`G64-DZN-CAPS`, `G64-DZN-FMT`,
  `G64-DZN-FIX`), first ever captured via `MESA_LOG_FILE`.

## What the BMP pairs prove

- **RDP stage: correct.** An earlier console run (Dozen `94793F46`) produced
  `g64-vi-f600-rdram.bmp` with `fnv=0x06d7005d`, bit-identical to the PC reference frame
  (`fnv=0x06d7005d`, same origin `0x3b5280`). The console computes and writes RDRAM perfectly.
- **VI stage: correct.** Console `scanout.bmp` adjacent-pixel horizontal diff is 18-21, on par
  with the PC reference (11). Raw RDRAM scores 111. A row-scrambled image would score ~111.
  The readback of the VI output is a clean image.
- **Screen: distorted.** Vertical placement right, per-scanline horizontal smear, the copyright
  banner becomes repeating vertical columns. Deterministic across DLLs since 2026-11-11.
- **OSD clean.** The always-on FPS text renders sharp and readable on console while the game
  image around it is scrambled — the swapchain copy, RTV write and present are fine; only the
  blit draw that samples the VI output image scrambles.

## Ruled out (with evidence)

1. CPU cache coherency / memory types (pixel-identical across WRITE_BACK/WRITE_COMBINE runs).
2. Narrow-storage lowering, sm 6.4 codegen, wave 64 (rdram is bit-identical to PC).
3. The F1/F2 Dozen fixes (`c0ea943b3b1`): fixes on, distortion unchanged; disabled on PC
   (`DZN_G64_DISABLE_FIX`), PC stays clean (NVIDIA tolerates).
4. Native `startVertexLocation` DXIL: console has `ext_cmd_info=0` (always RuntimeData);
   the PC validator crash at clamped SM 0x64 was a real Mesa bug, fixed in `fd37265269e`,
   but not the console cause.
5. TYPELESS mutable images: keeping `scale_image` fully-typed via
   `CastingFullyTypedFormatSupported` (Mesa `1392d29`, console-verified loaded `9CD131D1`)
   did not change the console image.
6. Caps parity in the blit path: with `legacycaps` matching every measured console cap
   (`ff24bca`), PC renders clean, console scrambles with the same shader source, same DXIL
   version and same sysval mode.

## Remaining suspects (2026-11-24 close)

- The console AMD backend compiling the blit pipeline's DXIL (vs_6_4 + RuntimeData
  `first_vertex` CBV read) differently from NVIDIA at the same version — the OSD draw and
  the blit differ only in the vertex math source and the sampled image's size/history.
- Console sampler/DCC behaviour on an image that was rendered (RTV) this frame vs one that
  was uploaded (OSD image); the readback (copy engine) sees the content correctly.
- Next step (2026-11-25): dump the blit DXIL on both sides
  (`DZN_DEBUG=...,dxil` + `MESA_LOG_FILE` already wired) and diff; if identical, rewrite the
  blit vertex shader (repo-owned `parallel-rdp/spirv*.hpp`) to avoid `gl_VertexIndex`, or
  blit via a copy/program without vertex-index math.
