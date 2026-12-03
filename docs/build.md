# Build and validation

The [README](../README.md#build) lists the prerequisites and everyday commands.
CMake configures the five application targets and builds their dependencies
from source; the Python help tools use only the standard library.

## Toolchain

`dd.psd1` declares the minimum Visual Studio, CMake and Python versions the
README lists, and Visual Studio's ATL component,
`Microsoft.VisualStudio.Component.VC.ATL`; `doctor`, builds and `toolchain`
check them. Inspect the plan before installing anything, and run the
installation yourself in an elevated PowerShell:

```powershell
.\dd.ps1 doctor --json
.\dd.ps1 toolchain --dry-run
.\dd.ps1 toolchain --yes
```

For the full collection, add ATL in the Visual Studio Installer and run
`winget install --id Python.Python.3.13 --exact`, then open a new terminal. A
direct CMake build checks for ATL and Python itself.

### SDK-only ImageWalker 1.0

The standalone 1.0 build needs MSVC, the Windows SDK and libfiles - not ATL,
WTL, libdesktop or Hunspell. From a Visual Studio Developer PowerShell in the
repository root:

```powershell
cmake --preset x64-release -B build\iw10-sdk -DIW_BUILD_10_ONLY=ON "-DIW_OUTPUT_DIR=$PWD\out\iw10-sdk\x64"
cmake --build build\iw10-sdk --target imagewalker10
ctest --test-dir build\iw10-sdk -R '^imagewalker10(-sdk-boundary)?$' --output-on-failure --no-tests=error
```

In the x64-to-x86 developer environment, use `x86-release` and separate build
and output directories. Both configurations embed Help.

## Commands

```powershell
.\dd.ps1 build debug --app iw30
.\dd.ps1 run iw23 '--' 'C:\Photos with spaces'
.\dd.ps1 run iw30 -- /test
.\dd.ps1 test --app iw30
.\dd.ps1 test --label imagewalker-imaging
.\dd.ps1 check-help --yes
.\dd.ps1 ide --yes
```

Builds write `exe\imagewalker<ver>.exe`, and `exe\imagewalker<ver>d.exe` for
Debug. `run` builds the target's Release executable - `iw30` when none is named
- and waits for it to exit, with no time limit unless `--timeout` is given;
arguments after `--` are passed on, and paths with spaces must be quoted. F5 in
VS Code builds and runs under the debugger.

The project commands `check-help` and `test-app` take `--dry-run` and `--json`
and need `--yes` to run; `test-app --app ID` runs `test --app ID`.

The Ninja presets `x64-debug`, `x64-release` and `x86-release` have matching
CTest presets. Configure and build `x86-release` in the **x64_x86 Cross Tools
Command Prompt for VS 2026**; its binaries go to `exe\x86\`, leaving the default
x64 binaries in place. The `vs` preset makes a Visual Studio solution in
`build/vs`, whose `vs-debug` and `vs-release` build and CTest presets select
Debug and RelWithDebInfo. `ide` generates that solution, and `--yes` opens it.

The applications are portable; [deployment.md](deployment.md#how-installs-update)
says what a copy needs beside them.

### Timed screenshots

Each edition can open a folder or photo, wait ten seconds, save its own window
as a PNG and exit:

```powershell
& .\exe\imagewalker23.exe --screenshot 'C:\Screenshots\imagewalker-2.3.png' 'C:\Sample Photos'
```

The folder or photo is optional. Give the screenshot a `.png` name in an
existing directory: the application overwrites no file and exits nonzero if it
cannot save. Keep the window unminimized, and use a writable copy of the
executable for separate screenshot preferences.

### ImageWalker 3.0 agent sessions

`imagewalker30.exe -mcp` serves an MCP **stdio** session through libdesktop's
agent host ([agent.md](https://github.com/ZacWalk/libdesktop/blob/main/docs/agent.md)),
as Diffractor's `-mcp` does: the client drives ImageWalker's own window over
stdin and stdout, and closing stdin ends the session. There is no network
listener. The window is drawn out of sight unless `-mcp-ui:visible` puts it on
the desktop, and a session reads and browses until its client grants more with
`-mcp-allow:write,capture,launch`:

| Tier | Allows |
|---|---|
| (none) | Reading the window, browsing folders, selecting, views, playing, menus, dialogs cancelled, task panels set |
| `write` | Changing files or the clipboard: copy, cut, paste, rename, delete, transfers, Undo, running and saving tasks, a dialog's buttons other than Cancel; and a user's input, `ui_act` and `ui_input` |
| `capture` | `screenshot` |
| `launch` | Open with, Show in file browser and the user guide, which open other programs |

Exit and the window's own Close are not run for a session; the user watching a
visible one may still close it. An unknown tier is not guessed at: `status`
reports it. A session starts from the user's settings and changes none of them:
what it changes lasts until it ends, as libdesktop keeps a session's settings.
`-profile:<folder>` starts it instead from the settings in a folder of its own,
where a window opened outside a session keeps its settings. A folder or photo
on the command line is opened first. As a server entry in an MCP client:

```json
{
  "type": "stdio",
  "command": "C:\\ImageWalker\\imagewalker30.exe",
  "args": ["-mcp", "-mcp-allow:capture", "-profile:C:\\Temp\\iw30-agent", "C:\\Test Photos"]
}
```

The session has libdesktop's tools
([agent.md](https://github.com/ZacWalk/libdesktop/blob/main/docs/agent.md#the-tools))
and ImageWalker's own: `navigate` (a folder, or a file's folder with the file
shown), `select` (items by file name, `open` opening the first as a double click
does), `task_state` and `task_set` (a task's panel, by its labels).

- `ui_state` says the folder, view, items and selection, what the selection
  shows as, the player's position, the status and the task.
- `command_run` runs each command by the name `command_list` gives it, as its
  menu row, button and keys do; `menu` opens the "..." menu, which
  `menu_respond` chooses from by path - `Settings > Folder tree`.
- `ui_controls` lists what the window draws by id:
  `title/crumb/<folder>` and `title/crumb-menu/<folder>` for the breadcrumbs,
  `mode/button/<mode>`, `tree/folder/<folder>`, `canvas/content/<view>` and the
  player's `canvas/button/Play`, `canvas/slider/Position` and
  `canvas/slider/Volume`, `task/<kind>/<label>` for a task's panel, and
  `status/...`.
- A call that opens a dialog or menu is answered with it at once.
- `-tool:<name> name=value ...` calls one tool from the command line and prints
  its answer, as `-tool:help` does.

`tools/test_iw30_mcp.py` drives two sessions end to end - one that may only
read, and one that may write and take pictures - over a fixture it writes in the
temporary folder. CTest runs it as `imagewalker30-mcp`, and libdesktop's own
check of any application's session as `imagewalker30-agent`; by hand:

```powershell
python tools\test_iw30_mcp.py .\exe\imagewalker30d.exe
```

The README's picture of 3.0 is a session's screenshot, taken through
libdesktop's client, `tools/mcp_client.py`, of a folder of photos with the
folder tree hidden and one photo selected:

```powershell
python ..\libdesktop\tools\mcp_client.py --exe .\exe\imagewalker30.exe --size 1280x800 `
  --args "/profile:C:\Temp\iw30-shot" "C:\Sample Photos" --call wait_until_idle `
  --call command_run command=folder_tree --call select names=photo.jpg `
  --call screenshot path=docs\screenshots\imagewalker-3.0.png
```

## Linux

ImageWalker 3.0 also builds and runs on Linux x64 with GCC 13 or later. The
preserved releases are Win32 applications, so Linux configures neither them nor
the ATL check, the help compiler or the Windows-only tests. dd does not yet
build GUI targets on Linux; use CMake's presets directly:

```bash
cmake --preset linux-debug
cmake --build --preset linux-debug
ctest --preset linux-debug
```

`linux-release` builds CMake's Release, at `-O3`; Debug adds libstdc++'s
`_GLIBCXX_ASSERTIONS`. Each preset builds in `build/<preset>` and writes
`imagewalker30d` or `imagewalker30` to that tree's `exe/`, which keeps its
settings and logs beside it, as on Windows, with the Linux tools file
`src30/Res/imagewalker30-tools-linux.json` copied there as
`imagewalker30-tools.json`. Switches start with `-` or `--` (`--test`,
`--test-no-clipboard`, `-mcp`, `--screenshot`); a leading `/` is a path. Without
a display, run CTest, the self-test and the agent-session test with
`SDL_VIDEODRIVER=offscreen` and `SDL_AUDIODRIVER=dummy`:

```bash
SDL_VIDEODRIVER=offscreen SDL_AUDIODRIVER=dummy ctest --preset linux-debug
build/linux-debug/exe/imagewalker30d --test
python3 tools/test_iw30_mcp.py build/linux-debug/exe/imagewalker30d
```

CTest runs the shared imaging, header and boundary checks, the icon check, the
self-test and the agent-session tests. The self-test skips, and names, the
checks that need what Linux does not give it;
[known-issues.md](known-issues.md#imagewalker-30-on-linux) lists those
features.

Besides GCC, CMake 3.28+, Ninja, Git and Python 3, Ubuntu 24.04 needs `make` and
`nasm` for FFmpeg's and libjpeg-turbo's recipes, and the packages libdesktop's
Linux backend builds with
([platform.md](https://github.com/ZacWalk/libdesktop/blob/main/docs/platform.md#using-it)):
`libcurl4-openssl-dev`, `libjpeg-turbo8-dev`, `libmtp-dev`, `libpango1.0-dev`,
`libfontconfig-dev` and `libfreetype-dev`, with the X11, Wayland, ALSA,
PulseAudio or PipeWire development packages SDL3 builds its video and audio
backends from.

## Releases

[deployment.md](deployment.md) describes packaging, signing and publishing
ImageWalker 3.0 and the Legacy Collection, updating imagewalker.com, how installs
update, and the Windows versions to advertise.

## Compilation

The three 2.x WTL applications compile as C++20 with `/permissive`, `/W4` and
`/EHsc` through the `iw_flags` interface target. Only these targets disable C++
module scanning: they use headers, and MSVC's standard-library modules do not
compile with `/permissive`. ImageWalker 1.0 uses `/permissive-`, `/W4` and
`/EHsc` on its own. ImageWalker 3.0 sets the same options, and `/guard:cf`
outside Debug. Every target, dependencies included, links the static CRT.
Release is `RelWithDebInfo` and keeps PDB files for crash reports. See
[warnings.md](warnings.md) and [porting.md](porting.md).

The 2.x and 3.0 applications consume the header-only `iw_imaging` or
`iw_legacy` interface targets; 1.0 links only SDK libraries and libfiles (see
[imaging.md](imaging.md)). libfiles owns codec callbacks and their exception
policy. libdesktop compiles its runtime-dispatched AVX2 code privately;
application headers and targets must not acquire `/arch:AVX2`.

Every application target states its exception unwinding explicitly. Dependency
recipes may replace CMake's cached default flags, but must not remove the
destructor unwinding that worker and file-operation recovery depend on.

## Tests

[CI](../.github/workflows/ci.yml) runs `doctor`, `dd.ps1 test` and
`check-help --yes` on every push and pull request, on GitHub's Windows Server
2025 image with Visual Studio 2026, and keeps the logs and JUnit reports. dd
stops a build after ten minutes, which building all five releases from nothing
exceeds on that runner, so CI first builds both trees with dd's presets and
compiler environment, and `test` finds them current.

Each executable accepts `/test` - ImageWalker 3.0 on Linux `--test` - and
returns its failure count. `dd.ps1 test` builds Debug and Release, runs CTest in
both, then starts each GUI target in each configuration and checks that it
closes cleanly without a crash report. CTest entries have explicit deadlines of
30, 120 or 300 seconds, and each has the `headless` label as well as those
below:

| Test | Other labels | Checks |
|---|---|---|
| `imagewalker10` ... `imagewalker30` | `iw10` ... `iw30` | Each application's `/test` suite, run serially from `exe\` |
| `imagewalker10-sdk-boundary` | `iw10` | 1.0 includes no GUI framework, libdesktop, shared imaging or private codec header, and links only SDK libraries and libfiles' public target |
| `imagewalker-imaging` | `imagewalker-imaging`, `iw20`, `iw22`, `iw23`, `iw30` | The shared imaging suite |
| `imagewalker-headers` | `imagewalker-imaging`, `iw20`, `iw22`, `iw23`, `iw30` | Several translation units that include only the shared headers, in different orders, and share process-wide diagnostic state |
| `imagewalker-boundary` | `imagewalker-imaging`, `iw20`, `iw22`, `iw23`, `iw30` | Source ownership, direct dependencies and public-header isolation; see [imaging.md](imaging.md#ownership) |
| `imagewalker30-icon` | `iw`, `iw30` | Pinwheel overlap, transparent padding and unchanged historical icons |
| `imagewalker30-mcp`, `imagewalker30-agent` | `iw`, `iw30` | The agent session: [end to end](#imagewalker-30-agent-sessions), and libdesktop's check of it |
| `imagewalker-test-windows` | `iw10`, `iw20`, `iw22`, `iw23` | Real popup/modal offscreen policy and hidden fullscreen geometry |
| `dd-contract` | none | The dd manifest and project-command contract |
| `help-compiler` | none | The help compiler's regression tests |

`.\dd.ps1 test --label headless` builds both configurations and runs every CTest
entry - all five applications, shared imaging, native-window, help and driver
checks - without the visible application smoke launches, which only the
unfiltered gate adds. `test --app ID` builds both configurations, runs that
application's CTest label and starts only that application. `--label` and
`--name` select by CTest label and test-name regular expression and start no
GUI; an empty selection fails. `dd-contract` and `help-compiler` have only the
`headless` label, so select that label or their names to include them. Test
presets print passing output too: the suites' own case/check totals, not just
CTest's executable count. After building, rerun without rebuilding with
`ctest --preset x64-debug -L headless -V --no-tests=error`, or `x64-release`;
`ctest --test-dir build\x64-debug -R dd-contract` runs one entry in an existing
build tree.

The preserved releases' `/test` harness installs a policy on its own test thread
only: real native dialogs, navigation popups and nested modal loops stay off the
desktop, have no taskbar/Alt+Tab entries and cannot activate, and creation or
centring cannot briefly show them first. The policy's regression exercises a
real popup and modal dialog. Native fullscreen tests instead keep their windows
unshown at the actual monitor coordinates, keeping every screen, client,
content, maximize and restoration assertion, with hidden-state checks
throughout; none of those workflow cases is filtered out. ImageWalker 3.0's
frame tests use its hidden platform/test frames. Direct `/test` calls to these
GUI executables must redirect both streams and be awaited, for example
`& .\exe\imagewalker23d.exe /test 2>&1 | Out-Host; $LASTEXITCODE`.

`.\exe\imagewalker30d.exe /test-no-clipboard | Out-String`, or
`imagewalker30.exe` for Release, runs the 3.0 suite without its real clipboard
round trip, where the system clipboard is unavailable; `/test` and CTest keep
it.

The 3.0 media suite checks metadata, poster pixels, malformed inputs,
cancellation, playback without Media Foundation and that its DLLs are not
mandatory imports. It decodes a generated AVI and WAV with no visible window,
and checks pause, seek, a scrub and the exact seek that ends it, stop, opening
at a start time, the resume rule, subtitle text, the subtitle files beside a
video - which are its, which show by themselves and each format's lines - and
playback in Browse without leaving the item list, with the playback options:
the volumes, Autoplay, and what follows a clip that ends. libdesktop's ui suite
checks the player's controls - the scrubber's arithmetic, keys and drag, its
preview pictures, the streams menu. The WAV plays through the default audio
endpoint; without one, the suite checks that the player reports the error and
skips actual output.

The native 2.x print tests need the local **Microsoft Print to PDF** printer,
with Microsoft's PDF driver and the `PORTPROMPT:` port. They never fall back to
the default or a physical printer, and report a missing or unsafe printer as a
test-environment failure.

## Help

Python 3.9+ builds `exe\ImageWalker.chm` from `Help\` with `tools/chmbuild.py`;
HTML Help Workshop is not used.

The four historical editions' resource scripts embed the built file as the
`IMAGEWALKER_HELP` RCDATA resource. The top-level `CMakeLists.txt` puts `exe\`
on the resource compiler's include path, defines `IW_EMBED_HELP` on each
resource script - per source, because Visual Studio generators pass the
resource compiler the C++ definitions - and recompiles each script when the
help changes. At run time `include/core/help_file.h` writes the resource to the
user's temporary folder as `ImageWalker-<content hash>.chm` and opens that copy,
never a `.chm` beside the executable: HTML Help shows blank pages for one
extracted from a downloaded zip, which carries the mark of the web, and for one
on a network share. Without a built help file the executables carry none, and
say so when help is requested.

ImageWalker 3.0 opens its help in the browser on every system:
`src30/CMakeLists.txt` embeds the pages of `Help\` and their list, and 3.0
writes them to the user's temporary folder as `ImageWalker-help-<content hash>`,
keeping an identical copy, and opens `iw30.html`.

```powershell
.\dd.ps1 check-help --yes
python tools\chmdump.py exe\ImageWalker.chm full
```

`check-help` builds the `iw_check_help` target, which runs, with CMake's Python,
the compiler's regression tests, `tools/checkhelp.py` and a strict build.
`checkhelp.py` verifies context IDs, aliases and topic links; the strict build
rejects missing files, broken local links and invalid help configuration, and
leaves an existing CHM untouched when it does. For an interactive F1 check,
`.\tools\helptest.ps1 -Exe .\exe\imagewalker10d.exe` checks the help window that
application owns, fails with a nonzero exit code, and closes only the
application it started.

## ImageWalker 3.0 icon

`python tools\generate_icon.py` regenerates `src30\Res\ImageWalker.ico`: four
overlapping squares with cyclic pinwheel occlusion, in nine desktop sizes.
`--check` verifies its bytes without writing; `--output tmp\icon-128.png --size 128`
exports another size. Python 3.9+'s standard library and the vendored
`tools\iconlib.py` are enough; no sibling checkout or graphics package is
needed. `python tools\test_icon.py` checks the overlap at small and large sizes
and the hashes of all fifteen historical ICOs. No ArtMate/1.0, 2.0, 2.2 or 2.3
artwork is regenerated or replaced.

## Dependencies

Dependencies are ImageWalker's own CMake recipes, with no Git submodules.
libdesktop's, libfiles' and lib64's pins and libopenmpt's release archive are
recorded in `cmake/dd-dependencies.json`, where `dd dep list` reports them and
`dd dep update NAME --ref REF` moves one; the recipes that build them stay
ImageWalker's (`"method": "application"`).

| Dependency | Pinned in | Used by |
|---|---|---|
| [libdesktop](https://github.com/ZacWalk/libdesktop) | `cmake/dd-dependencies.json` | 2.x and 3.0 |
| [libfiles](https://github.com/ZacWalk/libfiles) | `cmake/dd-dependencies.json` | All five |
| [lib64](https://github.com/ZacWalk/lib64) | `cmake/dd-dependencies.json` | 3.0's Commodore 64 and SID previews, through its host library, which Diffractor shares |
| [libopenmpt](https://lib.openmpt.org/) | Release archive and SHA-256 in `cmake/dd-dependencies.json`, built by `third-party/openmpt.cmake` | 3.0's tracker modules |
| Hunspell | `IW_HUNSPELL_VERSION` and its SHA-256 in `third-party/CMakeLists.txt` | 2.0, 2.2 and 2.3 |
| [FFmpeg](https://ffmpeg.org/) | Commit archive and SHA-256 in `third-party/FFmpeg.cmake` | 3.0 playback and Media Edit |
| WTL 10.01 | Vendored in `include/wtl` | 2.0, 2.2 and 2.3 |

A sibling `..\libfiles`, `..\libdesktop` or `..\lib64` checkout is built instead
of the pin, and configuring says so, unless `-DDD_SIBLINGS=OFF`; CI and the
shipping build use the pins. To build or relink with a modified library, select
its source with `FETCHCONTENT_SOURCE_DIR_LIBFILES`,
`FETCHCONTENT_SOURCE_DIR_LIBDESKTOP` or, for FFmpeg,
`FETCHCONTENT_SOURCE_DIR_IW_FFMPEG_SOURCE`. `third-party/CMakeLists.txt` owns
every recipe, version, patch, archive hash, option and linking adapter except
the codecs', which libfiles builds by its own recipes: libjpeg-turbo, libpng
over zlib-ng, libwebp, giflib and libtiff, with NASM when none is on the path.
libfiles pins their versions and SHA-256 hashes in its
[cmake/dd-dependencies.json](https://github.com/ZacWalk/libfiles/blob/main/cmake/dd-dependencies.json);
ImageWalker builds them as of its pinned commit. `iw::jpeg`, `iw::png`,
`iw::zlib`, `iw::webp`, `iw::gif` and `iw::tiff` name its codec targets. Its
HEIF, JPEG XL and camera raw codecs are not built: ImageWalker decodes those
formats through the installed Windows codecs, and on Linux not at all. WebP
needs no Windows codec. Archives take their extraction time, so changing a pin
rebuilds the objects that depend on it.

ImageWalker 3.0 builds selected FFmpeg decoders and the libraries for local
playback and packet copying. On Windows the recipe uses Git for Windows' Bash
and a checksum-pinned GNU Make archive at build time, neither needed at run
time; start Windows builds in the matching Visual Studio developer environment.
On Linux it runs the system's `sh` and `make` with GCC, building
position-independent code. FFmpeg has no network or file protocols enabled; the
application supplies local input and staged output. The other editions do not
link FFmpeg.

FFmpeg is statically linked under LGPL 2.1 or later;
[deployment.md](deployment.md#licences-and-source) says what a distributed 3.0
binary carries.

libopenmpt is built from its release's sources, as Diffractor builds it, with
none of its tools, tests or optional codecs, and is statically linked under its
BSD-3-Clause licence, which a distributed 3.0 binary carries. lib64 is
MIT-licensed; its C64 ROM images belong to their copyright holders, as its
README says.

## The dd driver

`dd.ps1` and `.dd/` are vendored unmodified from
[ZacWalk/dd](https://github.com/ZacWalk/dd) 0.3.0, commit
`7c7bdda19a6288de52840d56a7bc396418012a25`. Replace the whole runtime through a
reviewed change, checked against that commit and the per-file hashes in
[dd-upstream.json](dd-upstream.json); never fork it for application behaviour.
`dd self-update` refuses a project-pinned driver, and nothing needs installing
globally or adding to a profile.

`dd.psd1` declares the five targets and the project commands `check-help` and
`test-app`, implemented in `tools/dd-project.ps1`. Everything else comes from
dd, whose [commands](https://github.com/ZacWalk/dd/blob/main/docs/cli.md#commands)
and [MCP server](https://github.com/ZacWalk/dd/blob/main/docs/mcp.md) are
documented in its own repository.

`clean` deletes only the preset build trees it can verify, which it records in
the ignored `.dd/state/`, and refuses foreign caches, tracked files and linked
paths. Run `clean --dry-run` first. Never delete all of `build/`, which can hold
trees dd did not create.
