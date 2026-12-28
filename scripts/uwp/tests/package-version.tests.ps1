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

    # Missing uwp/build_number.txt starts at 0; Get-UwpPackageVersion does not mutate it.
    Assert-Equal (Get-UwpBaseVersion $temp) '1.2.6'
    Assert-Equal (Get-UwpBuildNumber $temp) 0
    Assert-Equal (Get-UwpPackageVersion $temp) '1.2.6.0'
    Assert-Equal (Get-UwpPackageVersion $temp) '1.2.6.0'

    # New-UwpPackageVersion increments uwp/build_number.txt; Set-UwpBuildNumber jumps cleanly.
    Assert-Equal (New-UwpPackageVersion $temp $output) '1.2.6.1'
    Assert-Equal (New-UwpPackageVersion $temp $output) '1.2.6.2'
    Assert-Equal (Get-UwpPackageVersion $temp) '1.2.6.2'
    Set-UwpBuildNumber $temp 924
    Assert-Equal (Get-UwpPackageVersion $temp) '1.2.6.924'

    # An upstream update keeps the tracked build counter.
    (Get-Content $cargo -Raw).Replace('1.2.6', '1.3.0') | Set-Content $cargo
    Assert-Equal (Get-UwpPackageVersion $temp) '1.3.0.924'
    Assert-Equal (New-UwpPackageVersion $temp $output) '1.3.0.925'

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

    $dist = Join-Path $output 'dist'
    New-Item -ItemType Directory -Path $dist -Force | Out-Null
    foreach ($v in @('1.2.6.921', '1.2.6.922', '1.2.6.923', '1.2.6.924')) {
        Set-Content (Join-Path $dist "gopher64-uwp_${v}_x64.zip") 'zip'
        Set-Content (Join-Path $dist "gopher64-uwp_${v}_x64_symbols.zip") 'sym'
    }
    Remove-OldUwpArtifacts -Path $dist -Current '1.2.6.924' -Pattern '^gopher64-uwp_(\d+\.\d+\.\d+\.\d+)_x64(?:_symbols)?(?:\.zip)?$' -Keep 2
    Assert-Equal ((Get-ChildItem $dist | ForEach-Object Name | Sort-Object) -join ',') `
        ((@('gopher64-uwp_1.2.6.923_x64.zip', 'gopher64-uwp_1.2.6.923_x64_symbols.zip', 'gopher64-uwp_1.2.6.924_x64.zip', 'gopher64-uwp_1.2.6.924_x64_symbols.zip') | Sort-Object) -join ',')
} finally { Remove-Item -LiteralPath $temp -Recurse -Force -ErrorAction SilentlyContinue }
Write-Host 'PASS: tracked package version, build counter and artifact cleanup.'
