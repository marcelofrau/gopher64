---
name: g64-live-probe
description: Query and control a running Gopher64 UWP instance (PC or Xbox) via its live HTTP probe (TCP port 8765) using scripts/uwp/probe.ps1.
---

# Gopher64 UWP Live Probe

Use `scripts/uwp/probe.ps1` to inspect logs, performance/config telemetry, pixel statistics, BMP dumps, GPU micro-probes, and live blit/VI modes on a running Gopher64 UWP app (PC or Xbox). The Xbox visual-distortion investigation is closed; blit/VI overrides and the `matrix` action are retained for targeted regression diagnosis, not routine health checks.

## Rules
- **Never** deploy, install, or launch the app on Xbox. The main agent may connect only after the user confirms the app is running; do not delegate console connections.
- **Never** hardcode or commit console IP addresses. Set `$env:GOPHER64_XBOX_PROBE_URL` for the console.
- Default URL when unset is `http://127.0.0.1:8765` (PC Local Machine).
- Start with read-only `diag`, `status`, `config`, `perf`, or `logs`. `mode` changes live state and `matrix` cycles blit modes 0..4; use them only for a stated diagnostic question and restore the prior mode.

## Quick Commands

```powershell
# Current status, effective config, and performance without changing modes
pwsh -NoProfile -File scripts/uwp/probe.ps1 diag
pwsh -NoProfile -File scripts/uwp/probe.ps1 perf
pwsh -NoProfile -File scripts/uwp/probe.ps1 config

# Historical distortion regression only: GPU probes + blit modes 0..4
pwsh -NoProfile -File scripts/uwp/probe.ps1 matrix

# Host + core telemetry (RAM, fps, vi/s, VI regs, scale_image metadata, active mode)
pwsh -NoProfile -File scripts/uwp/probe.ps1 status

# Tail host or Mesa logs (use -Since <bytes> for incremental polling)
pwsh -NoProfile -File scripts/uwp/probe.ps1 logs -File host -Tail 100
pwsh -NoProfile -File scripts/uwp/probe.ps1 logs -File mesa -Tail 100

# Live mode switches (no rebuild/restart)
# blit: 0=direct, 1=present-copy, 2=CPU-uploaded 640x480 pattern, 3=staging roundtrip, 4=LinearClamp
pwsh -NoProfile -File scripts/uwp/probe.ps1 mode -Blit 2
pwsh -NoProfile -File scripts/uwp/probe.ps1 mode -Blend 0 -ViDisable aa,scale

# Fast pixel stats (~50 tokens) or BMP dump to out/probe/
pwsh -NoProfile -File scripts/uwp/probe.ps1 analyze -Stage post_blit
pwsh -NoProfile -File scripts/uwp/probe.ps1 dump -Stage post_blit

# Isolated GPU micro-probes
pwsh -NoProfile -File scripts/uwp/probe.ps1 probe -Test ssbo16
pwsh -NoProfile -File scripts/uwp/probe.ps1 probe -Test shared32
pwsh -NoProfile -File scripts/uwp/probe.ps1 probe -Test rtv_to_srv
pwsh -NoProfile -File scripts/uwp/probe.ps1 probe -Test r02

# Dump BMP (add -Png to also save a PNG readable by image tools)
pwsh -NoProfile -File scripts/uwp/probe.ps1 dump -Stage rdram -Png

# RDRAM slice + active framebuffer FNV-1a
pwsh -NoProfile -File scripts/uwp/probe.ps1 mem -Offset 0 -Len 256
```

## Interpreting `matrix`
- `rtv_to_srv`: if `pass1(upload->rt)` passes and `pass2(rtv->srv)` fails, Dozen/Xbox is proven to mis-sample RTV->SRV transitions in complete isolation from N64/VI.
- `blit=2` (CPU-uploaded 640x480 pattern): if `post_hdiff` is low and TV is clean, the blit shader/viewport/swapchain are innocent and the fault is in `scale_image`'s history; if scrambled, the fault is in the blit draw/viewport/shader itself.
- `blit=1` vs `blit=3`: if `copy_image` (`1`) scrambles but staging-buffer roundtrip (`3`) is clean, GPU-to-GPU image copy preserves broken tiling/DCC metadata while linear detile fixes it.
