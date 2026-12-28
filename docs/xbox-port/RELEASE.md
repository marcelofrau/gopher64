# UWP / Xbox Release Process

This runbook defines how to version, validate, and publish the Gopher64 Xbox / UWP package. The release workflow creates a **draft** GitHub Release on `uwp-v*` tags so the exact packaged ZIP can be validated on an Xbox before publication.

## Version Scheme

The upstream Gopher64 version and the UWP port's build number are tracked separately:

| Value | Example | Meaning |
|---|---|---|
| Upstream version | `1.2.6` | Upstream emulator version from `Cargo.toml` |
| Build number | `924` | Fourth UWP package component, tracked in `uwp/build_number.txt` |
| UWP package version | `1.2.6.924` | Four-part Windows package identity (`Package.appxmanifest`) and release ZIP version |
| Release tag | `uwp-v1.2.6.924` | Git tag (`uwp-v*` prefix avoids triggering upstream's `v*` workflow) |

- Increment or set the build number with `pwsh scripts/uwp/bump-build.ps1` (or `-Set <N>`).
- Local `scripts/uwp/build-host.ps1` increments `uwp/build_number.txt` automatically (and restores it on failure) unless `-NoBump` or `-PackageVersion` is passed, or when running on GitHub Actions.
- Visual Studio F5 (`Gopher64UWP.slnx`) reads `uwp/build_number.txt` without mutating it, keeping the working tree clean so `GIT_DESCRIBE` (used by Netplay compatibility checks) matches PC and CI builds on the same commit.
- GitHub Actions rejects `uwp-v*` tags whose first three components do not match `Cargo.toml`. Every component must fit in `0..65535`.

## Release Sequence

1. Ensure `uwp/build_number.txt` holds the target release build number and commit any release notes at `docs/xbox-port/releases/RELEASE_NOTES_<version>.md`.
2. Build and package locally with a clean tree:
   ```powershell
   pwsh scripts/uwp/build-host.ps1 -Configuration Release -SkipDependencies -NoBump
   pwsh scripts/uwp/package.ps1 -Configuration Release
   ```
3. Install and validate the candidate on Xbox Series Dev Mode (performed by the user — agents never deploy or launch on Xbox).
4. Push the commits and tag `uwp-v<version>` (e.g. `uwp-v1.2.6.924`) to `origin` (`marcelofrau/gopher64`).
5. GitHub Actions (`.github/workflows/uwp.yml`) builds the package, runs `audit-imports.ps1`, bundles the ZIP and debug symbols, and creates a **draft GitHub Release**.
6. Verify the draft ZIP and release notes, then publish the draft release on GitHub. Do not reuse a published tag or package version.

## Signing Identity

The package identity is `Gopher64.UWP` with publisher `CN=CMake Test Cert` (using CMake's deterministic `Windows_TemporaryKey.pfx`), matching our Ymir UWP workflow. Both local and CI builds share the same package family identity so updates preserve `LocalState`.

## External Dependencies in CI

- **SDL3-uwp + SDL_ttf:** `scripts/uwp/build-deps.ps1` uses a local `../SDL3-uwp` sibling if present, or clones the pinned commit of `SternXD/SDL3-uwp` and applies `scripts/uwp/SDL3-pointer-access.patch` in CI.
- **Mesa Dozen (`vulkan_dzn.dll` + `dxil.dll`):** `scripts/uwp/fetch-dozen.ps1` uses local `out/uwp-dozen/` when valid, or downloads the pinned release asset from `marcelofrau/mesa-uwp` and verifies both SHA-256 hashes.
