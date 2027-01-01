<#
.SYNOPSIS
    Optionally builds, installs, and launches Gopher64 UWP locally on PC without opening Visual Studio.
.EXAMPLE
    pwsh -NoProfile -File scripts/uwp/run.ps1
    pwsh -NoProfile -File scripts/uwp/run.ps1 -Build -SkipRust
    pwsh -NoProfile -File scripts/uwp/run.ps1 -Build -Configuration Debug
#>
[CmdletBinding()]
param(
    [ValidateSet('Debug', 'Release')][string]$Configuration = 'Release',
    [switch]$Build,
    [switch]$SkipRust,
    [switch]$NoBump,
    [switch]$NoLaunch
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

. (Join-Path $PSScriptRoot 'common.ps1')
$root = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path

if ($Build) {
    $buildArgs = @{
        Configuration    = $Configuration
        SkipDependencies = $true
    }
    if ($SkipRust) { $buildArgs['SkipRust'] = $true }
    if ($NoBump) { $buildArgs['NoBump'] = $true }
    & (Join-Path $PSScriptRoot 'build-host.ps1') @buildArgs
    if ($LASTEXITCODE -ne 0) { throw "Build failed ($LASTEXITCODE)" }
}

$hostOut = Resolve-UwpPhysicalPath (Join-Path $root 'out\uwp-host')
$pkgRoot = Join-Path $hostOut 'AppPackages'
$suffix = if ($Configuration -eq 'Debug') { '_Debug' } else { '' }
$msix = Get-ChildItem $pkgRoot -Recurse -Filter "gopher64-uwp_*_x64${suffix}.msix" -ErrorAction SilentlyContinue |
    Sort-Object LastWriteTime -Descending | Select-Object -First 1
if (-not $msix) {
    throw "No gopher64-uwp_*_x64${suffix}.msix found under $pkgRoot; run scripts/uwp/build-host.ps1 -Configuration $Configuration first."
}

$installArgs = @{
    Package             = $msix.FullName
    InstallDependencies = $true
}
if (-not $NoLaunch) { $installArgs['Launch'] = $true }
& (Join-Path $PSScriptRoot 'install-pc.ps1') @installArgs
