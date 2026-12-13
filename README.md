# ImageWalker

[![Build](https://github.com/ZacWalk/imagewalker/actions/workflows/ci.yml/badge.svg)](https://github.com/ZacWalk/imagewalker/actions/workflows/ci.yml)

ImageWalker is a Windows image browser and viewer by
[Zac Walker](https://rethinkify.com/). This repository builds five of its
releases as standalone 32-bit and 64-bit Windows applications: four preserved
releases, first published between 1998 and 2006, and ImageWalker 3.0, which
also builds for 64-bit Linux and macOS.

ImageWalker 3.0 is the minimal sibling of [Diffractor](https://diffractor.com/):
it views, plays and edits photos and videos as Diffractor does, but shows
folders as they are, without an index. Diffractor is for what an index gives:
search across a whole collection, faces, places, duplicates, import and sync.
[imagewalker.com](https://imagewalker.com/#compare) compares the two.

| Directory | Application | Year | New in this release |
|---|---|---:|---|
| `src10` | [ImageWalker 1.0](docs/features.md#imagewalker-10) | 1998 | Read-only thumbnail browser and viewer |
| `src20` | [ImageWalker 2.0](docs/features.md#imagewalker-20) | 2001 | Descriptions, print preview and slide shows |
| `src22` | [ImageWalker 2.2](docs/features.md#imagewalker-22) | 2003 | Compare and Print modes, Filters and Actions views, six batch tools |
| `src23` | [ImageWalker 2.3](docs/features.md#imagewalker-23) | 2006 | Image tagging, EXIF auto-rotation and the Resize Images wizard |
| `src30` | [ImageWalker 3.0](docs/features.md#imagewalker-30) | 2026 | Video and audio playback, reviewed file workflows and an agent session |

The table describes each release as first published;
[known-issues.md](docs/known-issues.md) lists what the rebuilt editions lack.

Each release keeps its own interface, settings and workflows, over header-only
code shared under `include/iw`. File readers, documents, metadata and codecs
come from [libfiles](https://github.com/ZacWalk/libfiles); platform services and
runtime-dispatched pixel operations from
[libdesktop](https://github.com/ZacWalk/libdesktop); and ImageWalker 3.0's
Commodore 64 from [lib64](https://github.com/ZacWalk/lib64), as Diffractor's
do.

Every application is portable and free: settings sit beside the executable,
each executable carries its own help, and there is no registration, reminder
screen or feature limit. ImageWalker 3.0 comes as a setup and a portable ZIP for
each architecture, and the Legacy Collection of 1.0 to 2.3 as one setup and a
portable ZIP for each architecture, from
[imagewalker.com](https://imagewalker.com/) or
[GitHub Releases](https://github.com/ZacWalk/imagewalker/releases); see
[deployment.md](docs/deployment.md) for releases, installs and Windows
requirements. ImageWalker 3.0 also has an amd64 Debian package on GitHub.
For help or to report a bug, use
[GitHub Issues](https://github.com/ZacWalk/imagewalker/issues).

## Screenshots

Click an image to view it at full size.

### ImageWalker 3.0

[![ImageWalker 3.0 browsing a sample collection, a photograph of Monument Valley previewed beside its properties](docs/screenshots/imagewalker-3.0.png)](docs/screenshots/imagewalker-3.0.png)

### Preserved releases

| ImageWalker 1.0 | ImageWalker 2.0 |
|---|---|
| [![ImageWalker 1.0 showing the sample gallery and image preview](docs/screenshots/imagewalker-1.0.png)](docs/screenshots/imagewalker-1.0.png) | [![ImageWalker 2.0 showing the sample gallery and image preview](docs/screenshots/imagewalker-2.0.png)](docs/screenshots/imagewalker-2.0.png) |

| ImageWalker 2.2 | ImageWalker 2.3 |
|---|---|
| [![ImageWalker 2.2 showing the sample gallery and image preview](docs/screenshots/imagewalker-2.2.png)](docs/screenshots/imagewalker-2.2.png) | [![ImageWalker 2.3 showing the sample gallery in its dark interface](docs/screenshots/imagewalker-2.3.png)](docs/screenshots/imagewalker-2.3.png) |

## Build

Git, Visual Studio 2026 with C++ and ATL, CMake 3.28+, Ninja
and Python 3.9+. `dd.ps1` (Windows PowerShell 5.1 and PowerShell 7+) runs
CMake, and ImageWalker's CMake recipes fetch and build the libraries it links.

```powershell
.\dd.ps1 build                 # Debug and Release
.\dd.ps1 run iw30
.\dd.ps1 test -L headless      # all five releases and shared checks, no visible UI
```

Each application has a CTest label, `iw10`, `iw20`, `iw22`, `iw23` or `iw30`,
which `run` and `test-app` take, and a CMake target, `imagewalker10` to
`imagewalker30`. Executables, and the help file the preserved releases embed,
are written to `exe\`. The headless gate prints each harness's own case/check
counts, even on success. [build.md](docs/build.md) covers toolchain setup,
tests, help and dependencies, and how to
[build 1.0 on its own](docs/build.md#sdk-only-imagewalker-10) with the Windows
SDK and libfiles, without ATL or WTL.

On Linux (GCC 13+) and macOS (Xcode Command Line Tools), build ImageWalker 3.0
with `./dd` or CMake's presets (`linux-release`, `macos-release`;
[build.md](docs/build.md#linux)):

```bash
cmake --preset linux-release && cmake --build --preset linux-release && ctest --preset linux-release   # or macos-release
```

## Documents

### Releases and usage

| Document | Subject |
|---|---|
| [versions.md](docs/versions.md) | About boxes, theme songs and shortcuts that tell the releases apart |
| [features.md](docs/features.md) | What each release offers |
| [workflows-3.0.md](docs/workflows-3.0.md) | ImageWalker 3.0 file workflows |
| [mcp.md](docs/mcp.md) | Registering and driving ImageWalker 3.0 as an MCP server |
| [known-issues.md](docs/known-issues.md) | Limitations and workarounds |

### Development

| Document | Subject |
|---|---|
| [build.md](docs/build.md) | Toolchain, build, tests, help and dependencies |
| [deployment.md](docs/deployment.md) | Packaging, signing, publishing, imagewalker.com and how installs update |
| [layout.md](docs/layout.md) | Where things live and who owns them |
| [imaging.md](docs/imaging.md) | Shared imaging architecture, adapters and validation |
| [app-rules.md](docs/app-rules.md) | Rules for all five applications |
| [architecture-2x.md](docs/architecture-2x.md) | ImageWalker 2.x development guidelines |
| [porting.md](docs/porting.md) | Compiler, resource and Win32 constraints of the WTL releases, and code formatting |
| [reliability.md](docs/reliability.md) | File, image and threading safety requirements |
| [warnings.md](docs/warnings.md) | Compiler warning and clang-tidy policy |

## Licence

[MIT](LICENSE). All five executables include
[libfiles](https://github.com/ZacWalk/libfiles), and all but 1.0
[libdesktop](https://github.com/ZacWalk/libdesktop), both licensed under the
Mozilla Public License 2.0: anyone distributing an executable must tell its
recipients where to get their source code, including any changes made to it.
`tools/iconlib.py` is vendored from libdesktop under the same licence.

libfiles' IPTC reader, in every executable, and its EXIF listing, in all but
1.0, are ported from libiptcdata and libexif and keep their LGPL-2.1-or-later;
[libfiles' licence](https://github.com/ZacWalk/libfiles#licence) lists the
files. Every executable also includes libheif and libde265, libfiles' HEIF
decoder, under the LGPL-3.0-or-later, and ImageWalker 3.0 includes FFmpeg, under
the LGPL-2.1-or-later and configured without GPL components. Anyone
distributing an executable must also let its users relink it with modified
versions of those files and libraries (LGPL-2.1 section 6, LGPL-3.0 section 4):
include the LGPL texts with the GPL-3.0 the LGPL-3.0 incorporates, their
corresponding source, and the application source and build instructions or
relinkable object files, and permit modification for the recipient's own use and
reverse engineering to debug those modifications.

Code others wrote keeps the terms stated in its files: the WTL headers in
`include/wtl`, under the Microsoft Public License
([MS-PL.txt](include/wtl/MS-PL.txt)); the RSA Data Security, Inc. MD5
Message-Digest Algorithm in the `UtilMd5` files of `src20`, `src22` and `src23`;
the Independent JPEG Group's lossless transforms in
`include/iw/legacy/FileJpegTran.h`; and the colour button in
`include/iw/ColorButton.h`. ImageWalker 3.0 embeds the Fluent UI System Icons
font (MIT, from [Microsoft](https://github.com/microsoft/fluentui-system-icons))
in `src30/Res`, and includes [lib64](https://github.com/ZacWalk/lib64) (MIT),
whose Commodore 64 ROM images belong to their copyright holders, and
[libopenmpt](https://lib.openmpt.org/) (BSD-3-Clause).
