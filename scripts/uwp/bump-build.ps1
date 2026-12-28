<#
.SYNOPSIS
    Increments or sets the tracked UWP build number (uwp/build_number.txt).

.DESCRIPTION
    The UWP package version is <Cargo.toml version>.<build number> (for example 1.2.6.924).
    Use this script before committing a release candidate or tagging uwp-vX.Y.Z.R.

.PARAMETER Set
    Optional explicit build number (0..65535). When omitted, increments the current build number by 1.

.EXAMPLE
    pwsh scripts/uwp/bump-build.ps1
    pwsh scripts/uwp/bump-build.ps1 -Set 924
#>
param(
    [int]$Set = -1
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
. (Join-Path $PSScriptRoot 'common.ps1')

$root = Resolve-UwpPhysicalPath (Join-Path $PSScriptRoot '../..')
$current = Get-UwpBuildNumber $root
$next = if ($PSBoundParameters.ContainsKey('Set')) { $Set } else { $current + 1 }
if ($next -lt 0 -or $next -gt 65535) {
    throw "UWP build number must be between 0 and 65535 (got $next)"
}

Set-UwpBuildNumber $root $next
$baseVersion = Get-UwpBaseVersion $root
Write-Host "UWP build number: $current -> $next (package version $baseVersion.$next)" -ForegroundColor Green
