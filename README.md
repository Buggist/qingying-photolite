# PhotoLite · 轻影

A lightweight, open-source image viewer for Windows, written in C++ with Win32 + Direct2D —
a drop-in replacement for the old Windows Photo Viewer that you can actually extend.

**[中文说明](README.zh-CN.md)** · [Development notes (Chinese, 80 KB)](HANDOFF.md) · MIT licensed · by Zihe Liu ([@buggist](https://github.com/buggist))

![PhotoLite window](docs/screenshot-window.png)

## Why another viewer?

Windows 10/11 ship with the "Photos" app, and the old Windows Photo Viewer is closed source.
PhotoLite aims at the same feel — instant open, instant zoom, no bloat — while staying small,
dependency-free and hackable:

| | PhotoLite 0.6 | PhotoViewer.dll (Win7/8.1) | Windows Photos |
|---|---|---|---|
| Size on disk | **1 file, 638 KB** | 1.73 MB + rundll32 host | hundreds of MB (AppX) |
| Runtime dependencies | none (statically linked) | system | .NET / UWP stack |
| Source available | **yes (MIT)** | no | no |
| Animated GIF / WebP | yes | GIF only | yes |
| Writes registry on its own | never | never | a lot |

## Features

- **Fast**: Direct2D GPU rendering, pre-built mip pyramid, no "blurry then sharp" transition.
  First frame for a 6000×4000 JPEG is ~230 ms on a 5-year-old desktop (about 100 ms of that is
  D3D device creation).
- **Zoom**: 1 %–3200 %, mouse-centered wheel zoom, fit-to-window / 1:1 / double-click toggle.
  Shrinking never goes below "fit to window" — same as the original viewer.
- **Browsing**: opens the whole folder, natural sort (`img2` before `img10`), arrow keys / PgUp / PgDn,
  Home / End.
- **Orientation**: `R` / `Shift+R` rotate, EXIF orientation applied on load, rotation honored by
  save / save-as / copy.
- **Slideshow** (`F5`, 4 s per image), **fullscreen** (`F11`), **rename** (`F2`),
  **delete** to the recycle bin (`Delete`), all with the old viewer's look.
- **Drag & drop** images or folders onto the window (the original viewer had no such thing).
- **Animated GIF and animated WebP** play in-place, with per-frame delays and correct
  sub-rectangle / disposal / blending composition.
- **Save / Save as / Paste**: re-encodes only when it has to; EXIF orientation is written into the
  pixels when saving a rotated image. Copying gives you the image as displayed.
- **External edit sync**: while an image is on screen PhotoLite holds no handle to it, so Paint (or
  any editor) can save over it; the viewer notices the change and reloads the picture automatically —
  both for in-place writes and temp-file-then-rename replacements, animated images included.
- **High DPI**: layout, fonts and dialogs verified at 96/120/144/192 DPI and on real 125 %/150 %
  displays, including switching DPI at runtime.
- **Anti-aliasing** modes (auto / smooth / off), Chinese UI matching the old viewer's wording.

| Supported for viewing | Notes |
|---|---|
| JPEG, PNG, BMP, ICO, TIFF | |
| GIF | animated, full composition |
| WebP | static + animated, **decoder is built in** (see below) |
| HEIC / AVIF | only if the system has a working WIC codec for it — Windows usually does not |

Saving supports the formats WIC can encode (JPEG/PNG/BMP/TIFF/GIF). Animated images can be
saved as a still image only.

## Why is WebP bundled?

Windows registers a WebP decoder in WIC, but on many machines `MSWebp.dll` is a 35 KB stub:
every `.webp` fails with `0x88982F8B` unless you install Microsoft's "Webp Image Extensions"
AppX. So PhotoLite links a decode-only build of [libwebp 1.4.0](third_party/libwebp/VENDORED.md)
statically. That cost **+225 KB** (from 419 KB to 636 KB) and no extra files.

## Build

Requirements: **MinGW-w64 g++ (13.x)**. No MSVC, no CMake, no SDK.

```bat
set MINGW=C:\path\to\mingw64\bin      :: optional, defaults to PATH / C:\Programming\mingw64
build.bat
```

Output: `bin\PhotoLite.exe` — one statically linked file.

`build.bat` also builds the vendored libwebp on first run (`tools\build-libwebp.bat`).

## Tests

Everything that can be checked without a human is checked automatically. Each suite is a
PowerShell script that runs the app in a headless/offscreen mode and asserts on real pixels:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File tools\test-gif.ps1         # 27 checks
powershell -NoProfile -ExecutionPolicy Bypass -File tools\test-webp.ps1        # 23 checks
powershell -NoProfile -ExecutionPolicy Bypass -File tools\test-slideshow.ps1   # 10 checks
powershell -NoProfile -ExecutionPolicy Bypass -File tools\test-save.ps1        #  6 checks
powershell -NoProfile -ExecutionPolicy Bypass -File tools\test-reload.ps1      #  5 checks
```

`--selftest`, `--bench`, `--uitest` and `--test-gif` are the built-in headless entry points;
the reports are plain text (`result=ok` / `check=FAIL …`) so CI can grep them.

## Explorer thumbnails (optional, separate component)

Windows Explorer cannot show WebP thumbnails without a decoder, so the repository contains a
**separate** shell extension in [`thumb/`](thumb/README.md): a small `WebpThumb.dll` implementing
`IThumbnailProvider`, plus an install/uninstall script. It is *not* part of `PhotoLite.exe` and
PhotoLite never loads it. Installing it requires administrator rights because the shell only
honors machine-wide registration for this extension point (measured — see `thumb/README.md`).

## Known limitations

- **x64 only**.
- **Chinese UI only** for now (no i18n layer yet).
- No built-in HEIC / AVIF decoder: both need a large AV1/HEVC decoder. Measured cost for AVIF:
  +2.3 MB and a much heavier build chain, so it is not included.
- Multi-page TIFF: first page only. No WMF/EMF.
- No file association by default (portable by design); `tools\set-default-apps.ps1` can help you
  register it, and Windows only lets *you* (not a program) change default apps.
- EXIF orientations 5/7 (with mirroring) are treated as pure rotation.
- The binary is **not code-signed** — SmartScreen will warn on first run. Building it yourself
  from source avoids that.
- Some HIPS/AV products (e.g. Huorong on the development machine) block delete/rename of a
  freshly built exe in the project folder; see "Troubleshooting" in the Chinese README.

## License and trademark

MIT — see [LICENSE](LICENSE). Bundled libwebp is BSD-3-Clause; see
[third_party/libwebp/COPYING](third_party/libwebp/COPYING) and
[THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md).

The MIT license covers **code only**. The project name (轻影 / PhotoLite) and the application
icon are **not** granted with it — forks are welcome, just give yours a different name and icon.
Details: [TRADEMARK.md](TRADEMARK.md).

Contributions are welcome — please read [CONTRIBUTING.md](CONTRIBUTING.md).
Commits should carry a `Signed-off-by` line (DCO, no CLA required).
