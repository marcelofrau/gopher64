<#
.SYNOPSIS
    Ensures out/uwp-dozen contains the pinned Mesa Dozen (vulkan_dzn.dll) and dxil.dll pair.

.DESCRIPTION
    Checks out/uwp-dozen/ first. If both DLLs already exist and match the pinned SHA-256 hashes (or if -AcceptExisting
    is used for local driver experiments), exits immediately. Otherwise downloads the pinned archive from the
    marcelofrau/mesa-uwp release (or $env:GOPHER64_DOZEN_URL), verifies both SHA-256 hashes, and extracts them into
    out/uwp-dozen/.

.EXAMPLE
    pwsh scripts/uwp/fetch-dozen.ps1
#>
[CmdletBinding()]
param(
    [string]$Url = $(if ($env:GOPHER64_DOZEN_URL) { $env:GOPHER64_DOZEN_URL } else { 'https://github.com/marcelofrau/mesa-uwp/releases/download/gopher64-dzn-f73a118/gopher64-dozen-x64.zip' }),
    [string]$VulkanDznSha256 = '5BE5809ACD73F82F6816CEF15EF8E56926556719A3D94BB3025C480968FF9005',
    [string]$DxilSha256      = 'DB108FFEF7BCECB984BDCCF2B4725719D65B2CE7F1EBC40019DBE6C5A7016E09',
    [switch]$Force
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
. (Join-Path $PSScriptRoot 'common.ps1')

$root = Resolve-UwpPhysicalPath (Join-Path $PSScriptRoot '../..')
$dozenDir = Join-Path $root 'out/uwp-dozen'
$expected = @{
    'vulkan_dzn.dll' = $VulkanDznSha256.ToUpperInvariant()
    'dxil.dll'       = $DxilSha256.ToUpperInvariant()
}

function Test-DozenPair([string]$Dir) {
    foreach ($name in $expected.Keys) {
        $path = Join-Path $Dir $name
        if (-not (Test-Path -LiteralPath $path -PathType Leaf)) { return $false }
        $actual = (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash.ToUpperInvariant()
        if ($actual -ne $expected[$name]) { return $false }
    }
    return $true
}

if (-not $Force -and (Test-DozenPair $dozenDir)) {
    Write-Host "Mesa Dozen DLLs already verified in $dozenDir" -ForegroundColor Green
    exit 0
}

New-Item -ItemType Directory -Path $dozenDir -Force | Out-Null
$tempDir = Join-Path ([IO.Path]::GetTempPath()) "gopher64-dozen-$([guid]::NewGuid().ToString('N'))"
New-Item -ItemType Directory -Path $tempDir -Force | Out-Null
try {
    $archive = Join-Path $tempDir 'gopher64-dozen-x64.zip'
    Write-Host "==> Downloading Mesa Dozen bundle: $Url"
    Invoke-WebRequest -Uri $Url -OutFile $archive
    Expand-Archive -LiteralPath $archive -DestinationPath $tempDir -Force

    foreach ($name in $expected.Keys) {
        $found = Get-ChildItem -LiteralPath $tempDir -Filter $name -Recurse -File | Select-Object -First 1
        if (-not $found) { throw "Downloaded archive did not contain $name" }
        $actual = (Get-FileHash -LiteralPath $found.FullName -Algorithm SHA256).Hash.ToUpperInvariant()
        if ($actual -ne $expected[$name]) {
            throw "SHA-256 mismatch for ${name}: expected $($expected[$name]), got $actual"
        }
        Copy-Item -LiteralPath $found.FullName -Destination (Join-Path $dozenDir $name) -Force
    }
    Write-Host "Mesa Dozen DLLs verified and installed to $dozenDir" -ForegroundColor Green
} finally {
    Remove-Item -LiteralPath $tempDir -Recurse -Force -ErrorAction SilentlyContinue
}
