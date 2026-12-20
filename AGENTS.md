# ImageWalker

C17 image browsers. The preserved Windows releases (1.0 in `src10`, 2.0/2.2/2.3 in `src2x`, `iw_`) use the Windows SDK
and libfiles. 3.0 (`src30`, `iw3_`) is a reduced Diffractor on libdesktop for Windows, Linux and macOS, without an index
or complex search. [dd's docs](../dd/README.md) own the shared rules.

## Commands

From the repository root, use PowerShell on Windows. Linux and macOS build only 3.0 with `./dd build`, into
`build/<preset>/exe`. [Build and validation](docs/build.md#commands) owns the other presets and switches.

| Task | Windows command |
| --- | --- |
| Build 3.0 Debug and Release | `.\dd.ps1 build --target imagewalker30 imagewalker30_tests` |
| One configuration | `.\dd.ps1 debug --target imagewalker30 imagewalker30_tests` (or `release`) |
| One 3.0 case, before platform startup | Stage and run `.\imagewalker30-testsd.exe -test-isolated:items_f2_rename` as below |
| Static 3.0 checks | `ctest --preset x64-debug -R '^(imagewalker30-dd-h\|alloc-sites-30)$'` |
| Suite or CTest selection, only in an isolated environment | `.\dd.ps1 test-app iw30`; `.\dd.ps1 test-debug -R imagewalker30-mcp` |
| Sanitizers, only in an isolated environment | `.\dd.ps1 asan` (3.0 only) |
| Format 3.0 | `.\dd.ps1 fmt` (`clang-format` on `PATH`) |
| Run a Release target | `.\dd.ps1 run` (3.0), or `.\dd.ps1 run iw23` (2.3) |
| Help, packaging and IDE | `.\dd.ps1 check-help`; `.\dd.ps1 package`; `.\dd.ps1 publish`; `.\dd.ps1 vs` |

- **Strict 3.0:** copy `build\x64-debug\exe\imagewalker30-testsd.exe` into private scratch, set cwd, `TEMP` and `TMP`
  there, and run `.\imagewalker30-testsd.exe -test-isolated:items_f2_rename | Out-Host`. Pass only one argument, an exact
  allowlisted name from [`iw3_test_run_isolated`](tests/iw30/test_runner.c), not a wildcard. On Linux set `TMPDIR`.
- **Other tests are not isolated by their names.** `test-debug`, `test-app`, `asan`, `headless` and `-test-no-clipboard`
  can start platform code; do not run them unattended against live settings, clipboard, or files. Legacy tests write
  INIs and 2.x can use the live Recycle Bin. Run them only when that state is isolated too.
- **In suitable isolation only:** choose `iw10`, `iw20`, `iw22` or `iw23` for `test-app`, or, for example,
  `.\exe\imagewalker23.exe /test | Out-Host`. A normal Release 3.0 case is
  `.\exe\imagewalker30-tests.exe -test:<pattern> | Out-Host`. PowerShell needs the pipeline to wait for Windows executables.
  `.\dd.ps1 test-debug`, `.\dd.ps1 test-release` and `.\dd.ps1 test` (both) include legacy suites.

## Layout

- `src2x/release` holds one data file per release, `src2x/res` its resources; `tests/golden/iw2x` holds the golden fixtures.
- Windows x64 Release and Visual Studio write to `exe\`; x86 Release writes to `exe\x86`. `exe\imagewalker30-tools.json`
  is source, not generated output. See the [layout](docs/design.md#the-parts) for other directories and file owners.

## Rules

- **Preserved releases:** change 1.0 or 2.x only to fix a defect, follow a shared API, or move to C. Preserve features,
  look, resources, menus, shortcuts, dialogs, formats, settings, logs and the x86 build.
- **2.x is one codebase:** branch on `iw_release`, never on the release number. Release-only choices go in
  `iw_release_ops` and the release data. See [design](docs/design.md#2x-one-code-three-releases).
- **3.0 is reduced or minimal, never superseded or obsolete.** The [shared app rules](../dd/docs/apps.md#diffractor-and-imagewalker)
  govern parity: leave out Diffractor-only features, and put shared widgets in libdesktop's `ui`.
- **Async and allocation:** use `iw3_async.h` queues and [dd's thread rules](../dd/docs/threads.md#currency);
  only each edition's base calls the C allocator, enforced by `cmake/alloc-sites.cmake`.
- **File tasks and saving:** follow [review, Undo and transfer rules](docs/design.md#changing-files-in-30) and
  [whole-file publishing and original preservation](docs/design.md#saving-without-loss).
- **Version and help:** keep `IW30_VERSION` in `src30/CMakeLists.txt` and the version in `src30/app_version.c` in sync.
  Change `include/iw/helpids.h` and `Help/ImageWalker.hhp` together, then run `.\dd.ps1 check-help`.
- **OS code stays fenced** in `platform_win_*.c` and `platform_linux_*.c`; see [dd's C rules](../dd/docs/c.md#the-operating-system-and-fenced-files).

## Boundaries

- **Always:** run the narrowest safe test first. When changing a shared 3.0 surface, update its Diffractor counterpart
  in the same step and favor [Diffractor's experience](../diffractor/docs/product.md). Use the app
  [source map](docs/design.md#the-parts) and [Diffractor's design](../diffractor/docs/design.md); most owners have
  the same file name, but 3.0's `view_items_media.c` maps to Diffractor's `view_items.c`, and `media_edit.c` also
  maps to `av_format_convert.c`. Check Diffractor's split codec and agent tool owners where applicable.
  File pickers are shared; each app owns its `app_dialogs.c` file-operation dialogs.
- **Ask first:** changing a legacy release's look or behavior, a file format, settings, or a pin in
  `cmake/dd-dependencies.json`; see [workspace rules](../dd/docs/workspace.md) for shared-library boundaries.
- **Never:** edit vendored `include/dd.h`, `tests/dd_test.h`, `cmake/dd-c.cmake` or `cmake/dd-h.cmake`.
  Use [dd's master and sync](../dd/docs/dd-h.md#changing-it).
- **Never:** delete `build\` wholesale; use `.\dd.ps1 clean` for its intended presets. Do not format paths listed
  in `.clang-format-ignore`, including legacy resources and help IDs; `.\dd.ps1 fmt` formats only `src30`.

## Before finishing

1. Build the scoped Debug and Release targets above, warning-free. Run exact isolated cases and the two static CTests.
2. Run `.\dd.ps1 fmt`. For help changes, run `.\dd.ps1 check-help`.
3. Repeat 3.0's isolated checks on Linux. Run 3.0's `-mcp` window checks only in an isolated environment.
4. Report the commands, failures, and platforms not checked.

## Documents

| Read | When |
| --- | --- |
| [Design](docs/design.md) and [dd's apps](../dd/docs/apps.md) | Changing views, commands, threads or file handling |
| [Workflows](docs/workflows-3.0.md) | Changing a 3.0 task such as Convert or Rename |
| [Features](docs/features.md), [versions](docs/versions.md), [known issues](docs/known-issues.md) | Changing visible behavior |
| [Build](docs/build.md) and [dd's testing rules](../dd/docs/testing.md) | Changing a build, dependency, test or help |
| [Deployment](docs/deployment.md) and [MCP](docs/mcp.md) | Packaging/signing/publishing, or running or changing agent mode |
| [2.x golden fixtures](tests/golden/iw2x/README.md) | Changing what the golden tests compare |
| [dd's memory rules](../dd/docs/memory.md), [threads](../dd/docs/threads.md) | Allocating memory or posting work |
