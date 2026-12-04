# Tela icons (file browser)

These PNGs are rasterised from the [Tela icon theme](https://github.com/vinceliuice/Tela-icon-theme)
by vinceliuice, commit `a1fffc5bfab7`, licensed under **GPL-3.0** (same licence as gopher64).
The shell's in-app file browser uses them; the vcxproj packages them under `shell\browser\`.

| File | Source (`src/` in the Tela repo) |
|------|----------------------------------|
| `folder.png` | `scalable/places/orange-folder.svg` |
| `folder-games.png` | `scalable/places/orange-folder-games.svg` |
| `home.png` | `scalable/places/orange-user-home.svg` |
| `drive.png` | `scalable/devices/drive-harddisk.svg` |
| `drive-usb.png` | `scalable/devices/drive-harddisk-usb.svg` (unused for now) |
| `rom.png` | `scalable/devices/input-gaming.svg` |
| `archive.png` | `scalable/mimetypes/application-x-zip.svg` |
| `computer.png` | `scalable/devices/computer.svg` |
| `go-up.png` | `22/actions/go-up.svg` |

Recolour: the theme's base blue `#5294e2` replaced by Tela's orange variant colour `#ff9800`
(what Tela's `install.sh orange` does), then `resvg -w 128 -h 128` (88 px for `go-up`).
