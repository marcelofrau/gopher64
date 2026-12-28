<#
.SYNOPSIS
    Creates the distributable zip of the Gopher64 UWP package (Xbox Dev Mode / Windows) from an existing build.

.DESCRIPTION
    Run scripts/uwp/build-host.ps1 first. This script takes the newest MSBuild package folder for the configuration and
    produces, under out/dist:

      gopher64-uwp_<version>_x64[_Debug].zip
        gopher64-uwp_<version>_x64[_Debug].msix   signed app package
        gopher64-uwp_<version>_x64[_Debug].cer    signing certificate (PC installs need it trusted)
        Dependencies\x64\Microsoft.VCLibs*.appx  framework dependency (install on Xbox together with the .msix)
        Install.ps1, Add-AppDevPackage.ps1, Add-AppDevPackage.resources\   Visual Studio PC installer
        INSTALL.md                                Xbox Dev Mode and Windows installation guide
        LICENSE                                   GPL-3.0 license
        THIRD_PARTY_LICENSES.md                   third-party component licenses and source links

      gopher64-uwp_<version>_x64[_Debug]_symbols.zip  debug symbols (.appxsym / .pdb), when present

    Older distributables of the same configuration are pruned from out/dist, keeping the last two versions.
    Writes version, zip, and symbols to $env:GITHUB_OUTPUT when running in GitHub Actions.

.PARAMETER Configuration
    Debug or Release; must match what was built.

.EXAMPLE
    pwsh scripts/uwp/package.ps1 -Configuration Release
#>
[CmdletBinding()]
param(
    [ValidateSet('Debug', 'Release')][string]$Configuration = 'Release'
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
. (Join-Path $PSScriptRoot 'common.ps1')

$root = Resolve-UwpPhysicalPath (Join-Path $PSScriptRoot '../..')
$output = Get-UwpHostOutputDir $root ''
$pkg = Find-UwpPackage -Output $output -Configuration $Configuration
if (-not $pkg) { throw "No $Configuration UWP package found; run scripts/uwp/build-host.ps1 -Configuration $Configuration first." }
if ($pkg.Dependencies.Count -eq 0) { throw "No x64 dependency packages found in $($pkg.Dir)\Dependencies\x64" }

# Validate package identity and runtime files before distributing.
$null = Get-UwpPackage $pkg.Msix.FullName

$suffix = if ($Configuration -eq 'Debug') { '_Debug' } else { '' }
$name = "gopher64-uwp_$($pkg.Version)_x64$suffix"
$distRoot = Join-Path $root 'out/dist'
$staging = Join-Path $distRoot $name
$zip = Join-Path $distRoot "$name.zip"
$symbolsZip = Join-Path $distRoot "${name}_symbols.zip"

New-Item -ItemType Directory -Path $distRoot -Force | Out-Null
if (Test-Path -LiteralPath $staging) {
    Remove-Item -LiteralPath $staging -Recurse -Force
}
New-Item -ItemType Directory -Path (Join-Path $staging 'Dependencies/x64') -Force | Out-Null

Copy-Item -LiteralPath $pkg.Msix.FullName -Destination $staging
if ($pkg.Certificate) { Copy-Item -LiteralPath $pkg.Certificate.FullName -Destination $staging }
$pkg.Dependencies | ForEach-Object { Copy-Item -LiteralPath $_.FullName -Destination (Join-Path $staging 'Dependencies/x64') }
foreach ($installer in 'Install.ps1', 'Add-AppDevPackage.ps1', 'Add-AppDevPackage.resources') {
    $path = Join-Path $pkg.Dir $installer
    if (Test-Path -LiteralPath $path) { Copy-Item -LiteralPath $path -Destination $staging -Recurse }
}

Copy-Item -LiteralPath (Join-Path $root 'LICENSE') -Destination (Join-Path $staging 'LICENSE')
Copy-Item -LiteralPath (Join-Path $root 'docs/xbox-port/THIRD_PARTY_LICENSES.md') -Destination (Join-Path $staging 'THIRD_PARTY_LICENSES.md')

$msixName = $pkg.Msix.Name
$depNames = ($pkg.Dependencies | ForEach-Object { "``Dependencies\x64\$($_.Name)``" }) -join ', '
@"
# Gopher64 UWP $($pkg.Version) (x64)

Nintendo 64 emulator for **Xbox Series X|S (Dev Mode)** and **Windows 10/11 (UWP)**.
Independent Xbox/UWP fork of [Gopher64](https://github.com/gopher64/gopher64) — report Xbox/UWP issues at
https://github.com/marcelofrau/gopher64 (do not report port issues upstream).

## Xbox Series X|S (Dev Mode)

1. Open the Xbox Device Portal in a browser: ``https://<xbox-ip>:11443`` (enable Remote Access in Dev Home).
2. Go to *Home* -> *My games & apps* -> **Add** -> select ``$msixName`` -> **Next**.
3. Under dependencies, add $depNames -> click **Start** to install.
4. **Required:** In Dev Home on the console, highlight **Gopher64** -> press the **View** button -> *View details* ->
   set **App type: Game** (the default *App* mode restricts memory and GPU budgets).
5. Launch **Gopher64**. On first launch, follow the welcome guide to select your ROM folder.
   - To load ROMs from an external NTFS USB drive, grant UWP read/write permissions on a PC (Administrator PowerShell):
     ``icacls E:\ /grant "*S-1-15-2-1:(OI)(CI)F" /T`` (replace ``E:`` with your drive letter).
   - App data, saves, savestates, and logs live in ``LocalState`` (accessible via Device Portal File Explorer under
     ``LocalAppData\<PackageFamilyName>\LocalState\``).
6. Navigation is gamepad-first: **A** selects, **B** goes back, and **L3 + R3** (or **View + Menu**) opens the in-game pause menu.

## Windows 10/11 (PC)

1. Enable Developer Mode (*Settings* -> *System* -> *For developers*).
2. Extract this archive to a folder.
3. Right-click ``Install.ps1`` -> *Run with PowerShell*. It trusts the signing certificate (prompts for elevation),
   installs the VCLibs dependency, and registers **Gopher64**.
4. Launch **Gopher64** from the Start menu.

## Netplay Notes

- Netplay rooms work between copies of this UWP port on LAN or over the internet by short room code.
- Every player must run the **exact same release version** of Gopher64 UWP and the **exact same ROM file**.

## Logs & Licenses

- Host log: ``LocalState\gopher64-host.log``
- Mesa Dozen log: ``LocalState\gopher64-mesa.log``
- Licenses: see ``LICENSE`` (GPL-3.0) and ``THIRD_PARTY_LICENSES.md``.
"@ | Set-Content -LiteralPath (Join-Path $staging 'INSTALL.md') -Encoding utf8NoBOM

Compress-Archive -Path (Join-Path $staging '*') -DestinationPath $zip -Force
$zipMb = [math]::Round((Get-Item -LiteralPath $zip).Length / 1MB, 2)
Write-Host "Distributable: $zip ($zipMb MB)" -ForegroundColor Green

$symbolsCreated = $false
$pdb = Join-Path $output "$Configuration/gopher64-uwp.pdb"
$symbolInputs = @()
if ($pkg.Symbols) { $symbolInputs += $pkg.Symbols.FullName }
if (Test-Path -LiteralPath $pdb) { $symbolInputs += $pdb }
if ($symbolInputs.Count -gt 0) {
    Compress-Archive -Path $symbolInputs -DestinationPath $symbolsZip -Force
    $symMb = [math]::Round((Get-Item -LiteralPath $symbolsZip).Length / 1MB, 2)
    Write-Host "Symbols:       $symbolsZip ($symMb MB)" -ForegroundColor Green
    $symbolsCreated = $true
}

Remove-Item -LiteralPath $staging -Recurse -Force
Remove-OldUwpArtifacts -Path $distRoot -Current $pkg.Version `
    -Pattern "^gopher64-uwp_(\d+\.\d+\.\d+\.\d+)_x64$suffix(?:_symbols)?(?:\.zip)?$" -Keep 2

if ($env:GITHUB_OUTPUT) {
    "version=$($pkg.Version)" | Out-File -FilePath $env:GITHUB_OUTPUT -Append -Encoding utf8
    "zip=$zip" | Out-File -FilePath $env:GITHUB_OUTPUT -Append -Encoding utf8
    if ($symbolsCreated) {
        "symbols=$symbolsZip" | Out-File -FilePath $env:GITHUB_OUTPUT -Append -Encoding utf8
    }
}
