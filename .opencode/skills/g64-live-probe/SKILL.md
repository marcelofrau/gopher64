---
name: g64-live-probe
description: Query and control a running Gopher64 UWP instance (PC or Xbox) via its live HTTP probe (TCP port 8765) using scripts/uwp/probe.ps1.
---

# Gopher64 UWP Live Probe

Use `scripts/uwp/probe.ps1` to inspect logs, memory/pipeline telemetry, pixel statistics, BMP dumps, GPU micro-probes, and live blit/VI modes on a running Gopher64 UWP app (PC or Xbox).

## Rules
- **Never** deploy, install, or launch the app on Xbox. Only connect after the user confirms the app is running.
- **Never** hardcode or commit console IP addresses. Pass `-Url http://<ip>:8765` or set `$env:GOPHER64_XBOX_PROBE_URL`.
- Default URL when unset is `http://127.0.0.1:8765` (PC Local Machine).

## Quick Commands

```powershell
# Full automated diagnostic sweep (status + r02 + rtv_to_srv + blit modes 0..4)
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
