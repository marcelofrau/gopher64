$ErrorActionPreference = 'Stop'
$perf = @{
    total_frames = 600; window_samples = 120; other_ms = @{ avg = 14.5 }
    timing = @{ rsp_ms = 3000; pace_ms = 600 }
    video_avg = @{ swapchain_mode = 1; cmd_wait_ms = 0.5; begin_ms = 1; end_ms = 2; acquire_ms = 0.25; queue_present_ms = 1.5; reused_images = 2 }
    window_avg = @{ rsp_exclusive_ms = 4.0; rsp_rdp_cmd_ms = 0.75; rsp_rdp_sync_ms = 0.25; pace_ms = 1.0; rsp_calls = 6200.0 }
}

$perf.video_avg.context_ms = 0.4
$perf.video_avg.recycle_ms = 0.3
$perf.video_avg.pools_ms = 0.1
$perf.video_avg.command_pools_ms = 0.08
$perf.video_avg.query_pools_ms = 0.01
$perf.video_avg.dispatch_indirect = 12
$perf.video_avg.views_ms = 0.02
$perf.video_avg.destroy_images_ms = 0.05
$perf.video_avg.free_memory_ms = 0.03
$perf.video_avg.cmd_submit_ms = 0.4
$perf.video_avg.cmd_submissions = 7
$perf.video_avg.input_ms = 0.2
$perf.cadence = @{ long_short = 58; origin_changes = 59; max_origin_ms = 34.5 }

function Invoke-RestMethod($Uri, $Method, $TimeoutSec) {
    switch (([uri]$Uri).AbsolutePath) {
        '/status' { return @{ core = @{ viewport = @(0, 0, 640, 480) } } }
        '/config' { return @{} }
        '/perf' { return $perf }
        default { throw "Unexpected request: $Uri" }
    }
}

function Read-Diag {
    (& "$PSScriptRoot/../probe.ps1" diag -Url 'http://mock.invalid' 6>&1 | Out-String) -replace '(?<=\d),(?=\d)', '.'
}

$text = Read-Diag
if ($text -notmatch 'Cadence: >20ms then <14ms=58 origin changes=59 max interval=34\.5ms') { throw $text }
if ($text -notmatch 'cpu\+unmeasured~=9\.50ms rsp_exclusive~=4\.00ms' -or
    $text -notmatch 'cmd=0\.750ms sync=0\.250ms' -or
    $text -notmatch 'mode=MAILBOX begin=1ms \(acquire=0\.25ms\) end=2ms \(queue_present=1\.5ms\)' -or
    $text -notmatch 'context=0\.4ms \(includes recycle=0\.3ms\) input=0\.2ms other=0\.1500ms' -or
    $text -notmatch 'Recycle .*images=0\.05 memory=0\.03 other=0\.1000' -or
    $text -notmatch 'command=0\.08 query=0\.01 bookkeeping=0\.0100 indirect dispatches/frame=12' -or
    $text -notmatch '7 Granite submissions/frame, 0\.4ms/frame' -or
    $text -notmatch 'VI images reused/frame: 2') { throw $text }
$perf.Remove('video_avg')
$perf.Remove('cadence')
$perf.Remove('window_avg')
$text = Read-Diag
if ($text -notmatch 'rsp_inclusive~=3000ms' -or $text -match 'cpu\+unmeasured') { throw $text }
Write-Host 'PASS: window timing excludes nested RDP once; legacy totals remain cumulative.'
