$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
. (Join-Path $PSScriptRoot '../common.ps1')
$temp = Join-Path ([IO.Path]::GetTempPath()) "gopher64-version-$([guid]::NewGuid().ToString('N'))"
$output = Join-Path $temp 'out'
$packages = Join-Path $output 'AppPackages'
function Assert-Equal($Actual, $Expected) { if ("$Actual" -ne "$Expected") { throw "Expected '$Expected', got '$Actual'." } }
try {
    New-Item -ItemType Directory -Path $packages -Force | Out-Null
    $cargo = Join-Path $temp 'Cargo.toml'
    Set-Content $cargo "[package]`nname = `"gopher64`"`nversion = `"1.2.6`"`n[dependencies]`nx = { version = `"9.9.9`" }"
    Assert-Equal (New-UwpPackageVersion $temp $output) '1.2.6.1'
    Assert-Equal (New-UwpPackageVersion $temp $output) '1.2.6.2'
    # An upstream update keeps counting.
    (Get-Content $cargo -Raw).Replace('1.2.6', '1.3.0') | Set-Content $cargo
    Assert-Equal (New-UwpPackageVersion $temp $output) '1.3.0.3'
    # Old date-based packages do not affect the counter; numbered ones restore it.
    New-Item -ItemType Directory (Join-Path $packages 'gopher64-uwp_0.2551.1312.26111_x64_Test') | Out-Null
    Assert-Equal (New-UwpPackageVersion $temp $output) '1.3.0.4'
    New-Item -ItemType Directory (Join-Path $packages 'gopher64-uwp_1.3.0.40_x64_Test') | Out-Null
    Remove-Item (Join-Path $output 'build-number.txt')
    Assert-Equal (New-UwpPackageVersion $temp $output) '1.3.0.41'

    Get-ChildItem $packages | Remove-Item -Recurse
    $names = @(1..5 | ForEach-Object { "gopher64-uwp_1.2.6.${_}_x64_Test" }) + 'gopher64-uwp_1.2.6.0_x64_Debug_Test', 'keep-me'
    for ($i = 0; $i -lt $names.Count; $i++) {
        $dir = New-Item -ItemType Directory (Join-Path $packages $names[$i])
        $dir.LastWriteTimeUtc = [DateTime]::new(2026, 1, 1).AddMinutes($i)
    }
    Remove-OldUwpPackages $packages 'Release'
    Assert-Equal ((Get-ChildItem $packages | ForEach-Object Name | Sort-Object) -join ',') `
        (@('gopher64-uwp_1.2.6.0_x64_Debug_Test', 'gopher64-uwp_1.2.6.3_x64_Test', 'gopher64-uwp_1.2.6.4_x64_Test', 'gopher64-uwp_1.2.6.5_x64_Test', 'keep-me') -join ',')

    $audits = Join-Path $output 'audit'
    for ($i = 1; $i -le 5; $i++) { (New-Item -ItemType Directory (Join-Path $audits ("$i" * 32)) -Force).LastWriteTimeUtc = [DateTime]::new(2026, 1, 1).AddMinutes($i) }
    New-Item -ItemType Directory (Join-Path $audits 'notes') | Out-Null
    Remove-OldUwpAudits $audits
    Assert-Equal ((Get-ChildItem $audits | ForEach-Object { $_.Name[0] } | Sort-Object) -join '') '345n'
} finally { Remove-Item -LiteralPath $temp -Recurse -Force -ErrorAction SilentlyContinue }
Write-Host 'PASS: upstream package version, build counter and package cleanup.'
