# YODA session prompt: present-copy test for the Xbox distortion (2026-11-26)

Written on W11-4NSYSB4 for the OpenCode session on YODA (main agent `glm-5.3`, see
[doc 24](../24-opencode-agents-and-models.md)). Paste the block below into OpenCode; the rest of
this file is the brief it points to.

## Paste this

> You are continuing the gopher64 Xbox Series (UWP Dev Mode) port. Run `$env:COMPUTERNAME` first and use that name in the handoff. Read `CLAUDE.md`, `AGENTS.md`, `docs/xbox-port/24-opencode-agents-and-models.md`, the last entry of `docs/xbox-port/memory-handoff.md` (2026-11-26, W11-4NSYSB4), and then `docs/xbox-port/prompts/2026-11-26-yoda-present-copy-test.md`, which is your brief for today. Follow its steps in order and do not skip the stop points. **Delegate:** `g64-builder` for builds, `g64-log-reader` for my logs, `g64-fidelity` before any commit, `g64-scribe` for the handoff entry. Writing code and deciding stay with you; check in the cited file what a subagent claims. Never deploy to or launch on my Xbox (I do every F5), never touch submodules, never push without my OK. Talk to me in Portuguese; write docs, commits and the handoff in English. Start by telling me, in at most 10 lines, what you will run and what I must do.

## Context in five lines

- The Xbox scrambles only the game image. RDP output and VI output are proven correct
  (bit-identical or clean BMPs), and the FPS OSD drawn with **the same shader program and
  sampler** is clean.
- What differs: the game image reaches the blit as render target → `SHADER_READ_ONLY`
  (RTV → SRV), while the OSD goes copy → SRV and the BMP readback goes RTV → `TRANSFER_SRC`.
  Both of those work on the console.
- Commit `8a1cadf` adds `g64_uwp_present_copy` (`uwp/compat/g64_diag.cpp`), called from a
  4-line hook after `processor->scanout(options)` in `render_frame`
  (`parallel-rdp/interface.cpp`). It copies the VI image into a fresh sampled image and the blit
  samples the copy. It is on by default; `G64_PRESENT_COPY=0` in `env.txt` turns it off.
- **This code has never been compiled.** W11-4NSYSB4 cannot build the UWP target any more.
- The Dozen DLL stays as it is (`9CD131D1...`). Do **not** rebuild Mesa today.

## Steps

### 1. Sync (you)

```powershell
git status --short          # must be clean apart from untracked files; otherwise stop and ask me
git pull --ff-only origin uwp/main
git log --oneline -4        # expect d5f1f66 / 8a1cadf / 1db5087 / e128244 at the top, or newer
```

If `--ff-only` fails, stop and tell me. Do not rebase or merge on your own.

### 2. Build (`g64-builder`)

Command: `pwsh -NoProfile -File scripts/uwp/build-host.ps1 -Configuration Release -SkipDependencies`

- Pass **no other arguments**. Extra MSBuild-style arguments bind to `$PackageVersion` and fail.
- Want back: PASS/FAIL, the first compiler/linker error verbatim with `file:line`, the MSIX name
  and the packaged `vulkan_dzn.dll` SHA-256.
- Known failures and fixes, all seen on YODA on 2026-11-24:
  - `LNK1201` on `gopher64-uwp.pdb`: zombie `MSBuild`/`mspdbsrv` processes from earlier VS
    builds. Stop both process names, delete `out\uwp-host\Release\gopher64-uwp.pdb` and
    `out\uwp-host\Release\AppX\gopher64-uwp.pdb`, then rebuild.
  - `E0557 abi_unadjusted` or other `core`/`std` errors: wrong rustc (the standalone 1.100 on
    PATH). `build.ps1` already pins `RUSTC`. If it still happens, delete
    `target\x86_64-uwp-windows-msvc` once and rebuild.
- **If the compile fails in the new code** (`g64_diag.cpp`, `g64_diag.h`, or the hook in
  `interface.cpp`), fix it yourself. Keep the same logic and change only what the compiler
  complains about. The pieces used are Granite's `ImageCreateInfo::immutable_2d_image`,
  `Device::create_image`, `request_command_buffer`, `CommandBuffer::image_barrier`
  (7 arguments: image, old layout, new layout, src stage, src access, dst stage, dst access),
  `copy_image(dst, src)`, `Device::submit`; headers are in
  `parallel-rdp/parallel-rdp-standalone/vulkan/`. Then `g64-fidelity`, then commit with a `uwp:`
  prefix and `(D-07)`. Do not push yet.

### 3. PC check (stop point: I run F5)

- Before I press F5, empty or delete the PC `env.txt` in the package's `LocalState`. It still
  held `DZN_DEBUG` / `G64_VI_DUMP_FRAMES` lines on 2026-11-24. Tell me what you removed.
- I run Release F5 on Local Machine and give you the host log. `g64-log-reader` extracts the
  usual doc 23 set **plus** the line `present-copy: on`.
- PASS means: `present-copy: on` appears once, the heartbeat is steady at `fps=60.0 vi/s=60.0`
  after warmup, there is no `device removed`, and I report the image as correct.
- If the PC image is broken or it crashes: that is a bug in the new code, not the Xbox issue.
  Read the log, fix, rebuild, and ask me for F5 again. Do not go to the Xbox with a broken PC
  build.

### 4. Xbox run (stop point: I run F5 to the console)

- Nothing to upload: the default is on, and no `env.txt` is needed on the console.
- I play to the title screen and the castle intro, then give you `gopher64-host.log`,
  `gopher64-mesa.log` and what I see on the TV.
- Check with `g64-log-reader`: package version, Dozen `9CD131D1...`, `present-copy: on`,
  `R-02 ... ok`, heartbeat, zero `G64-DZN-WARN`.

### 5. Read the result

- **TV image clean:** the distortion is closed. Cause: the console mis-samples an image that
  was just a render target when it goes RTV → SRV under legacy barriers
  (`enhanced_barriers=0`). The copy hides it.
  - Record this in the handoff and in `evidence/2026-11-24-distortion-analysis.md` (add a
    "Resolution 2026-11-26" section), and update doc 23's status header.
  - Keep the workaround. Do not remove the VI probe or the always-on OSD yet; I decide that.
  - Optional, only if I ask: one confirming Xbox run with the copy off. VS F5 wipes the
    console `LocalState`, so add `G64_PRESENT_COPY=0` to the host defaults table in
    `uwp/host/main.cpp` for that one build instead of using `env.txt`. Revert it afterwards.
- **TV image still scrambled:** the RTV → SRV hypothesis is dead too. Record it in the handoff
  (with the log facts) and add it to the "Ruled out" list of the evidence doc. Then stop and
  tell me. Do not start a new hypothesis on your own. The next candidates (the
  `blend_previous_frame` input of the VI scale pass, and a DXIL dump of the blit) need a
  Claude/Opus session.

### 6. Wrap up

- `g64-scribe` writes the dated YODA entry from facts you hand over: commits, build result and
  hashes, PC result, Xbox result, what is next.
- `g64-fidelity` before each commit. Commit identity must be
  `Marcelo Frau <marcelofrau@gmail.com>`; check `git config user.name` / `user.email`.
- Then ask me before `git push origin uwp/main`.

## Rules that bite on this step

- Only I deploy or press F5, on the PC and on the Xbox. You never start the app.
- Run `scripts/uwp/tests/*.ps1` under `pwsh`, not Windows PowerShell 5.1.
- No absolute machine paths in docs or commits. No ROMs or console addresses in the handoff.
- If something does not match this brief (another commit on top, a different DLL hash, an
  unexpected log line), say so and ask. Do not improvise around it.
