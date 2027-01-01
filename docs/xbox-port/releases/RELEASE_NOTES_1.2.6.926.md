# Gopher64 UWP 1.2.6.926 (x64)

Maintenance release of the **Gopher64** Nintendo 64 emulator port for **Xbox Series X|S (Dev Mode)** and **Windows 10/11 (UWP)**, based on upstream [gopher64](https://github.com/gopher64/gopher64) `1.2.6`.

> **Independent Xbox/UWP fork:** This port is not affiliated with upstream Gopher64. Please report Xbox/UWP issues on [marcelofrau/gopher64](https://github.com/marcelofrau/gopher64/issues) — do not report port issues upstream.

## What's New

- **`gopher64:` protocol activation:** Launchers can request ROM startup with `gopher64:?cmd=<command line>&launchOnExit=<frontend URI>`, including a warm-activation state path and LaunchPass/RetroPass-style `forceExit` support. See [the URI protocol contract](../URI_PROTOCOL.md) for percent-encoding, accepted command forms, return behavior and limitations.
- **Unified UWP test runner with LLVM coverage:** `scripts/uwp/run-tests.ps1` now runs the C/C++ port unit suites, PowerShell tests, and optional coverage reporting from one command.
- **Expanded automated coverage:** New tests cover dynarec scheduling/TLB helpers, local netplay signaling and lobby behavior, pause-menu RetroAchievements, probe helpers, and the software raster path.
- **CI validation strengthened:** GitHub Actions now checks submodules, runs the UWP C/C++ and PowerShell suites with coverage, runs Rust library tests in Release mode, and accepts the expected VS 18 STL version difference with matching Clang tooling.
- **Streamlined local operations:** Added `scripts/uwp/deploy-xbox.ps1`, `scripts/uwp/run.ps1`, and `scripts/uwp/xbox.ps1` for build/package installation, launching on PC, and Device Portal status/log/process control on Xbox Dev Mode.
- **Safer development configuration:** `scripts/uwp/xbox.env.example` documents the supported Xbox/probe variables with blank placeholders, while credentials and console-specific values remain local and ignored by Git.
- **Probe workflow improved:** `scripts/uwp/probe.ps1` can now use Xbox configuration from `.env` or the environment, and probe helper parsing is covered by unit tests.

## Installation

Download **`gopher64-uwp_1.2.6.926_x64.zip`** below and follow `INSTALL.md` inside the archive.

### Xbox Series X|S (Dev Mode)

1. Open the Xbox Device Portal at `https://<xbox-ip>:11443` with Remote Access enabled in Dev Home.
2. Add `gopher64-uwp_1.2.6.926_x64.msix` under **My games & apps** -> **Add**.
3. Add `Dependencies\x64\Microsoft.VCLibs.x64.14.00.appx`, then select **Start**.
4. **Required:** In Dev Home, set the Gopher64 app type to **Game** from **View** -> **View details**. App mode severely limits RAM and GPU resources.
5. Launch Gopher64 and use the first-run guide to choose a ROM folder.

### Windows 10/11 (PC)

1. Enable **Developer Mode** in Windows settings.
2. Extract `gopher64-uwp_1.2.6.926_x64.zip`.
3. Run `Install.ps1` to install the signing certificate, Microsoft VCLibs, and the app.
4. Launch **Gopher64** from the Start menu.

## Compatibility Notes

- URI parser and host tests pass, but the exact encoded activation URI from each external frontend still requires end-to-end Xbox validation.
- Netplay requires every player to use the exact same Gopher64 UWP release and ROM file.
- The redesigned netplay UI and several multi-device scenarios remain unverified end-to-end on Xbox hardware; see the limitations inherited from the `1.2.6.925` release.
- The Device Portal automation scripts are developer tools for Xbox Dev Mode and are not invoked by the packaged application.

## Package Contents

- `gopher64-uwp_1.2.6.926_x64.msix` and signing `.cer`
- `Dependencies\x64\Microsoft.VCLibs.x64.14.00.appx`
- `Install.ps1`, `Add-AppDevPackage.ps1`, and `INSTALL.md`
- `LICENSE` and `THIRD_PARTY_LICENSES.md`
- `gopher64-uwp_1.2.6.926_x64_symbols.zip` for optional crash analysis
