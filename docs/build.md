# Build and validation

How ImageWalker's five applications are built and checked: the tools, the commands and presets, how each application
compiles, the tests, the help, the icon and the dependencies. The everyday commands are in
[AGENTS.md](../AGENTS.md#commands) and the [README](../README.md#build), packaging and publishing in
[deployment.md](deployment.md), and the code in [design.md](design.md). What every repository's build shares - the
wrappers, the pins, `dd_c_target`, the checks and the test runner - is in dd's [build.md](../../dd/docs/build.md) and
[testing.md](../../dd/docs/testing.md); this document holds what is ImageWalker's own.

## Toolchain

| Tool | What needs it |
| --- | --- |
| Visual Studio 2026 with `Microsoft.VisualStudio.Component.VC.Tools.x86.x64` | every Windows build; CMake accepts MSVC alone there, building for x86 or x64 |
| CMake 3.28 or later, and Ninja | every preset; `vs` uses the Visual Studio 18 2026 generator instead of Ninja |
| Python 3.9 or later | every configure, which requires it: the help compiler and the Python tests |
| Git | every configure |
| A POSIX shell and GNU Make | FFmpeg on Linux and macOS only; Windows builds native CMake targets with MSVC and NASM |
| GCC on Linux, Clang on macOS | 3.0 off Windows; macOS's deployment target is 14.0 |
| NASM | FFmpeg's native Windows build and the x86 SIMD of libfiles' codecs; fetched at a pin on Windows when absent from the path ([libfiles' design](../../libfiles/docs/design.md)) |
| `clang-format` | `fmt` |
| PowerShell 7 (`pwsh`) | `package` and `publish` |

Linux also needs the development packages libdesktop's platform layer builds against
([libdesktop's platform](../../libdesktop/docs/platform.md)).

`dd.ps1` sets up MSVC itself. In a developer shell, with `VSCMD_VER` set and `cl.exe` found, it uses the environment as
it is. Otherwise it asks `vswhere` for the latest Visual Studio with the C++ tools, runs its `vcvarsall.bat` for the
host's architecture and takes the variables it sets, then stops with "MSVC environment incomplete" unless `cl.exe`,
`link.exe` and `rc.exe` are found. `. .\dd.ps1 env` does only this, in the current shell, so that `cmake` and `ctest`
can be called directly, as CI does.

Windows builds 3.0 and the Legacy Collection in separate trees. Only 3.0 needs libaom: it writes AVIF through
Convert, Photo Edit, and Paste Image when AVIF is selected. The legacy trees retain HEIF support in libfiles but
set `LIBFILES_AVIF_ENCODE=OFF`. That switch needs a libfiles revision that implements it; older pins still
include libaom and print a configure note. A custom Windows configuration with neither edition selector
enabled still builds all five against one libfiles and shares its AVIF encoding setting.

### SDK-only ImageWalker 1.0

With `IW_BUILD_10_ONLY` on, the tree builds 1.0 alone, without libdesktop, lib64, `src2x`, FFmpeg, libopenmpt or 3.0's
Open with table. From a Visual Studio developer PowerShell:

```powershell
cmake --preset x64-release -B build\iw10-sdk -DIW_BUILD_30_ONLY=OFF -DIW_BUILD_10_ONLY=ON "-DIW_OUTPUT_DIR=$PWD\out\iw10-sdk\x64"
cmake --build build\iw10-sdk --target imagewalker10
ctest --test-dir build\iw10-sdk --output-on-failure --no-tests=error
```

That tree has four tests: `imagewalker10`, `imagewalker10-sdk-boundary`, `alloc-sites-10` and `help-compiler`. libfiles
always builds with HEIF, JPEG XL, raw, GIF and TIFF, so the first configure fetches and builds those as well. For x86,
configure `x86-release` the same way from an `x64_x86` developer environment, with build and output folders of its
own; both embed the help. The option is refused off Windows and together with `IW_BUILD_30_ONLY`, and in a Visual
Studio tree made with it the startup project is `imagewalker10`.

## Commands

`.\dd.ps1 help` lists the commands, and [AGENTS.md](../AGENTS.md#commands) says which to use when.

```powershell
.\dd.ps1 debug --target imagewalker30          # one target
.\dd.ps1 test-debug -R imagewalker30-mcp       # one CTest test
.\dd.ps1 test-app iw23                         # one application's label, Debug then Release
.\dd.ps1 run iw23 'C:\Photos with spaces'      # build the Release target, then run it
.\dd.ps1 asan                                  # 3.0 and its tests under AddressSanitizer
.\dd.ps1 check-help
.\dd.ps1 vs
```

- `debug` and `release` build both edition trees, passing what follows to `cmake --build`; explicit application
  targets build only in their own tree. `build` does both configurations, Debug first.
- `test-debug`, `test-release` and `test` (both, Debug first) build both edition trees, then run their matching
  tests; `asan` builds and tests 3.0 on `x64-asan` with `-L iw30`.
- `test-app [id]` runs `-L <id>` in the edition's Debug and Release trees. The id is `iw10`, `iw20`, `iw22`, `iw23`
  or `iw30`; any other first word goes to `ctest`, and the label is `iw30`.
- `run [id] [arguments]` builds the id's Release target and runs `exe\imagewalker<ver>.exe` with the
  arguments; the id defaults to `iw30`. The applications are Windows-subsystem programs, so PowerShell returns as soon
  as one starts, unless an argument is `--screenshot` or starts with `-tool:`: then `run` waits and returns the
  program's exit code.
- `check-help` configures `x64-release` and builds `iw_check_help` ([Help](#help)).
- `package` and `publish` run `tools\package-release.ps1` and `tools\publish-release.ps1` in `pwsh`, with what follows
  ([deployment.md](deployment.md)).
- `vs` opens the folder in Visual Studio without configuring or building. Use the matching CMake preset in the IDE
  to build with Ninja. To generate a solution explicitly, use `cmake --preset vs` for 3.0 or
  `cmake --preset vs-legacy` for the Legacy Collection.
- `clean` and `fmt` are described under [The dd driver](#the-dd-driver).

| Preset | Configuration | Executables in |
| --- | --- | --- |
| `x64-debug`, `x64-debug-legacy` | Debug | `build\x64-debug\exe` |
| `x64-release`, `x64-release-legacy` | RelWithDebInfo: optimised, with the PDBs crash reports need | `exe` |
| `x86-release`, `x86-release-legacy` | RelWithDebInfo for x86; configure and build in an `x64_x86` environment | `exe\x86` |
| `x64-asan` | Debug, with `IW_SANITIZE` and `IW_BUILD_30_ONLY` | `build\x64-asan\exe` |
| `vs`, `vs-legacy` | Debug and RelWithDebInfo, built and tested through `vs-debug` and `vs-release` (or their `-legacy` variants) | `exe` |
| `linux-debug`, `linux-release`, `linux-asan` | GCC; `linux-release` is Release, at `-O3` | `build/<preset>/exe` |
| `macos-debug`, `macos-release`, `macos-asan` | the same, with Clang | `build/<preset>/exe` |

Every test preset prints a failing test's output and fails when it finds no test. All but the sanitizer presets are
verbose, so a passing run prints each suite's totals as well.

Each application's target and executable is `imagewalker<ver>`, with a `d` suffix in Debug; one place in the root
`CMakeLists.txt` sets the name and the output folder of all five. 1.0 and 2.x name their ini and log after the
executable, so a Debug and a Release build in one folder keep their own settings and logs
([design.md](design.md#files-each-application-keeps)). 3.0's tests are a program of their own, `imagewalker30-tests`
(`imagewalker30-testsd` in Debug), written beside the application and never packaged.

### Timed screenshots

Every application takes `--screenshot <new PNG file> [existing folder or image]`: it opens what the second names, and
ten seconds after its window opens it writes the window to the PNG and exits. A capture never replaces a file. 1.0 and
2.x write a `.iw-capture-` temporary file and publish it only under a name nothing holds; 3.0 renames its temporary file
into place, which fails with `DD_EXISTS` when the name is taken. A window of more than 40,000,000 pixels is refused, and
1.0 and 2.x refuse a minimised one. Bad arguments print the usage line and exit with 2, and a run that saves nothing
exits with 1. 1.0 and 2.x capture with `PrintWindow` (`src10/iw_shot.c`, `src2x/iw_screenshot.c`); 3.0 captures through
libdesktop (`src30/app_screenshot.c`), with crash reports and the network off.

In 1.0 a capture does not write back to the application's settings. If it cannot open the requested input,
it exits without saving instead of capturing the remembered folder.

```powershell
.\dd.ps1 run iw23 --screenshot 'C:\Screenshots\imagewalker-2.3.png' 'C:\Sample Photos'
```

### ImageWalker 3.0 agent sessions

3.0 serves libdesktop's agent session: [mcp.md](mcp.md) gives its configuration, tiers, tools and tests, and
[dd's apps](../../dd/docs/apps.md#agent-mode) and [libdesktop's mcp.md](../../libdesktop/docs/mcp.md) the session
itself. CTest runs `tools/test_iw30_mcp.py` as `imagewalker30-mcp`, and libdesktop's `agent_smoke.py` as
`imagewalker30-agent`. To run the first by hand:

```powershell
python tools\test_iw30_mcp.py .\build\x64-debug\exe\imagewalker30d.exe
```

Its second argument is libdesktop's `tools` folder, the sibling `..\libdesktop\tools` by default. It makes an
`iw30-mcp-` temporary folder and drives two sessions over it: one that may only read, and one started with
`-mcp-allow:write,capture`.

The README's screenshot is taken through a session, out of sight, in a profile of its own:

```powershell
python ..\libdesktop\tools\mcp_client.py --exe .\exe\imagewalker30.exe --size 1280x800 `
  --args "/profile:<profile folder>" "<sample folder>" --call wait_until_idle `
  --call command_run command=folder_tree --call select names=<photo.jpg> `
  --call wait_until_idle --call screenshot path=docs\screenshots\imagewalker-3.0.png
```

The profile is given as `/profile:` because the client would take an argument starting with `-` for an option of its
own, and `folder_tree` hides the folder tree, which 3.0 shows by default. A `-profile` without a folder is refused with
"ImageWalker: -profile names a folder: -profile:<folder>." and exit code 2. Crash reports are off in a test, a profile
run, a screenshot and a session without the `network` tier.

## Linux

Only 3.0 builds off Windows, without the help compiler. macOS builds the same way, with the `macos-` presets in place
of the `linux-` ones.

```bash
cmake --preset linux-debug && cmake --build --preset linux-debug
export SDL_VIDEODRIVER=offscreen SDL_AUDIO_DRIVER=dummy DBUS_SESSION_BUS_ADDRESS=disabled:   # without a display
ctest --preset linux-debug
build/linux-debug/exe/imagewalker30-testsd '-test:task_*'
python3 tools/test_iw30_mcp.py build/linux-debug/exe/imagewalker30d
```

- Without a display, the tests draw through SDL's offscreen video driver. libdesktop's `libdesktop_add_agent_test`
  sets the three variables above for `imagewalker30-agent` on Linux - the disabled bus address keeps SDL from
  reaching the desktop's D-Bus, or libdbus from starting one that outlives the run - and dummy drivers on macOS.
  ImageWalker's own `imagewalker30` and `imagewalker30-mcp` tests set none, so export them in a shell without a
  display.
- The application is `build/<preset>/exe/imagewalker30`, with a `d` suffix in Debug.
- Switches start with `-` or `--`; a leading `/` is a path. Quote a pattern, so that the shell does not expand it.
  `imagewalker30d --test` names the test program and exits with 2.
- A case that needs what the system lacks - file identities, renaming through a pinning handle, an audio endpoint,
  fixtures written through Windows Imaging Component, the system's icon codec - prints `[ SKIP ]` and its name rather
  than failing. What differs for a user is in [known-issues.md](known-issues.md#imagewalker-30-on-linux).
- `third-party` is added before libdesktop, and `LIBDESKTOP_JPEG_TARGET` is `libfiles::jpeg`, so libdesktop links
  libfiles' static libjpeg-turbo rather than loading the system's.
- Linux links with `--exclude-libs,ALL`, which keeps the static libpng and zlib out of the executable's dynamic symbol
  table, where libraries the desktop loads would bind to them.
- A Linux tree with `imagewalker30` includes `cmake/DebianPackage.cmake` ([deployment.md](deployment.md#package)).

## Releases

A release is built from the pins alone, in `build\shipping-<arch>`, by `tools\package-release.ps1`, and published by
`tools\publish-release.ps1`; [deployment.md](deployment.md) holds the steps, the versions and the supported systems.

## Compilation

The root sets what every target shares, before any is added: C17, and C++20 without extensions for the dependencies
written in it, such as libopenmpt; the static C runtime (`MultiThreaded`, with a `Debug` suffix in Debug), because each
executable is meant to be dropped in a folder and run; and `compile_commands.json`. MSVC's RelWithDebInfo has its `/Ob1`
replaced with `/Ob2`, so that every library inlines fully; appending `/Ob2` would leave both and warn D9025 on every
compile. Other compilers define `_GLIBCXX_ASSERTIONS` in Debug. Dependencies' outputs stay in the tree's `lib` and
`bin`.

`IW_SANITIZE` needs `IW_BUILD_30_ONLY`, which leaves the preserved releases untouched. Its options are set at the top
level, so they reach libdesktop, libfiles, lib64 and Windows' native FFmpeg target, but not Unix FFmpeg's external build: MSVC adds `/fsanitize=address`, drops
`/RTC` and links without incremental linking; GCC adds UndefinedBehaviorSanitizer to AddressSanitizer, fatal on its
first report; Clang adds AddressSanitizer alone. Any other compiler is refused.

- **1.0** (`src10/CMakeLists.txt`): `imagewalker10` from its folder's C files and `ImageWalker.rc`, in C17 at
  `/W4 /WX /utf-8`, for Windows 7 (`WINVER` and `_WIN32_WINNT` 0x0601, `/SUBSYSTEM:WINDOWS,6.01`); it links
  `libfiles::libfiles` and Windows SDK libraries alone, and its manifest is resource 1 (`/MANIFEST:NO`).
- **2.x** (`src2x/CMakeLists.txt`, Windows alone): the interface target `iw2x_settings` carries C17 at
  `/W4 /WX /permissive- /utf-8`, Windows 7 and the SDK libraries. `iw2x_foundation` is the base every release links.
  Each release has `iw2x_core_<ver>`, the shared files `src2x/cmake/wp1.cmake` to `wp10.cmake` list, compiled with
  `res/<ver>` first on the include path so that it takes the release's own `resource.h`; `iw2x_tests_<ver>`; and
  `imagewalker<ver>` from `iw_main.c`, `release/release_<ver>.c` and `res/<ver>/imagewalker<ver>.rc`.
- **3.0** (`src30/CMakeLists.txt`): the object library `imagewalker30_code`, from which `libdesktop_add_app` makes
  `imagewalker30` (`main.c`) and `imagewalker30_tests`, each embedding the icon font, the file-type bitmaps and the
  help pages. `dd_c_target` applies to all three ([dd's C targets](../../dd/docs/build.md#c-targets)). On MSVC it
  builds for Windows 10 (`0x0A00`, `/SUBSYSTEM:WINDOWS,10.00`) with `/guard:cf` outside Debug, and makes seven C
  warnings errors whatever `DD_WERROR` says (`/we4013 /we4020 /we4024 /we4029 /we4047 /we4115 /we4133`), because
  other C17 compilers reject the same code. It links libdesktop's layers, libfiles, lib64, FFmpeg and libopenmpt, and
  on Windows `mfuuid`, which holds GUIDs alone: Media Foundation's DLLs are loaded only where they exist, since
  Windows N lacks them, and `test_platform_win.c` checks that none is a normal import. Windows builds
  `app_build_desktop.c` and the other systems `app_build_package.c`, whose updates come from the package manager;
  `app_build_debug.c` or `app_build_release.c` follows the configuration.

Outside Debug every application compiles with `/Zi` and links with `/DEBUG /OPT:REF /OPT:ICF /INCREMENTAL:NO`, so each
release has its PDB. The Windows versions each application supports are in
[deployment.md](deployment.md#supported-windows).

## Tests

Every test carries the `headless` label: none shows a window on screen, and each keeps its files in a folder of the
run's own ([dd's testing](../../dd/docs/testing.md#what-a-test-may-touch)).

| Test | Labels | Timeout | What it runs |
| --- | --- | --- | --- |
| `imagewalker10`, `imagewalker20`, `imagewalker22`, `imagewalker23` | `iw<ver>` | 120 s | the application with `/test`, serially, in the output folder |
| `imagewalker30` | `iw30` | 120 s | `imagewalker30-tests` with no switch: every case, serially, in the output folder |
| `imagewalker30-icon` | `iw`, `iw30` | 30 s | `tools/test_icon.py` ([Application icon](#application-icon)) |
| `imagewalker30-mcp` | `iw`, `iw30` | 300 s | `tools/test_iw30_mcp.py`, serially |
| `imagewalker30-agent` | `iw`, `iw30` | 120 s, libdesktop's default | libdesktop's `agent_smoke.py`, serially, in a profile of its own over `docs/screenshots` |
| `imagewalker30-dd-h` | `iw`, `iw30` | 60 s | `cmake/dd-h.cmake` ([dd's checks](../../dd/docs/build.md#the-checks)) |
| `alloc-sites-30` | `iw`, `iw30` | 60 s | `cmake/alloc-sites.cmake` over `src30` and `tests/iw30`; only `src30/iw3_base.c` allocates |
| `imagewalker10-sdk-boundary` | `iw10` | 30 s | `cmake/check-iw10-sdk.cmake` |
| `alloc-sites-10` | `iw10` | 30 s | `cmake/alloc-sites.cmake` over `src10`; only `src10/iw_base.c` allocates |
| `iw2x-unit` | `iw2x` | CTest's | `tests/iw2x/unit.c`: the foundation alone |
| `iw2x-release-20`, `iw2x-release-22`, `iw2x-release-23` | `iw<ver>`, `iw2x` | CTest's | `tests/iw2x/release_check.c`: each release's data and operation table |
| `iw2x-headers` | `iw2x` | 600 s | builds `iw2x_headers`: each `src2x/iw_*.h` compiled alone, then all together |
| `iw2x-alloc-sites` | `iw2x` | CTest's | `cmake/alloc-sites.cmake` over `src2x` and `tests/iw2x`; only `src2x/iw_base.c` allocates |
| `iw2x-boundary` | `iw2x` | CTest's | `tests/iw2x/boundary.cmake` |
| `help-compiler` | `headless` alone | 120 s | `tools/test_chmbuild.py`, on Windows |

1.0's boundary fails on a C++ source file; on an include of `atl`, `afx`, `wtl`, `libdesktop/`, `iw/`, `core/`, a JPEG
header or `png.h`, or a framework window class; on a quoted include other than `iw*.h`, `resource.h` or `winres.h`; and
on a `src10/CMakeLists.txt` that names libdesktop, `iw::flags`, `iw_imaging`, an `iw::` codec target or the
repository's include folder. 2.x's lists every problem before it fails: C++ sources or C++ tokens outside comments,
forbidden includes, a resource id the shared code uses that a release's `resource.h` lacks, a `res/<ver>` without
`imagewalker<ver>.rc`, `resource.h` and `Ver.h`, a release's file outside its folders, and a shared `iw_*.c` that no
`wpN.cmake` names.

1.0 and 2.x test inside the application (`src10/iw_test.c`, `src2x/iw_test.c`). `/test` prints "<name> tests", runs each
case under a structured-exception guard and prints " ok" or " FAILED" after its name, then "N of M passed, X checks, Y
assertion failures"; the exit code is the number of failures, or 1 when no case ran. The test windows never activate and
are placed outside the desktop (2.x's `iw_test_preserve_geometry` instead keeps a window hidden where it is, for a case
that measures its real geometry), and when the harness cannot keep them so it prints "FAIL: cannot isolate native test
windows; no cases run." 2.x makes its files in an `ImageWalker-test-<unique>` folder in the temporary folder, removing
stale ones, and runs its suites from `tests/iw2x` through a generated registry; the golden suites compare against
[tests/golden/iw2x](../tests/golden/iw2x/README.md).

```powershell
& .\build\x64-debug\exe\imagewalker23d.exe /test 2>&1 | Out-Host; $LASTEXITCODE
```

3.0's test program (`tests/iw30/test_main.c`, `test_runner.c`, `test_fixtures.c`) starts as the application does,
through `pf_run` and `iw3_app_config`, and runs its cases on a thread of their own in place of opening the window; it
serves `-mcp` and `-tool:` sessions too. No switch, or `-test`, runs every case of `iw3_all_cases`; `-test:<pattern>`
runs those whose names match, with dd_test's wildcards; `-test-no-clipboard` skips `clipboard_file_operation`. On
Windows a switch may start with `-`, `--` or `/`. Each case has an allocator of its own (`dd_tally`) and fails when it
leaks or frees memory the tally did not give. The program prints "ImageWalker 3.0 self-tests", then `[ RUN  ] <case>`,
`  FAIL: <message>` and `[ SKIP ] <what>`, and ends with `[ DONE ] N checks, M failure(s)`; the exit code is the
number of failures. A fault or an abort ends the run with a report on stderr naming the case and its stack, and on
Windows a minidump beside the program ([dd's crash reports](../../dd/docs/testing.md#crashes)). A run keeps its files
in `<temp>/iw30-run-<unique>`, with the settings and the Undo history in fixture folders inside it
(`iw3_test_fixture_folder`); it removes `iw30-run-` folders more than an hour old, and fails when it cannot remove its
own.

To bypass platform startup entirely, run a writable scratch copy of the test executable with `-test-isolated:<case>`
as its only argument. The supported cases are `async_ownership`, `details_picture_fallback`, `dialog_chooser_input`,
`dialog_picker_results`, `dialog_preview_strip`, `dialog_view_definitions`, `edit_command_preview`,
`frame_keyboard_routing`, `frame_view_definitions`, `items_details_headers`, `items_f2_rename`, `items_fullscreen_monitor`,
`items_minimap_tooltip`, `audio_visualizer`, `presentation_audio`, `presentation_video`, `scheduler_disposal`, `subtitle_sidecar_offers`,
`title_path_completions`, `view_list_completion`, and `window_bars`. The last mounts both bars on a synthetic
window, offers an update in memory and checks the visible shortcuts across resize and fullscreen changes.
The first-show cases mount frame, dialog and standalone document blocks without application callbacks. The chooser input case
exercises the real Copy/Move and Open With callbacks on a synthetic
host without launching a tool, transferring files, or opening a native picker. The picker results case posts synthetic
Browse, Open File and Open Folder results to the real handlers and intercepts navigation and transfers. The preview
case records real thumbnail draws in Copy/Move, Open With and the Delete confirmation, and checks texture cleanup
on the synthetic host without approving Delete. The keyboard case sends Escape, Ctrl+F4 and Enter to the live task and Items
callbacks on a detached window, intercepting window close and bypassing native clipboard, monitor and power calls.
The Edit case sends E to the real Items view, decodes scratch PNGs, and checks the painted original and rotated pixels
as selection changes and an older decode completes. It also checks that a refused filmstrip allocation leaves no partial
navigation targets and that setup can be retried. Save As answers are posted to the real Edit view without opening the
native picker or writing a file.
The title path case opens the real completion popup and checks suggestions after a trailing separator and a typed prefix.
The Details picture fallback case records folder and photo type glyphs, checks that a real thumbnail replaces the photo glyph,
and verifies that tiles keep their ordinary placeholders.
The Details headers case checks responsive columns, global sort from pointer and snapshot actions, and scrolling
the column headings out of view.
The minimap case hovers real Items sections on the detached host and checks date or group text, delayed thumbnail
draws, and that a late thumbnail cannot retarget or reopen the bubble.
The F2 case selects scratch files with clicks, checks the inline edit and pattern view, and verifies the filename
and contents after committing an inline rename. It also checks that leaving Items releases its document preview
binding before returning from the task.
The fullscreen monitor case measures the main Items layout as a detached window changes size with sound, SID and
tracker sources, and checks that video still uses its own control.
The Presentation cases mount the real view on a synthetic window and publish video frames or spectrum samples without
opening a player.
The scheduler case starts and stops the real worker pool. The ordinary Windows runner registers for clipboard
notifications at startup even with `-test-no-clipboard`.

```powershell
.\dd.ps1 release
.\exe\imagewalker30-tests.exe '-test:task_*' | Out-Host
```

CI (`.github/workflows/ci.yml`, "Windows validation") runs on every push and pull request, on `windows-2025-vs2026`,
and cancels an older run of the same ref:

- `sanitizer`: `.\dd.ps1 asan`.
- `validate`, for Release and for Debug: `.\dd.ps1 <configuration>`, then
  `ctest --preset x64-<configuration> -L headless --no-tests=error`, with `TEMP` and `TMP` in the runner's temporary
  folder; Release then runs `.\dd.ps1 check-help`. It keeps the test transcript, `LastTest.log` and `exe\*.log` for
  14 days.
- `validate-x86`: builds `x86-release` and `x86-release-legacy` in Visual Studio 2026's `x64_x86` environment
  and runs their headless tests.

No job runs on Linux or macOS: run `./dd test` there by hand.

## Help

The help's run-time side - what each application embeds, and how F1 opens it - is in [design.md](design.md#help). On
Windows, `iw_help`, part of `ALL`, compiles `Help/imagewalker.hhp` with `tools/chmbuild.py --strict` into
`ImageWalker.chm` in the output folder. `chmbuild.py` writes the CHM container itself, uncompressed, and Windows'
`hh.exe` reads it; HTML Help Workshop's compiler, `hhc.exe`, is a 32-bit program Microsoft withdrew. The CHM depends on
the project, the script, Help's pages, contents, index, styles and images, and `include/iw/helpids.h`: that header is
the project's `[MAP]`, so the ids compiled into the applications and those in the help come from one edit, or F1 opens
the wrong topic. Trees that share an output folder write one CHM, which is harmless because nothing in it depends on the
configuration.

1.0 and 2.x embed the CHM: their targets depend on `iw_help`, their resource scripts find it on the include path and
see `IW_EMBED_HELP`, defined for each `.rc` file because Visual Studio generators give RC the C definitions, and the
CHM and the release's icon are dependencies of the resource object. 3.0 embeds its pages instead, from a list written
at configure time, `imagewalker30-help.txt`.

| Tool | What it does |
| --- | --- |
| `.\dd.ps1 check-help` | builds `iw_check_help`: `test_chmbuild.py`, `checkhelp.py`, then the strict build, which fails on any project warning (a missing file, an id without an alias) before it writes |
| `tools/checkhelp.py` | checks that every help id the applications use is defined in `helpids.h` and resolves through `[ALIAS]` to a topic, and that every local link exists; lists the topics nothing links to; prints "OK" or "N problem(s)" |
| `tools/chmdump.py <chm> [full]` | dumps a CHM's ITSF and ITSP structure, with `full` every directory entry, to compare with a CHM Windows accepts |
| `tools/helptest.ps1 -Exe <app> [-Out <png>]` | presses F1 in an application, captures the "HH Parent" window, and prints "RESULT: PASS" |
| `tools/hhshot.ps1 -Chm <chm> -Out <png>` | captures `hh.exe` showing the help, optionally at a map id |

## Application icon

`tools/generate_icon.py` draws the icon with `tools/iconlib.py` and Python's standard library alone. It writes each
2.x release's `src2x/res/<ver>/Res/ImageWalker.ico`; 3.0's `src30/Res/ImageWalker.ico`, `app-icon.bmp` (128 pixels:
the title-bar logo and the X11 icon), `app-icon.png` (128) and `app-icon.icns` (512, the macOS bundle's); and the
installer's `Setup/installer-header.bmp` and `installer-welcome.bmp`.

- `--check` writes nothing, prints "STALE: <path>" for each file that differs, and exits with 1.
- `--output <file>` writes one `.ico`, `.icns`, `.png` or `.bmp`, without the installer's pictures; `--size` is 1 to
  2048 (256 by default), `--sizes` the ICO sizes, 1 to 256 (16, 20, 24, 32, 40, 48, 64, 128 and 256 by default), and
  `--variant` needs `--output`.

`imagewalker30-icon` (`tools/test_icon.py`) checks that the generated files are current; that the icons the script
does not make - `res-extra/*.ico`, `src10/res/imagewalker.ico`, and 2.x's `default_file.ico` and `folder.ico` - keep
their recorded SHA-256; that the installer's pictures carry the mark; and that the mark keeps its four cyclically
overlapping squares, its VGA palette with crisp alpha, and its transparent centre and corners.

## Dependencies

`cmake/dd-dependencies.json` pins libdesktop, libfiles and lib64 by commit, each with a sibling checkout;
libfiles' manifest pins the image codecs and media libraries. `cmake/dependencies.cmake` reads the pins
([dd's dependencies](../../dd/docs/build.md#dependencies)). With `DD_SIBLINGS` on, as it is by default, CMake builds
`../libdesktop`, `../libfiles` and `../lib64` where they exist and says so at configure time; CI and the shipping trees
build the pins.

| Dependency | Used by | How it is built |
| --- | --- | --- |
| libfiles | all five | `third-party/CMakeLists.txt`: static, with its tests off; `iw::zlib` is its zlib-ng |
| libdesktop | 3.0 | FetchContent at the root, outside `ALL` |
| lib64 | 3.0 | FetchContent after libdesktop, which its host library builds on ([lib64's design](../../lib64/docs/design.md)) |
| FFmpeg | 3.0 | libfiles' `cmake/media/FFmpeg.cmake`, exposed as `libfiles::ffmpeg`, with the same configuration as Diffractor |
| libopenmpt | 3.0 | libfiles' static `libfiles::openmpt`, C++20, with no tools, tests or codecs |

1.0 and 2.x link libfiles alone, and 2.x its zlib-ng as well; a 1.0-only tree stops `third-party` after libfiles.

3.0 enables `LIBFILES_MEDIA` and links the same FFmpeg, libopenmpt, bzip2 and liblzma builds as Diffractor.
Windows builds the kept x86/x64 FFmpeg source list and configuration with MSVC and NASM as native CMake targets,
including native `.vcxproj` files under a Visual Studio generator; neither Bash, MSYS2 nor WSL is required.
The targets inherit the application's CRT and configuration. Unix uses FFmpeg's configure and make, with
libfiles' zlib-ng, dav1d, libopenmpt and compression libraries, and libaom where enabled. Software AV1 decoding
uses dav1d. The common configuration and upgrade checklist are in
[Diffractor's dependency documentation](../../diffractor/docs/third-party.md#ffmpeg).
Preserved editions leave `LIBFILES_MEDIA` off and do not acquire these media libraries.

To build with a modified library, as the LGPL allows for FFmpeg, turn `DD_SIBLINGS` off and name the library's source
folder: `-DFETCHCONTENT_SOURCE_DIR_LIBFILES=<folder>`, and likewise `_LIBDESKTOP`, `_LIB64`, `_FFMPEG` or
`_OPENMPT`. `tools/package-release.ps1` refuses a tree whose cache names such a folder. The licences are in
[deployment.md](deployment.md#licences-and-source).

## The dd driver

`dd.ps1`, for Windows PowerShell 5.1 and PowerShell 7, and `./dd`, in POSIX `sh`, are the workspace's wrappers
([dd's wrappers](../../dd/docs/build.md#the-wrappers)). ImageWalker's `dd.ps1` adds `test-app`, `check-help`,
`package`, `publish` and `ide`, and its `run` takes an application's id; `./dd` has `build`, `debug`, `release`, `asan`,
`test`, `test-debug`, `test-release`, `run` (3.0 alone), `clean`, `fmt` and `help`, on the `linux-` or `macos-` presets.

- `clean` removes `build\x64-debug`, `build\x64-release` and their `-legacy` counterparts, and `./dd clean` the
  `linux-` or `macos-` pair. Never
  delete all of `build\`: it holds `build\vs`, the x86, sanitizer and shipping trees, each with its own FFmpeg build.
- `fmt` runs `clang-format` over `src30` alone. `.clang-format-ignore` keeps it from `.dd`, `build`, `exe`,
  `res-extra`, `third-party`, `include/iw/helpids.h` and `src2x/res`
  ([dd's formatting](../../dd/docs/build.md#formatting)).

## Where this lives

| Path | Holds |
| --- | --- |
| `CMakeLists.txt` | the names, the output folder, the CRT, the sanitizer, the help, the application and agent tests, the Debian include |
| `CMakePresets.json`, `dd.ps1`, `dd` | the presets and the commands |
| `cmake/dd-dependencies.json`, `cmake/dependencies.cmake` | the pins |
| `cmake/alloc-sites.cmake`, `cmake/dd-h.cmake`, `cmake/dd-c.cmake`, `cmake/check-iw10-sdk.cmake` | the checks, and `dd_c_target` |
| `cmake/DebianPackage.cmake` | the Debian package |
| `third-party/CMakeLists.txt` | libfiles, with `LIBFILES_MEDIA` enabled for 3.0 alone |
| `../libfiles/cmake/media.cmake`, `../libfiles/cmake/media/` | shared media acquisition, recipes and Windows configuration |
| `src10/CMakeLists.txt`, `src2x/CMakeLists.txt`, `src2x/cmake/wp*.cmake`, `src30/CMakeLists.txt` | the applications' targets |
| `tests/iw2x/` | 2.x's CTest tests (`wp*.cmake`), `unit.c`, `release_check.c`, `boundary.cmake`, `header_alone.c.in` |
| `src10/iw_test.c`, `src2x/iw_test.c` | the 1.0 and 2.x harnesses |
| `tests/iw30/test_main.c`, `test_runner.c`, `test_fixtures.c` | 3.0's test program |
| `tools/` | the help tools, `generate_icon.py`, `iconlib.py`, `test_icon.py`, `test_iw30_mcp.py`, `package-release.ps1`, `publish-release.ps1` |
| `.github/workflows/ci.yml` | CI |
