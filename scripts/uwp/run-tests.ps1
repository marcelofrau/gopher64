# Runs the port's fast host-side unit tests: standalone C++ suites (clang++, optional LLVM coverage),
# the PowerShell script tests, and optionally the Rust lib tests.
#   ./scripts/uwp/run-tests.ps1 [-Coverage] [-Rust]
param(
    [switch]$Coverage,
    [switch]$Rust
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path

function Find-LlvmDir {
    $candidates = @(
        "$env:ProgramFiles\Microsoft Visual Studio\18\Enterprise\VC\Tools\Llvm\x64\bin",
        "$env:ProgramFiles\Microsoft Visual Studio\18\Community\VC\Tools\Llvm\x64\bin",
        "$env:ProgramFiles\Microsoft Visual Studio\18\BuildTools\VC\Tools\Llvm\x64\bin",
        "$env:ProgramFiles\LLVM\bin",
        "$env:ProgramFiles\Microsoft Visual Studio\2022\Enterprise\VC\Tools\Llvm\x64\bin",
        "$env:ProgramFiles\Microsoft Visual Studio\2022\Community\VC\Tools\Llvm\x64\bin",
        "$env:ProgramFiles\Microsoft Visual Studio\2022\BuildTools\VC\Tools\Llvm\x64\bin"
    )
    $cmd = Get-Command 'clang++' -ErrorAction SilentlyContinue
    if ($cmd) { $candidates += (Split-Path -Parent $cmd.Source) }
    foreach ($dir in $candidates) {
        if ($dir -and (Test-Path (Join-Path $dir 'clang++.exe')) -and
            (-not $Coverage -or ((Test-Path (Join-Path $dir 'llvm-profdata.exe')) -and (Test-Path (Join-Path $dir 'llvm-cov.exe'))))) {
            return $dir
        }
    }
    throw 'Matching LLVM toolchain (clang++, llvm-profdata, llvm-cov) not found'
}

$llvmDir = Find-LlvmDir
$clang   = Join-Path $llvmDir 'clang++.exe'
$clangC  = Join-Path $llvmDir 'clang.exe'
$out = Join-Path $root 'out\host-tests'
New-Item -ItemType Directory -Force $out | Out-Null
Remove-Item "$out\*.profraw", "$out\*.profdata" -ErrorAction SilentlyContinue

$volkInc = Join-Path $root 'parallel-rdp\parallel-rdp-standalone\volk'
$vkInc   = Join-Path $root 'parallel-rdp\parallel-rdp-standalone\vulkan-headers\include'

$suites = @(
    @{ Name = 'protocol';           Sources = @('uwp\host\tests\protocol_test.cpp'); Extra = @(); Args = @() },
    @{ Name = 'remote_control';     Sources = @('uwp\host\tests\remote_control_test.cpp'); Extra = @(); Args = @() },
    @{ Name = 'probe_helpers';      Sources = @('uwp\host\tests\probe_helpers_test.cpp'); Extra = @(); Args = @() },
    @{ Name = 'host_log';           Sources = @('uwp\host\tests\host_log_test.cpp', 'uwp\host\host_log.cpp'); Extra = @(); TempDirArg = $true },
    @{ Name = 'xaudio2_resample';   Sources = @('uwp\audio\tests\g64_xaudio2_resample_test.cpp'); Extra = @(); Args = @() },
    @{ Name = 'dozen_timing';       Sources = @('uwp\compat\tests\dozen_timing_test.cpp'); CSources = @('parallel-rdp\parallel-rdp-standalone\volk\volk.c'); Extra = @("-I$volkInc", "-I$vkInc"); Args = @() },
    @{ Name = 'vulkan_feature_log'; Sources = @('uwp\compat\tests\vulkan_feature_log_test.cpp'); Extra = @("-I$volkInc", "-I$vkInc"); Args = @() },
    @{ Name = 'rdp_environment';    Sources = @('uwp\compat\tests\rdp_environment_test.cpp', 'uwp\compat\tests\rdp_environment_other.cpp'); Extra = @(); Args = @() },
    @{ Name = 'pause_achievements'; Sources = @('uwp\compat\tests\pause_achievements_test.cpp'); CSources = @('uwp\compat\pause_achievements.c'); Extra = @("-I$root\uwp\compat\tests\shim"); Args = @() },
    @{ Name = 'soft_raster';        Sources = @('uwp\shell\tests\soft_raster_test.cpp'); Extra = @("-I$root\uwp\shell\tests\shim"); Args = @() }
)

$failed = @()
$binaries = @()
foreach ($suite in $suites) {
    $exe = Join-Path $out "$($suite.Name).exe"
    $objs = @()
    $cFailed = $false
    if ($suite.CSources) {
        foreach ($cRel in $suite.CSources) {
            $cObj = Join-Path $out "$($suite.Name)_$([IO.Path]::GetFileNameWithoutExtension($cRel)).obj"
            $cArgs = @('-std=c17', '-UNDEBUG', '-Wno-everything', '-c', (Join-Path $root $cRel), '-o', $cObj)
            if ($Coverage) { $cArgs += @('-fprofile-instr-generate', '-fcoverage-mapping') }
            $cArgs += $suite.Extra
            & $clangC @cArgs
            if ($LASTEXITCODE -ne 0) { $cFailed = $true; break }
            $objs += $cObj
        }
    }
    if ($cFailed) { $failed += "$($suite.Name) (C compile)"; continue }

    $args = @('-std=c++20', '-UNDEBUG', '-D_ALLOW_COMPILER_AND_STL_VERSION_MISMATCH', '-Wno-everything', "-I$root\uwp")
    if ($Coverage) { $args += @('-fprofile-instr-generate', '-fcoverage-mapping') }
    $args += $suite.Extra
    foreach ($sRel in $suite.Sources) { $args += (Join-Path $root $sRel) }
    $args += $objs
    $args += @('-o', $exe)

    Write-Host "==> Compiling $($suite.Name)"
    & $clang @args
    if ($LASTEXITCODE -ne 0) { $failed += "$($suite.Name) (compile)"; continue }

    $env:LLVM_PROFILE_FILE = Join-Path $out "$($suite.Name).profraw"
    $runArgs = @()
    $tmpDir = $null
    if ($suite.TempDirArg) {
        $tmpDir = Join-Path ([IO.Path]::GetTempPath()) ("g64-test-" + [guid]::NewGuid().ToString('N'))
        New-Item -ItemType Directory -Force $tmpDir | Out-Null
        $runArgs = @($tmpDir)
    }
    try {
        & $exe @runArgs
        if ($LASTEXITCODE -ne 0) { $failed += $suite.Name } else { Write-Host "PASS: $($suite.Name)" }
    } finally {
        if ($tmpDir -and (Test-Path $tmpDir)) { Remove-Item $tmpDir -Recurse -Force -ErrorAction SilentlyContinue }
    }
    $binaries += $exe
}

if ($Coverage -and $binaries.Count -gt 0) {
    $profdata = Join-Path $llvmDir 'llvm-profdata.exe'
    $cov = Join-Path $llvmDir 'llvm-cov.exe'
    $raw = Get-ChildItem "$out\*.profraw" | ForEach-Object FullName
    if ($raw) {
        & $profdata merge -sparse @raw -o "$out\all.profdata"
        if ($LASTEXITCODE -ne 0) { throw "llvm-profdata merge failed ($LASTEXITCODE)" }
        $objects = @()
        foreach ($b in $binaries | Select-Object -Skip 1) { $objects += @('-object', $b) }
        Write-Host "`n=== Gopher64 UWP C++ Unit Test Coverage ==="
        & $cov report $binaries[0] @objects "-instr-profile=$out\all.profdata" `
            "-ignore-filename-regex=(tests[\\/]|parallel-rdp[\\/]|[\\/]MSVC|Windows Kits|include[\\/]c\+\+)"
        if ($LASTEXITCODE -ne 0) { throw "llvm-cov report failed ($LASTEXITCODE)" }
    }
}

# Parameterless PowerShell script tests (no GPU / game / network / MSBuild needed).
$scriptTests = @('package-version', 'audit-imports', 'cargo-host-lib', 'host-build-dir', 'probe-timing', 'dozen-selection')
foreach ($name in $scriptTests) {
    $path = Join-Path $root "scripts\uwp\tests\$name.tests.ps1"
    if (-not (Test-Path $path)) { continue }
    Write-Host "==> $name.tests.ps1"
    $global:LASTEXITCODE = 0
    try { & $path; if ($LASTEXITCODE -gt 0) { throw "exit $LASTEXITCODE" } }
    catch { $failed += "$name.tests.ps1 ($_)" }
}

if ($Rust) {
    Push-Location $root
    try {
        $env:CFLAGS = '-fno-lto'
        $env:CXXFLAGS = '-fno-lto'
        cargo test --lib --locked --no-default-features --release
        if ($LASTEXITCODE -ne 0) { $failed += 'cargo test' }
    } finally { Pop-Location }
}

if ($failed.Count) {
    Write-Host "`nFAILED: $($failed -join ', ')" -ForegroundColor Red
    exit 1
}
Write-Host "`nAll $($suites.Count) C++ unit test suites and $($scriptTests.Count) PowerShell script tests PASSED." -ForegroundColor Green
