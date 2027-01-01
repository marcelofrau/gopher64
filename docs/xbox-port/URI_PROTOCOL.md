# Gopher64 UWP URI Protocol

Gopher64 UWP registers the `gopher64:` URI scheme for launcher integration on Windows and Xbox UWP. The scheme can stage a ROM from a cold or warm activation and optionally return to the frontend when emulation closes.

## Canonical URI

```text
gopher64:?cmd=<command line>&launchOnExit=<frontend URI>
```

Both query values must be percent-encoded by the launcher. Do not encode only the final path: encode each complete parameter value, including spaces, quotes, colon and backslashes.

Example suitable for `Launcher.LaunchUriAsync`:

```text
gopher64:?cmd=gopher64.exe%20%22E%3A%5CGames%5CN64%5CMario%20Kart%2064.z64%22&launchOnExit=LaunchPass%3A
```

## Parameters

- `cmd` — required for a ROM launch. It accepts a quoted or unquoted path, optionally prefixed by `gopher64.exe`, `Gopher64-UWP.EXE`, or `gopher64`.
- `launchOnExit` — optional frontend URI opened when the game is closed. Examples include `LaunchPass:`, `retropass:`, or another valid URI scheme.
- `forceExit` — exits Gopher64 UWP immediately. This parameter does not require a value.

The parser accepts these command-line forms:

```text
gopher64.exe "E:\Games\N64\Super Mario 64.z64"
gopher64.exe --fullscreen "E:\Games\N64\GoldenEye 007.z64"
gopher64.exe -e "E:\Games\N64\Banjo-Kazooie.z64"
gopher64.exe --exec=E:\Games\N64\StarFox.z64
"E:\Games\N64\F-Zero X.z64"
E:\Games\N64\Mario.z64
```

Desktop-only flags are ignored while extracting the ROM path. `--` ends option parsing. The resulting file is staged through the UWP host before the normal Gopher64 launch flow.

## Lifecycle

### Cold launch

The package activation arguments are parsed by the UWP host, and the ROM is staged before the emulator starts.

### Warm activation

A later protocol activation updates the warm protocol state and triggers the ROM-staging path. `forceExit` requests immediate termination through the host lifecycle.

### Return to frontend

When `launchOnExit` is present, the pause menu can expose an exit-to-frontend action that launches the stored URI and closes Gopher64. Invalid return URIs are ignored.

## Validation and limitations

- The `cmd` parser rejects embedded NUL/control input and returns no ROM path for an empty or flags-only command.
- `launchOnExit` must contain a valid URI scheme and no whitespace/control characters.
- Parser behavior is covered by `uwp/host/tests/protocol_test.cpp`.
- The package registers the scheme in `uwp/Package.appxmanifest.in`; activation and staging are implemented in `uwp/host/main.cpp`.
- Parser/host tests do not by themselves prove end-to-end Xbox integration with a specific frontend. Validate the exact encoded URI on Xbox after installation.
