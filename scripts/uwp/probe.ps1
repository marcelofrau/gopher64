<#
.SYNOPSIS
  Client CLI for the Gopher64 UWP live HTTP probe (TCP port 8765).
.DESCRIPTION
  Talks to a running Gopher64 UWP instance on PC (default http://127.0.0.1:8765) or Xbox
  ($env:GOPHER64_XBOX_PROBE_URL or -Url). Never deploys or launches the app.
.EXAMPLE
  pwsh -NoProfile -File scripts/uwp/probe.ps1 status
  pwsh -NoProfile -File scripts/uwp/probe.ps1 logs -File mesa -Tail 80
  pwsh -NoProfile -File scripts/uwp/probe.ps1 matrix -Url http://<xbox-ip>:8765
#>
[CmdletBinding()]
param(
    [Parameter(Position = 0)]
    [ValidateSet('status', 'logs', 'analyze', 'dump', 'mode', 'probe', 'mem', 'matrix')]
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

    [ValidateSet('rtv_to_srv', 'ssbo16', 'ssbo32_atomic', 'ssbo16_plain', 'shared32', 'r02')]
    [string]$Test = 'ssbo16',

    [switch]$Png,

    [string]$Offset = '0',
    [int]$Len = 256,

    [int]$TimeoutSec = 5
)

$ErrorActionPreference = 'Stop'
$base = $Url.TrimEnd('/')

function Invoke-ProbeGet([string]$Path) {
    return Invoke-RestMethod -Uri "$base$Path" -Method Get -TimeoutSec $TimeoutSec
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
        $q = if ($parts.Count) { '?' + ($parts -join '&') } else { '' }
        Invoke-ProbeGet "/mode$q" | ConvertTo-Json -Depth 6
    }
    'probe' {
        Invoke-ProbeGet "/probe?test=$Test" | ConvertTo-Json -Depth 6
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
