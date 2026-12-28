function Test-UwpDebugCrtImport([string]$Module) {
    return $Module -match '^(vccorlib|msvcp|vcruntime|concrt|vcomp)[0-9_]*d(_app)?\.dll$|^ucrtbased\.dll$'
}

function Test-UwpAllowedAdvapiImports([string[]]$Lines) {
    $inside = $false
    $symbols = @()
    foreach ($line in $Lines) {
        if ($line -match '^\s{4}([A-Za-z0-9_.-]+\.dll)\s*$') {
            $inside = $Matches[1] -ieq 'advapi32.dll'
        } elseif ($line -match '^\s*Summary\s*$') {
            $inside = $false
        } elseif ($inside -and $line -match '^\s*Ordinal\s+\d+\s*$') {
            return $false
        } elseif ($inside -and $line -match '^\s+[0-9A-Fa-f]+\s+(\S+)\s*$') {
            $symbols += $Matches[1]
        }
    }
    if ($symbols.Count -eq 0) { return $false }
    foreach ($symbol in $symbols) {
        if ($symbol -cnotin @('EventRegister', 'EventUnregister', 'EventWriteTransfer')) { return $false }
    }
    return $true
}

function Resolve-UwpPhysicalPath([string]$Path, [int]$Depth = 0) {
    if ($Depth -gt 32) { throw "Too many links while resolving $Path" }
    if (-not [IO.Path]::IsPathRooted($Path)) { $Path = Join-Path (Get-Location).Path $Path }
    $path = [IO.Path]::GetFullPath($Path)
    $current = [IO.Path]::GetPathRoot($path)
    foreach ($part in $path.Substring($current.Length).Split([IO.Path]::DirectorySeparatorChar, [StringSplitOptions]::RemoveEmptyEntries)) {
        $next = Join-Path $current $part
        $item = Get-Item -LiteralPath $next -Force -ErrorAction SilentlyContinue
        if ($item -and $item.LinkType) {
            $target = $item.Target
            if (-not $target) { throw "Cannot resolve link: $next" }
            if (-not [IO.Path]::IsPathRooted($target)) { $target = Join-Path (Split-Path -Parent $next) $target }
            $current = Resolve-UwpPhysicalPath $target ($Depth + 1)
        } else {
            $current = $next
        }
    }
    return $current
}

function Get-UwpCargoLibraryPath([string]$LibraryPath) {
    $paths = $LibraryPath.Split(';') | ForEach-Object {
        if ($_ -match '(?i)[\\/]lib[\\/]x64[\\/]store[\\/]?$') { $_ -replace '(?i)[\\/]store[\\/]?$', '' }
        else { $_ }
    }
    return ($paths -join ';')
}

function Get-UwpHostBuildDir([string]$Root, [string]$Version) {
    return Resolve-UwpPhysicalPath $Root
}

function Get-UwpHostOutputDir([string]$Root, [string]$Version) {
    $output = Resolve-UwpPhysicalPath (Join-Path $Root 'out/uwp-host')
    foreach ($part in @('Debug', 'Release', 'Debug/AppX', 'Release/AppX')) {
        $path = Join-Path $output $part
        if ((Resolve-UwpPhysicalPath $path) -ne $path) { throw "AppX output subdirectory must not be a junction: $path" }
    }
    return $output
}

# Upstream version from Cargo.toml (Major.Minor.Patch).
function Get-UwpBaseVersion([string]$Root) {
    $cargo = Get-Content -LiteralPath (Join-Path $Root 'Cargo.toml') -Raw
    if ($cargo -notmatch '(?ms)^\[package\][^\[]*?^version\s*=\s*"(\d+\.\d+\.\d+)') {
        throw 'Cargo.toml has no package version.'
    }
    return $Matches[1]
}

# Tracked UWP build number in uwp/build_number.txt (0..65535).
function Get-UwpBuildNumber([string]$Root) {
    $path = Join-Path $Root 'uwp/build_number.txt'
    if (-not (Test-Path -LiteralPath $path)) { return 0 }
    $raw = (Get-Content -LiteralPath $path -Raw).Trim()
    if ($raw -notmatch '^\d+$') { throw "Invalid UWP build number in ${path}: '$raw'" }
    $value = [int]$raw
    if ($value -lt 0 -or $value -gt 65535) { throw "UWP build number out of range (0..65535) in ${path}: $value" }
    return $value
}

function Set-UwpBuildNumber([string]$Root, [int]$BuildNumber) {
    if ($BuildNumber -lt 0 -or $BuildNumber -gt 65535) {
        throw "UWP build number must be between 0 and 65535 (got $BuildNumber)"
    }
    $path = Join-Path $Root 'uwp/build_number.txt'
    $dir = Split-Path -Parent $path
    if (-not (Test-Path -LiteralPath $dir)) { New-Item -ItemType Directory -Path $dir -Force | Out-Null }
    [IO.File]::WriteAllText($path, "$BuildNumber`n", [Text.UTF8Encoding]::new($false))
}

# Four-part package version without mutating uwp/build_number.txt (safe for VS F5 and CI).
function Get-UwpPackageVersion([string]$Root) {
    $base = Get-UwpBaseVersion $Root
    $build = Get-UwpBuildNumber $Root
    return "$base.$build"
}

# Increments uwp/build_number.txt and returns the new four-part package version.
function New-UwpPackageVersion([string]$Root, [string]$Output = '') {
    $base = Get-UwpBaseVersion $Root
    $next = (Get-UwpBuildNumber $Root) + 1
    if ($next -gt 65535) { throw 'The UWP build number exceeded 65535.' }
    Set-UwpBuildNumber $Root $next
    return "$base.$next"
}

function Find-UwpPackage([string]$Output, [ValidateSet('Debug', 'Release')][string]$Configuration = 'Release') {
    $pkgRoot = Join-Path $Output 'AppPackages'
    if (-not (Test-Path -LiteralPath $pkgRoot)) { return $null }
    $isDebug = $Configuration -eq 'Debug'
    $msix = Get-ChildItem -LiteralPath $pkgRoot -Filter '*.msix' -Recurse -File -ErrorAction SilentlyContinue |
        Where-Object { ($_.Name -like '*_Debug.msix') -eq $isDebug } |
        Sort-Object LastWriteTimeUtc -Descending | Select-Object -First 1
    if (-not $msix) { return $null }
    $pkgDir = $msix.DirectoryName
    $version = if ($msix.Name -match '_(\d+\.\d+\.\d+\.\d+)_') { $Matches[1] } else { '0.0.0.0' }
    return [pscustomobject]@{
        Dir          = $pkgDir
        Msix         = $msix
        Version      = $version
        Dependencies = @(Get-ChildItem -LiteralPath (Join-Path $pkgDir 'Dependencies/x64') -Filter '*.appx' -File -ErrorAction SilentlyContinue)
        Certificate  = Get-ChildItem -LiteralPath $pkgDir -Filter '*.cer' -File -ErrorAction SilentlyContinue | Select-Object -First 1
        Symbols      = Get-ChildItem -LiteralPath $pkgDir -Filter '*.appxsym' -File -ErrorAction SilentlyContinue | Select-Object -First 1
    }
}

function Remove-OldUwpArtifacts([string]$Path, [string]$Pattern, [string]$Current, [int]$Keep = 2) {
    if (-not (Test-Path -LiteralPath $Path)) { return }
    $items = @(Get-ChildItem -LiteralPath $Path | ForEach-Object {
        if ($_.Name -match $Pattern) { [pscustomobject]@{ Item = $_; Version = [version]$Matches[1] } }
    })
    $others = @($items.Version | Where-Object { $_ -ne [version]$Current } | Sort-Object -Descending -Unique)
    $kept = @([version]$Current) + @($others | Select-Object -First ($Keep - 1))
    foreach ($entry in $items) {
        if ($kept -contains $entry.Version) { continue }
        try {
            Remove-Item -LiteralPath $entry.Item.FullName -Recurse -Force -ErrorAction Stop
            Write-Host "Removed old artifact: $($entry.Item.FullName)" -ForegroundColor DarkGray
        } catch {
            Write-Warning "Could not remove $($entry.Item.FullName): $($_.Exception.Message)"
        }
    }
}

# Keeps the newest packages of one configuration and deletes the older ones.
function Remove-OldUwpPackages([string]$PackageDir, [string]$Configuration, [int]$Keep = 3) {
    $suffix = if ($Configuration -eq 'Debug') { '_Debug' } else { '' }
    $old = @(Get-ChildItem -LiteralPath $PackageDir -Directory |
        Where-Object { $_.Name -match "^gopher64-uwp_\d+\.\d+\.\d+\.\d+_x64${suffix}_Test$" -and -not $_.LinkType } |
        Sort-Object LastWriteTimeUtc -Descending | Select-Object -Skip $Keep)
    foreach ($package in $old) {
        try { Remove-Item -LiteralPath $package.FullName -Recurse -Force -ErrorAction Stop }
        catch { Write-Warning "Could not delete old package $($package.Name): $($_.Exception.Message)" }
    }
    if ($old.Count) { Write-Host "Old $Configuration packages cleaned up: $($old.Count) (keeping $Keep)." }
}

# Each import audit extracts the packaged modules into its own GUID directory.
function Remove-OldUwpAudits([string]$AuditDir, [int]$Keep = 3) {
    $old = @(Get-ChildItem -LiteralPath $AuditDir -Directory -ErrorAction SilentlyContinue |
        Where-Object { $_.Name -match '^[0-9a-f]{32}$' -and -not $_.LinkType } |
        Sort-Object LastWriteTimeUtc -Descending | Select-Object -Skip $Keep)
    foreach ($audit in $old) {
        try { Remove-Item -LiteralPath $audit.FullName -Recurse -Force -ErrorAction Stop }
        catch { Write-Warning "Could not delete old audit $($audit.Name): $($_.Exception.Message)" }
    }
}

function Assert-UwpRuntimeFiles($Zip) {
    foreach ($name in @('gopher64-uwp.exe', 'SDL3.dll', 'SDL3_ttf.dll', 'vulkan_dzn.dll', 'dxil.dll')) {
        if (-not $Zip.GetEntry($name)) { throw "Package is missing $name" }
    }
}

function Get-UwpDozenDir([string]$Root, [string]$BuildDir, [string]$Explicit) {
    if ($Explicit) { return $Explicit }
    $preferred = Join-Path (Split-Path -Parent $BuildDir) 'uwp-dozen'
    if (Test-Path -LiteralPath $preferred -PathType Container) {
        $files = @(@('vulkan_dzn.dll', 'dxil.dll') | Where-Object { -not (Test-Path -LiteralPath (Join-Path $preferred $_) -PathType Leaf) })
        if ($files.Count -eq 0) { return $preferred }
        Write-Warning "Local Dozen pair is incomplete: $($files -join ', '). Trying the legacy source."
    }
    $legacy = Join-Path $Root '../scummvm-uwp/extern/retroarch/pkg/msvc-uwp/RetroArch-msvcUWP/MESA/x64'
    if (Test-Path -LiteralPath $legacy -PathType Container) {
        foreach ($name in @('vulkan_dzn.dll', 'dxil.dll')) {
            if (-not (Test-Path -LiteralPath (Join-Path $legacy $name) -PathType Leaf)) {
                throw "Legacy Dozen directory is missing $name."
            }
        }
        return $legacy
    }
    return ''
}

function Get-UwpVisualStudio {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (-not (Test-Path $vswhere)) { throw 'vswhere.exe not found; install Visual Studio with the UWP C++ tools.' }
    $cmakeHelp = (& cmake --help) -join "`n"
    foreach ($candidate in @(
        @{ Generator = 'Visual Studio 18 2026'; Version = '2026'; Range = '[18.0,19.0)' },
        @{ Generator = 'Visual Studio 17 2022'; Version = '2022'; Range = '[17.0,18.0)' }
    )) {
        if ($cmakeHelp -notmatch [regex]::Escape($candidate.Generator)) { continue }
        # Prefer installs with the explicit UWP C++ component group, then fall back to any
        # VS instance with x64 VC tools (e.g. GitHub Actions windows-2025 runners).
        $install = foreach ($req in @(
            @('Microsoft.VisualStudio.Component.VC.Tools.x86.x64', 'Microsoft.VisualStudio.ComponentGroup.UWP.VC'),
            @('Microsoft.VisualStudio.Component.VC.Tools.x86.x64', 'Microsoft.VisualStudio.ComponentGroup.UWP.VC.BuildTools'),
            @('Microsoft.VisualStudio.Component.VC.Tools.x86.x64', 'Microsoft.VisualStudio.Workload.Universal'),
            @('Microsoft.VisualStudio.Component.VC.Tools.x86.x64')
        )) {
            & $vswhere -products * -version $candidate.Range `
                -requires @req `
                -property installationPath
        }
        $install = $install | Select-Object -First 1
        if ($install) {
            return [pscustomobject]@{ Generator = $candidate.Generator; Version = $candidate.Version; Install = $install }
        }
    }
    throw 'No supported Visual Studio install with the UWP C++ tools and CMake generator was found.'
}

function Read-UwpLog([string]$Path) {
    if (-not (Test-Path -LiteralPath $Path)) { return }
    $stream = [IO.File]::Open($Path, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::ReadWrite)
    $reader = [IO.StreamReader]::new($stream)
    try { while ($null -ne ($line = $reader.ReadLine())) { $line } }
    finally { $reader.Dispose() }
}

function Get-UwpPackage([string]$Path) {
    $item = Get-Item -LiteralPath $Path
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $zip = [IO.Compression.ZipFile]::OpenRead($item.FullName)
    try {
        foreach ($name in 'AppxManifest.xml', 'gopher64-uwp.exe', 'SDL3.dll', 'SDL3_ttf.dll') {
            if (-not $zip.GetEntry($name)) { throw "Package missing $name" }
        }
        $reader = [IO.StreamReader]::new($zip.GetEntry('AppxManifest.xml').Open())
        try { [xml]$manifest = $reader.ReadToEnd() } finally { $reader.Dispose() }
        if ($manifest.Package.Identity.Name -ne 'Gopher64.UWP' -or $manifest.Package.Identity.ProcessorArchitecture -ne 'x64') {
            throw 'Package is not the Gopher64 x64 UWP app.'
        }
        $dependencyDir = Join-Path $item.DirectoryName 'Dependencies/x64'
        $dependencies = @(Get-ChildItem -LiteralPath $dependencyDir -Filter 'Microsoft.VCLibs*.appx' -File -ErrorAction SilentlyContinue)
        if ($dependencies.Count -eq 0) { throw "No x64 VCLibs dependency in $dependencyDir" }
        return [pscustomobject]@{ File = $item; Version = $manifest.Package.Identity.Version; Dependencies = $dependencies }
    } finally { $zip.Dispose() }
}
