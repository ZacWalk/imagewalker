# Repository layout

| Path | Contents |
|---|---|
| `src10` | ImageWalker 1.0 application and tests |
| `src20` | ImageWalker 2.0 application and tests |
| `src22` | ImageWalker 2.2 application and tests |
| `src23` | ImageWalker 2.3 application and tests |
| `src30` | ImageWalker 3.0 application and tests; `*Win32` and `*Linux` files hold what Windows and Linux do differently |
| `include/iw/imaging` | Modern, platform-independent inline imaging contracts and code |
| `include/iw/legacy` | Header-only 2.x compatibility models and adapters |
| `include/iw` | Other header-only code shared by the WTL applications, such as the shell tree, crash reporter and test runner |
| `include/core` | `help_file.h`, used by the four historical editions, and the WTL applications' utility headers |
| `include/wtl` | Vendored WTL headers |
| `tests/imaging` | Shared imaging regression consumer and the ownership and dependency check |
| `cmake` | The shared imaging CMake module |
| `third-party` | CMake recipes, versions and patches for the fetched dependencies |
| `Help` | Help sources for all five applications, with separate 3.0 topics; 3.0 embeds its pages and opens them in the browser |
| `res-extra` | Icons, bitmaps and cursors kept outside the built resource scripts |
| `Setup` | The setup script, artwork and each product's Readme, used by packaging rather than the build |
| `tools` | Help compiler, checkers and capture script, the 3.0 agent-session test, the packaging and publishing scripts, the project commands and the dd contract test |
| `exe` | Windows executables, PDBs, ini files, logs, dictionaries, tool configuration and CHM output |
| `build` | Generated build trees; a Linux build writes its executable, settings and logs in its tree's `exe` |
| `docs` | Repository reference documents |
| `.dd` | The vendored dd runtime; `.dd/state` holds ignored, machine-local preset records |
| `dd.psd1` | Target metadata and project command declarations |

Git tracks only `exe/dic` and `exe/imagewalker30-tools.json` under `exe`; keep
generated output, settings and logs out of version control.

## Ownership

Keep reusable UI, utility and test helpers header-only in `include/`, imaging
contracts and their inline definitions in `include/iw/imaging` and
`include/iw/legacy`, and translation units with the application that owns them.
Compiled codec and platform mechanisms belong in libfiles and libdesktop;
[imaging.md](imaging.md) defines the imaging API, codec selection and adapter
boundaries.

Keep each application's resource script, manifest, icon, version identity, entry
point and tests in its directory, and preserve the 2.x applications' independent
builds; see [architecture-2x.md](architecture-2x.md).

ImageWalker 3.0 is written directly on libdesktop's `core`, `platform`, `render`
and `ui` libraries, libfiles, lib64 and `include/iw/imaging`, with no adapter
layer of its own between them; it never uses the historical compatibility
headers or the shared WTL-era headers in `include/iw` or `include/core`. Its
window, panes, title and status bars (libdesktop's `ui/app_bars.h`, which
Diffractor and Potato share), menus, dialogs, text fields and agent session come
from `libdesktop::ui`. It draws its own folder tree, breadcrumbs and mode bar,
and plays media into a libdesktop texture and audio output, so it embeds no
native controls. Image codec work goes through libfiles. Its symbols come from
the Fluent UI System Icons font it embeds (`src30/Res`), as Diffractor's do, and
its help pages are embedded and opened in the browser on every system.

- The player's controls - play and pause, the scrubber, mute and volume, the
  streams menu - are libdesktop's (`ui/media_controls.h`).
- `Display.h` decides what a selection shows as, and the facts each form
  states.
- `Subtitles.h` finds the subtitle files beside a video and reads their lines.
- `AudioScope.h` turns the sound playing into the visualizer's bars.
- `OtherScreen.h` shows the selection full screen on another monitor, in
  libdesktop's presentation window, with the subtitle on show, a photo zoomed
  there apart from the window and Close fading in; it and the canvas frame what
  each other shows of a photo.
- `Retro.h` decides which files get Diffractor's other previews and gives the
  player a SID tune or a tracker module as the WAV its render makes
  (`RenderedAudio.h`, over lib64's host library and libopenmpt in `Tracker.h`);
  `RetroView.h` draws them - a Commodore 64's listing and its machine, run by
  lib64's host library as Diffractor runs it, the SID and tracker panels, and
  libdesktop's text and hex views.
- `Agent.h` answers what libdesktop's agent host asks of the window - its
  commands and what each needs of a session, what it shows, the parts it draws
  itself - and adds ImageWalker's own tools.

What remains system-specific sits in files of its own: `MediaSystem.h`
(`MediaFoundation.cpp`, `MediaLinux.cpp`), and `Win32.h`, which configures the
Windows SDK for the files that call Windows. Files are staged and published
through libdesktop's atomic file writer. The self-tests' fixtures are in
`TestSystemWin32.h` and `TestSystemLinux.h`, and `TestUi.h` holds the recording
frames the window's tests draw into. Shared code checks a capability rather than
naming a system.
