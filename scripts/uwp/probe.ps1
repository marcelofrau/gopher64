<#
.SYNOPSIS
  Client CLI for the Gopher64 UWP live HTTP probe (TCP port 8765).
.DESCRIPTION
  Talks to a running Gopher64 UWP instance on PC (default http://127.0.0.1:8765) or Xbox
  ($env:GOPHER64_XBOX_PROBE_URL or -Url). Never deploys or launches the app.
.EXAMPLE
  pwsh -NoProfile -File scripts/uwp/probe.ps1 status
  pwsh -NoProfile -File scripts/uwp/probe.ps1 diag
  pwsh -NoProfile -File scripts/uwp/probe.ps1 perf -Reset
  pwsh -NoProfile -File scripts/uwp/probe.ps1 config
  pwsh -NoProfile -File scripts/uwp/probe.ps1 logs -File mesa -Tail 80
  pwsh -NoProfile -File scripts/uwp/probe.ps1 matrix -Url http://<xbox-ip>:8765
  pwsh -NoProfile -File scripts/uwp/probe.ps1 games
  pwsh -NoProfile -File scripts/uwp/probe.ps1 launch -Game 'Perfect Dark'
  pwsh -NoProfile -File scripts/uwp/probe.ps1 input -Seq 'start:100,none:1000,a:100'
  pwsh -NoProfile -File scripts/uwp/probe.ps1 say -Text 'Please start a mission'
  pwsh -NoProfile -File scripts/uwp/probe.ps1 measure -Seconds 60
  pwsh -NoProfile -File scripts/uwp/probe.ps1 netplay
  pwsh -NoProfile -File scripts/uwp/probe.ps1 netplay -Do create -Game 'Mario Kart' -Players 2 -Internet
  pwsh -NoProfile -File scripts/uwp/probe.ps1 netplay -Do join -Value 'K7M2-P9QX'
  pwsh -NoProfile -File scripts/uwp/probe.ps1 netplay -Do accept#>
[CmdletBinding()]
param(
    [Parameter(Position = 0)]
    [ValidateSet('status', 'config', 'perf', 'diag', 'logs', 'analyze', 'dump', 'mode', 'probe', 'mem', 'matrix',
        'state', 'games', 'launch', 'resume', 'exit', 'input', 'say', 'measure', 'netplay')]
    [string]$Action = 'status',

    [string]$Url = $(if ($env:GOPHER64_XBOX_PROBE_URL) { $env:GOPHER64_XBOX_PROBE_URL } else { 'http://127.0.0.1:8765' }),

    [ValidateSet('host', 'mesa')]
    [string]$File = 'host',
    [int]$Tail = 100,
    [long]$Since = -1,

    [ValidateSet('rdram', 'scanout', 'blit_src', 'post_blit')]
    [string]$Stage = 'post_blit',
    [string]$Out = '',

    [int]$Blit = -2,
    [int]$Blend = -2,
    [string]$ViDisable = '',
    [int]$Osd = -2,
    [int]$ScalingFilter = -2,
    [int]$Dynarec = -2,

    [switch]$Reset,

    [ValidateSet('rtv_to_srv', 'ssbo16', 'ssbo32_atomic', 'ssbo16_plain', 'shared32', 'r02')]
    [string]$Test = 'ssbo16',

    [switch]$Png,

    [string]$Offset = '0',
    [int]$Len = 256,

    [string]$Game = '',    # launch: list index, exact title or a unique part of it
    [string]$Seq = '',     # input: "start:100,none:500,a+y70:200"
    [string]$Text = '',    # say: on-screen message
    [ValidateSet('', 'create', 'join', 'name', 'accept', 'refuse', 'kick', 'delay', 'ready', 'start', 'leave')]
    [string]$Do = '',      # netplay: empty only reads the state
    [string]$Value = '',   # netplay: room code, name, delay (-1 = automatic) or ready (0/1)
    [string]$Id = '',      # netplay kick/accept/refuse: member id
    [int]$Players = 2,     # netplay create
    [switch]$Internet,     # netplay create

    [int]$Seconds = 30,    # measure: duration
    [int]$Interval = 5,    # measure: seconds per row

    [int]$TimeoutSec = 5,
    [switch]$Xbox
)

$ErrorActionPreference = 'Stop'
if ($Xbox -and -not $PSBoundParameters.ContainsKey('Url')) {
    $envFile = Join-Path (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path '.env'
    $envUrl = ''
    $envIp = ''
    if (Test-Path $envFile) {
        foreach ($line in Get-Content $envFile) {
            if ($line -match '^\s*([^#=]+?)\s*=\s*(.*)\s*$') {
                $k = $Matches[1].Trim(); $v = $Matches[2].Trim().Trim('"').Trim("'")
                if ($k -eq 'GOPHER64_XBOX_PROBE_URL' -and $v) { $envUrl = $v }
                if ($k -eq 'XBOX_IP' -and $v) { $envIp = $v }
            }
        }
    }
    if ($envUrl) { $Url = $envUrl }
    elseif ($envIp) { $Url = "http://${envIp}:8765" }
    elseif (-not $env:GOPHER64_XBOX_PROBE_URL) { throw 'Set XBOX_IP or GOPHER64_XBOX_PROBE_URL in .env, or pass -Url.' }
}
$base = $Url.TrimEnd('/')

function Invoke-ProbeGet([string]$Path) {
    return Invoke-RestMethod -Uri "$base$Path" -Method Get -TimeoutSec $TimeoutSec
}

function Invoke-ProbeControl([string]$Path) {
    return Invoke-RestMethod -Uri "$base$Path" -Method Post -Headers @{ 'X-G64-Control' = '1' } `
        -TimeoutSec $TimeoutSec
}

function Wait-ProbePhase([string]$Phase, [int]$WaitSec = 60) {
    $deadline = (Get-Date).AddSeconds($WaitSec)
    while ((Get-Date) -lt $deadline) {
        # The server keeps answering while the host swaps between menu and game.
        $state = try { Invoke-ProbeGet '/state' } catch { $null }
        if ($state -and $state.phase -eq $Phase -and -not $state.command_pending) { return $state }
        Start-Sleep -Milliseconds 500
    }
    throw "Timed out waiting for phase '$Phase'."
}

function Invoke-ProbeRaw([string]$Path, [string]$OutFile = '') {
    if ($OutFile) {
        $dir = Split-Path -Parent $OutFile
        if ($dir -and -not (Test-Path $dir)) { New-Item -ItemType Directory -Path $dir -Force | Out-Null }
        Invoke-WebRequest -Uri "$base$Path" -Method Get -TimeoutSec $TimeoutSec -OutFile $OutFile | Out-Null
        return $OutFile
    }
    return Invoke-WebRequest -Uri "$base$Path" -Method Get -TimeoutSec $TimeoutSec
}

switch ($Action) {
    'status' {
        Invoke-ProbeGet '/status' | ConvertTo-Json -Depth 6
    }
    'config' {
        Invoke-ProbeGet '/config' | ConvertTo-Json -Depth 6
    }
    'perf' {
        $q = if ($Reset) { '?reset=1' } else { '' }
        Invoke-ProbeGet "/perf$q" | ConvertTo-Json -Depth 6
    }
    'diag' {
        $st = Invoke-ProbeGet '/status'
        $cfg = Invoke-ProbeGet '/config'
        $pf = Invoke-ProbeGet '/perf'
        $g = $st.core.gfx
        Write-Host "=== HOST ($base) ==="
        Write-Host ("device={0} pkg={1} build={2} ram={3}/{4}MB uptime={5}s" -f `
            $st.host.device_family, $st.host.package, $st.host.config, `
            $st.host.mem_used_mb, $st.host.mem_limit_mb, [math]::Round($st.host.uptime_ms / 1000.0, 1))
        Write-Host ("env: DZN_DEBUG={0} G64_UBERSHADER={1} G64_SHOW_FPS={2} G64_GAME_TITLE={3}" -f `
            $st.host.env.DZN_DEBUG, $st.host.env.G64_UBERSHADER, $st.host.env.G64_SHOW_FPS, $st.host.env.G64_GAME_TITLE)

        Write-Host "`n=== ACTIVE GFX & SPEED ==="
        Write-Host ("fps={0} (emu={1}) vi/s={2} (emu={3}) frames={4} age={5}ms" -f `
            $st.core.fps, $st.core.emu_fps, $st.core.vi_per_sec, $st.core.emu_vi_per_sec, `
            $st.core.frames, $st.core.last_frame_age_ms)
        Write-Host ("gfx: active={0} upscale={1}x filter={2}({3}) crt={4} ssaa={5} int={6} wide={7} vsync={8} pal={9} subgrp_off={10} uber={11}" -f `
            $g.active, $g.upscale, $g.scaling_filter_name, $g.scaling_filter, $g.crt, $g.ssaa, `
            $g.integer_scaling, $g.widescreen, $g.vsync, $g.pal, $g.subgroup_disabled, $g.ubershader)
        Write-Host ("scanout={0}x{1} viewport={2}x{3} rdram={4}MB" -f `
            $st.core.scale_image.width, $st.core.scale_image.height, `
            $st.core.viewport[2], $st.core.viewport[3], $g.rdram_mb)

        if ($cfg.video) {
            Write-Host ("config.json video: upscale={0} filter={1} crt={2} ssaa={3} int={4} wide={5} vsync={6} | emu: oc={7} no_exp={8} rewind={9}" -f `
                $cfg.video.upscale, $cfg.video.scaling_filter, $cfg.video.crt, $cfg.video.ssaa, `
                $cfg.video.integer_scaling, $cfg.video.widescreen, $cfg.video.vsync, `
                $cfg.emulation.overclock, $cfg.emulation.disable_expansion_pak, $cfg.emulation.rewind)
        }

        Write-Host ("`n=== PERF (samples={0}/{1} total={2} slow>20ms={3} slow>33ms={4} dominant={5}) ===" -f `
            $pf.window_samples, $pf.window_cap, $pf.total_frames, $pf.slow_gt20_window, $pf.slow_gt33_window, $pf.dominant_stage)
        Write-Host ("rdp_cmds/frame={0} rdp_syncs/frame={1}" -f $pf.rdp_cmds_per_frame_avg, $pf.rdp_syncs_per_frame_avg)
        if ($pf.cadence) {
            Write-Host ("Cadence: >20ms then <14ms={0} origin changes={1} max interval={2}ms" -f `
                $pf.cadence.long_short, $pf.cadence.origin_changes, $pf.cadence.max_origin_ms)
        }
        $rows = @(
            [pscustomobject]@{ stage = 'frame_total'; avg_ms = $pf.frame_ms.avg; p50_ms = $pf.frame_ms.p50; p95_ms = $pf.frame_ms.p95; max_ms = $pf.frame_ms.max }
            [pscustomobject]@{ stage = 'rdp_sync';    avg_ms = $pf.rdp_sync_ms.avg; p50_ms = $pf.rdp_sync_ms.p50; p95_ms = $pf.rdp_sync_ms.p95; max_ms = $pf.rdp_sync_ms.max }
            [pscustomobject]@{ stage = 'scanout';     avg_ms = $pf.scanout_ms.avg; p50_ms = $pf.scanout_ms.p50; p95_ms = $pf.scanout_ms.p95; max_ms = $pf.scanout_ms.max }
            [pscustomobject]@{ stage = 'rdp_cmd';     avg_ms = $pf.rdp_cmd_ms.avg; p50_ms = $pf.rdp_cmd_ms.p50; p95_ms = $pf.rdp_cmd_ms.p95; max_ms = $pf.rdp_cmd_ms.max }
            [pscustomobject]@{ stage = 'blit';        avg_ms = $pf.blit_ms.avg; p50_ms = $pf.blit_ms.p50; p95_ms = $pf.blit_ms.p95; max_ms = $pf.blit_ms.max }
            [pscustomobject]@{ stage = 'present';     avg_ms = $pf.present_ms.avg; p50_ms = $pf.present_ms.p50; p95_ms = $pf.present_ms.p95; max_ms = $pf.present_ms.max }
            [pscustomobject]@{ stage = 'cpu/pacing';  avg_ms = $pf.other_ms.avg; p50_ms = $pf.other_ms.p50; p95_ms = $pf.other_ms.p95; max_ms = $pf.other_ms.max }
        )
        $rows | Format-Table -AutoSize
        if ($pf.video_avg) {
            $v = $pf.video_avg
            $mode = switch ($v.swapchain_mode) { 0 {'IMMEDIATE'} 1 {'MAILBOX'} 2 {'FIFO'} 3 {'FIFO_RELAXED'} default {'unknown'} }
            Write-Host ("RDP: {0} words64/batch, {1} single-word batches/frame" -f $v.batch_words64, $v.single_word_batches)
            if ($null -ne $v.cmd_submit_ms) {
                Write-Host ("Inside RDP commands: {0} Granite submissions/frame, {1}ms/frame" -f `
                    $v.cmd_submissions, $v.cmd_submit_ms)
            }
            Write-Host ("Vulkan waits inside stages (ms/frame): cmd={0} scanout={1} begin={2} end={3}" -f `
                $v.cmd_wait_ms, $v.scanout_wait_ms, $v.begin_wait_ms, $v.end_wait_ms)
            Write-Host ("WSI: mode={0} begin={1}ms (acquire={2}ms) end={3}ms (queue_present={4}ms)" -f `
                $mode, $v.begin_ms, $v.acquire_ms, $v.end_ms, $v.queue_present_ms)
            if ($null -ne $v.context_ms) {
                $rest = $v.begin_ms - $v.context_ms - $v.acquire_ms - $v.input_ms
                Write-Host ("Begin: context={0}ms (includes recycle={1}ms) input={2}ms other={3:F4}ms" -f `
                    $v.context_ms, $v.recycle_ms, $v.input_ms, $rest)
            }
            Write-Host ("Scanout: images={0} create+bind={1}ms" -f $v.scanout_images, $v.create_bind_ms)
            if ($null -ne $v.reused_images) { Write-Host ("VI images reused/frame: {0}" -f $v.reused_images) }
            if ($null -ne $v.pools_ms) {
                if ($null -ne $v.command_pools_ms) {
                    Write-Host ("Pools (ms): command={0} query={1} bookkeeping={2:F4} indirect dispatches/frame={3}" -f `
                        $v.command_pools_ms, $v.query_pools_ms, ($v.pools_ms - $v.command_pools_ms - $v.query_pools_ms), $v.dispatch_indirect)
                }
                $remaining = $v.recycle_ms - $v.pools_ms - $v.views_ms - $v.destroy_images_ms - $v.free_memory_ms
                Write-Host ("Recycle (ms): pools={0} views+framebuffers={1} images={2} memory={3} other={4:F4}" -f `
                    $v.pools_ms, $v.views_ms, $v.destroy_images_ms, $v.free_memory_ms, $remaining)
            }
        }
        if ($pf.timing) {
            $t = $pf.timing
            $insPerBlk = if ($t.dynarec_block_calls -gt 0) { [math]::Round($t.dynarec_native_calls / [double]$t.dynarec_block_calls, 2) } else { 0 }
            $blkPerLoop = if ($t.dynarec_superloop_entries -gt 0) { [math]::Round($t.dynarec_block_calls / [double]$t.dynarec_superloop_entries, 2) } else { 0 }
            Write-Host ("=== CPU / RSP / DYNAREC (dynarec={0}) ===" -f $st.core.dynarec_enabled)
            $w = $pf.window_avg
            if ($w -and $pf.window_samples -gt 0) {
                # other_ms already excludes all timed RDP commands and waits.
                $residual = $pf.other_ms.avg - $w.rsp_exclusive_ms - $w.pace_ms
                Write-Host ("window/frame: cpu+unmeasured~={0:F2}ms rsp_exclusive~={1:F2}ms ({2:F0} calls/f) pace={3:F2}ms" -f `
                    $residual, $w.rsp_exclusive_ms, $w.rsp_calls, $w.pace_ms)
                Write-Host ("RDP inside RSP (included in RDP totals): cmd={0:F3}ms sync={1:F3}ms" -f `
                    $w.rsp_rdp_cmd_ms, $w.rsp_rdp_sync_ms)
            } else {
                Write-Host ("Timing totals since reset: rsp_inclusive~={0}ms pace={1}ms" -f $t.rsp_ms, $t.pace_ms)
            }
            Write-Host ("dynarec: native_insns={0} blocks={1} ({2} ins/blk, {3} blk/chain) compiles={4} cached={5} arena={6}KB flushes={7} rx2rw={8} miss_exits={9}" -f `
                $t.dynarec_native_calls, $t.dynarec_block_calls, $insPerBlk, $blkPerLoop, `
                $t.dynarec_compiled_blocks, $t.dynarec_cached_blocks, $t.dynarec_arena_kb, `
                $t.dynarec_arena_flushes, $t.dynarec_rx_to_rw, $t.dynarec_miss_exits)
        }
    }
    'logs' {
        $q = "file=$File"
        if ($Since -ge 0) { $q += "&since=$Since" } else { $q += "&tail=$Tail" }
        $resp = Invoke-ProbeRaw "/logs?$q"
        $size = $resp.Headers['X-Log-Size']
        Write-Host "# log=$File total_bytes=$size"
        Write-Output $resp.Content
    }
    'analyze' {
        Invoke-ProbeGet "/analyze?stage=$Stage" | ConvertTo-Json -Depth 6
    }
    'dump' {
        if (-not $Out) {
            $ts = Get-Date -Format 'yyyyMMdd-HHmmss'
            $Out = "out/probe/$Stage-$ts.bmp"
        }
        $saved = Invoke-ProbeRaw "/dump?stage=$Stage" -OutFile $Out
        $lenBytes = (Get-Item $saved).Length
        if ($Png) {
            Add-Type -AssemblyName System.Drawing
            $pngPath = [System.IO.Path]::ChangeExtension($saved, '.png')
            $bmp = [System.Drawing.Bitmap]::new((Resolve-Path $saved).Path)
            $bmp.Save($pngPath, [System.Drawing.Imaging.ImageFormat]::Png)
            $bmp.Dispose()
            Write-Output "Saved $saved ($lenBytes bytes) and $pngPath"
        } else {
            Write-Output "Saved $saved ($lenBytes bytes)"
        }
    }
    'mode' {
        $parts = @()
        if ($Blit -ge 0) { $parts += "blit=$Blit" }
        if ($Blend -ge -1) { $parts += "blend=$Blend" }
        if ($ViDisable -ne '') { $parts += "vi_disable=$ViDisable" }
        if ($Osd -ge -1) { $parts += "osd=$Osd" }
        if ($ScalingFilter -ge -1) { $parts += "scaling_filter=$ScalingFilter" }
        if ($Dynarec -ge 0) { $parts += "dynarec=$Dynarec" }
        $q = if ($parts.Count) { '?' + ($parts -join '&') } else { '' }
        Invoke-ProbeGet "/mode$q" | ConvertTo-Json -Depth 6
    }
    'state' { Invoke-ProbeGet '/state' | ConvertTo-Json -Depth 4 }
    'games' { Invoke-ProbeGet '/games' | ForEach-Object { $_ } | Format-Table index, title, cart_id, region -AutoSize }
    'launch' {
        if (-not $Game) { throw 'launch needs -Game.' }
        $null = Invoke-ProbeControl "/launch?game=$([uri]::EscapeDataString($Game))"
        Wait-ProbePhase 'game' | ConvertTo-Json -Depth 4
    }
    'resume' {
        $null = Invoke-ProbeControl '/resume'
        Wait-ProbePhase 'game' | ConvertTo-Json -Depth 4
    }
    'exit' {
        $null = Invoke-ProbeControl '/exit'
        Wait-ProbePhase 'menu' | ConvertTo-Json -Depth 4
    }
    'input' { Invoke-ProbeControl "/input?seq=$([uri]::EscapeDataString($Seq))" | ConvertTo-Json -Depth 4 }
    'say' { Invoke-ProbeControl "/message?text=$([uri]::EscapeDataString($Text))" | ConvertTo-Json -Depth 4 }
    'netplay' {
        $reply = if ($Do) {
            Invoke-ProbeControl ("/netplay/do?action=$Do&game=$([uri]::EscapeDataString($Game))&value=$([uri]::EscapeDataString($Value))" +
                "&id=$Id&players=$Players&internet=$([int][bool]$Internet)")
        } else { Invoke-ProbeGet '/netplay' }
        $reply | ConvertTo-Json -Depth 8
    }
    'measure' {
        $previous = $null
        $clock = [Diagnostics.Stopwatch]::StartNew()
        $rows = for ($i = 0; $i -le [math]::Ceiling($Seconds / $Interval); $i++) {
            $wait = $i * $Interval * 1000 - $clock.ElapsedMilliseconds
            if ($wait -gt 0) { Start-Sleep -Milliseconds $wait }
            $now = @{ Ms = $clock.Elapsed.TotalMilliseconds; Perf = Invoke-ProbeGet '/perf' }
            if ($previous) {
                $a = $previous.Perf; $b = $now.Perf
                $frames = $b.total_frames - $a.total_frames
                if ($frames -gt 0) {
                    $ms = $now.Ms - $previous.Ms
                    $t = $b.timing; $u = $a.timing
                    [pscustomobject]@{
                        frame    = $b.total_frames
                        vi_s     = [math]::Round($frames * 1000 / $ms, 1)
                        ms       = [math]::Round($ms / $frames, 2)
                        gt20     = $b.slow_gt20_total - $a.slow_gt20_total
                        gt33     = $b.slow_gt33_total - $a.slow_gt33_total
                        rsp_ms   = [math]::Round(($t.rsp_ms - $u.rsp_ms) / $frames, 2)
                        rsp_runs = [int](($t.rsp_calls - $u.rsp_calls) / $frames)
                        pace_ms  = [math]::Round(($t.pace_ms - $u.pace_ms) / $frames, 2)
                        rdp_ms   = $b.rdp_cmd_ms.avg
                        kinstr   = [int](($t.dynarec_native_calls - $u.dynarec_native_calls) / $frames / 1000)
                        chains   = [int](($t.dynarec_superloop_entries - $u.dynarec_superloop_entries) / $frames)
                        compiled = $t.dynarec_compiled_blocks - $u.dynarec_compiled_blocks
                        flushes  = $t.dynarec_arena_flushes - $u.dynarec_arena_flushes
                    }
                }
            }
            $previous = $now
        }
        if (-not $rows) { throw 'No frames were presented while measuring.' }
        $rows | Format-Table -AutoSize | Out-String -Width 200
        # Audio reports are written every five seconds.
        (Invoke-ProbeGet "/logs?file=host&tail=400") -split "`n" | Select-String 'audio: input' |
            Select-Object -Last ([math]::Ceiling($Seconds / 5)) | ForEach-Object {
                if ($_.Line -match '^(\S+ \S+).*underrun=(\d+).*concealed=(\d+)(?: stretched=(\d+))?') {
                    "$($Matches[1]) missing=$($Matches[2]) concealed=$($Matches[3]) stretched=$($Matches[4])"
                }
            }
    }
    'probe' {        Invoke-ProbeGet "/probe?test=$Test" | ConvertTo-Json -Depth 6
    }
    'mem' {
        Invoke-ProbeGet "/mem?offset=$Offset&len=$Len" | ConvertTo-Json -Depth 6
    }
    'matrix' {
        Write-Host "=== 1. STATUS ($base) ==="
        $st = Invoke-ProbeGet '/status'
        $origBlit = $st.core.blit_mode
        Write-Host ("host={0} pkg={1} ram={2}/{3}MB fps={4} vi/s={5} scale={6}x{7} fmt={8} flags={9}" -f `
            $st.host.device_family, $st.host.package, $st.host.mem_used_mb, $st.host.mem_limit_mb, `
            $st.core.fps, $st.core.vi_per_sec, $st.core.scale_image.width, $st.core.scale_image.height, `
            $st.core.scale_image.format, $st.core.scale_image.flags)

        Write-Host "`n=== 2. GPU MICRO-PROBES ==="
        $r02 = Invoke-ProbeGet '/probe?test=r02'
        Write-Host ("r02: pass={0}" -f $r02.pass)
        $rtv = Invoke-ProbeGet '/probe?test=rtv_to_srv'
        Write-Host ("rtv_to_srv: pass1(upload->rt)={0} (mismatches={1}) | pass2(rtv->srv)={2} (mismatches={3})" -f `
            $rtv.pass1_uploaded_to_rt.pass, $rtv.pass1_uploaded_to_rt.mismatches, `
            $rtv.pass2_rtv_to_srv.pass, $rtv.pass2_rtv_to_srv.mismatches)
        $s16 = Invoke-ProbeGet '/probe?test=ssbo16'
        Write-Host ("ssbo16: pass={0} bytes_err={1} halves_err={2} results_err={3} (r0={4})" -f `
            $s16.pass, $s16.bytes.mismatches, $s16.halves.mismatches, $s16.results.mismatches, $s16.results.got)
        $a32 = Invoke-ProbeGet '/probe?test=ssbo32_atomic'
        Write-Host ("ssbo32_atomic: pass={0} mismatches={1} (first={2} exp={3} got={4})" -f `
            $a32.pass, $a32.mismatches, $a32.first, $a32.exp, $a32.got)
        $p16 = Invoke-ProbeGet '/probe?test=ssbo16_plain'
        Write-Host ("ssbo16_plain: pass={0} mismatches={1} (first={2} exp={3} got={4})" -f `
            $p16.pass, $p16.mismatches, $p16.first, $p16.exp, $p16.got)
        $sh32 = Invoke-ProbeGet '/probe?test=shared32'
        Write-Host ("shared32: pass={0} mismatches={1} (first={2} exp={3} got={4})" -f `
            $sh32.pass, $sh32.mismatches, $sh32.first, $sh32.exp, $sh32.got)

        Write-Host "`n=== 3. BLIT MATRIX (0=direct 1=copy 2=pattern 3=staging 4=linear) ==="
        $rows = @()
        try {
            foreach ($m in 0..4) {
                $null = Invoke-ProbeGet "/mode?blit=$m"
                Start-Sleep -Milliseconds 150
                $src = Invoke-ProbeGet '/analyze?stage=blit_src'
                $post = Invoke-ProbeGet '/analyze?stage=post_blit'
                $rows += [pscustomobject]@{
                    blit        = $m
                    src_hdiff   = $src.h_diff_avg
                    post_hdiff  = $post.h_diff_avg
                    post_vdiff  = $post.v_diff_avg
                    non_blk_pct = $post.non_black_pct
                    post_fnv    = $post.fnv1a
                }
            }
        } finally {
            if ($origBlit -ge 0) { $null = Invoke-ProbeGet "/mode?blit=$origBlit" }
        }
        $rows | Format-Table -AutoSize
    }
}
