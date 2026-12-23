# ImageWalker design

ImageWalker is five applications in three generations, all C17. ImageWalker 1.0 (`src10`) and ImageWalker 2.0, 2.2
and 2.3 (`src2x`, one folder of C with a build per release) are preserved releases on the Windows SDK and libfiles, for
Windows alone. ImageWalker 3.0 (`src30`) is a reduced Diffractor on libdesktop - no index and no complex search - for
Windows, Linux and macOS. The code follows dd's rules for [memory](../../dd/docs/memory.md),
[threads](../../dd/docs/threads.md) and [applications](../../dd/docs/apps.md); 3.0 also follows
[libdesktop's design](../../libdesktop/docs/design.md) and keeps in step with
[Diffractor's](../../diffractor/docs/design.md). What each release offers is in [features.md](features.md),
[versions.md](versions.md) and [workflows-3.0.md](workflows-3.0.md); building and shipping are in [build.md](build.md)
and [deployment.md](deployment.md).

## The parts

| Part | What it does |
| --- | --- |
| `src10` | ImageWalker 1.0: frame, items and image panes, jobs, settings, log, crash reporter, help, tests. |
| `legacy` | Private Windows DPI helpers shared by the preserved releases. |
| `src2x` | The C that 2.0, 2.2 and 2.3 share, in ten groups that `src2x/cmake/wp1.cmake` to `wp10.cmake` name. |
| `src2x/release` | One data file per release: `release_20.c`, `release_22.c`, `release_23.c`. |
| `src2x/res/<ver>` | Each release's resources: `imagewalker<ver>.rc`, `resource.h`, `Ver.h`, `app.manifest`, `Res/`. |
| `src30` | ImageWalker 3.0 (its files are grouped below). |
| `tests/iw2x` | 2.x's in-app suites (`wpN_*.c`), `unit.c`, `release_check.c`, the header and boundary checks. |
| `tests/golden/iw2x` | What 2.x's golden tests compare against ([its README](../tests/golden/iw2x/README.md)). |
| `tests/iw30` | 3.0's test program, `imagewalker30-tests`. |
| `Help/` | The help: an HTML Help project with its pages, style sheet and images. |
| `tools/` | The help compiler and checker, the icon tools, the agent-mode test, packaging and publishing. |
| `Setup/` | The NSIS installer script, its bitmaps and its readmes. |
| `packaging/` | 3.0's Linux launcher and desktop entry. |
| `cmake/` | The dependency pins, the allocation and 1.0 SDK checks, the Debian package, dd's vendored CMake. |
| `third-party/` | The recipes that build FFmpeg and libopenmpt from source for 3.0. |
| `res-extra/` | Earlier releases' icons, bitmaps and cursors, in no build; `tools/test_icon.py` checks the icons. |
| `include/` | `dd.h`, and `iw/helpids.h`, the help topics' context ids. |

**The builds.** Windows builds all five; Linux and macOS build 3.0 alone. Each application is one executable,
`imagewalker10`, `imagewalker20`, `imagewalker22`, `imagewalker23` and `imagewalker30` (`.exe` on Windows), with a `d`
suffix in Debug and the C runtime linked statically. The x64 release preset and the Visual Studio solution preset
(`cmake --preset vs`) write to `exe\`, the x86 release preset to `exe\x86`, and every other preset to `build\<preset>\exe`.
1.0 and 2.x target Windows 7 (`WINVER 0x0601`, subsystem 6.01) and compile at `/W4 /WX`; 3.0 targets Windows 10
(subsystem 10.00) with Control Flow Guard. The tests of 1.0 and 2.x are linked into their executables and run with
`/test`; 3.0's are a program of their own, never packaged.

**Legacy DPI.** The preserved releases use per-monitor DPI on Windows versions that support it, with system DPI
on Windows 7. Their frames rescale the chrome and thumbnail layout when a monitor changes. Thumbnail controls
use logical units; the viewer's 100% zoom still maps one source pixel to one display pixel.

**Version labels.** 1.0's is in `src10/ImageWalker.rc` and each 2.x release's in `src2x/res/<ver>/Ver.h`. 3.0's is
written twice: `IW30_VERSION` in `src30/CMakeLists.txt` gives the version resource, the Debian package and the version
`tools/package-release.ps1` publishes, and `app_version.c` gives what the program shows. Change both together.

**3.0's files** are named for the part they belong to:

| Files | What they hold |
| --- | --- |
| `main.c`, `app.c` | The entry point; the start, the window, its slots and the folder scan. |
| `app_*.c` | Commands, bars, files, undo, workers, tools, settings, help, theme, updates, crash reports, agent mode. |
| `view_*.c` | The client slot's views, the review list Convert and Rename share, the mode bar, the folder tree. |
| `model*.c` | What the views show: the listing and selection, display, zoom, properties, locations, dates, documents. |
| `files.c`, `files_update.c`, `metadata.c` | Reading and saving files, and their metadata. |
| `av_*.c`, `media_edit.c` | The player, subtitles, visualizer, SID and tracker music; Photo Edit's geometry. |
| `ui_*.c` | Controls, input, dialogs, the view contract, drawing and documents; the C64 and music views. |
| `iw3_base.c`, `iw3_async.h` | The base (allocator, text, interning, arrays, shared blocks) and the queues. |
| `platform_*.c` | The fenced platform files: `platform_win_*` on Windows, `platform_linux_*` elsewhere. |
| `app_build_*.c` | Build variants: each target compiles the one it needs, desktop or package, debug or release. |

## Data

### ImageWalker 3.0

- **One state.** `iw3_app_state` (`app_internal.h`) is one static in `app.c`, owned by the UI thread: the open folder,
  its listing, sort and filter (`collection`), the back and forward history, the folder scan's generation, the player,
  the tool table, the undo history, the known places, the recent transfer folders, the display options and the status
  bar's text. Each view and dialog keeps its own state in a static struct in its file, such as `view_items.c`'s
  `state`.
- **One file operation at a time.** A rename or transfer keeps its plan in a static of `app_files.c` (`rename_op`,
  `xfer_op`) that its worker reads; `file_operation_active` keeps the UI from starting another until it ends.
- **No index.** The listing is built from a scan of one folder and replaced whole by the next. Nothing watches the
  folder: Refresh scans it again.
- **Bounded thumbnails.** Thumbnail loads fit the upright decoded pixels inside the requested box, preserving aspect
  ratio and never enlarging. Codec sizing hints alone are not a bound: full-size pixels must not enter the gallery's
  thumbnail texture cache and evict the other visible thumbnails.
- **Visible thumbnails stay resident.** The gallery and fullscreen strip's viewport ranges protect their textures.
  The cache evicts off-screen textures first; its normal byte and slot budgets are soft only for the visible
  screenful, and it trims back when the viewport shrinks or moves.
- **Thumbnail completion is delivered.** The worker returns its original request block as a UI parcel, retaining
  the decoded image until delivery. A full mailbox delays the completion rather than stranding the item's loading
  flags; the UI still rejects results for a replaced view or listing.
- **The allocator.** `iw3_alloc()` (`iw3_base.h`) is the run's allocator; the test program installs a tally around each
  case with `iw3_alloc_use`, and `iw3_alloc_process()` serves what lives as long as the process. Only `iw3_base.c`
  calls the C runtime's allocator: `cmake/alloc-sites.cmake` fails a test when another file does.
- **Text in fixed buffers.** Paths are capped at `IW3_PATH_CAP` (4096 bytes; longer is `DD_TOO_LARGE`), names at
  `IW3_NAME_CAP`, lines at `IW3_LINE_CAP` and messages at `IW3_MESSAGE_CAP`.
- **Interned strings.** Paths kept in the state, in rows and in messages are interned (`iw3_intern`): they live until
  `iw3_intern_shutdown` at exit, so a payload may carry one as a plain value.
- **Shared blocks.** A result several owners read is an `iw3_shared`: immutable once shared, reference-counted, tagged
  with its kind, and freed by its last release. `iw3_shared_slot` publishes or replaces one. A decoded picture is an
  `iw3_image`, one of them.
- **The undo history** is one per run (`iw3_undo_history_instance`), and Undo offers that run's changes. It is rooted
  at `imagewalker30.undo` in the `-profile:` folder or beside the executable - a folder the application owns, never a
  temporary one. Its recovery copies are never evicted automatically, and history already there is never removed.

### ImageWalker 2.x

- **One state.** `app` (`iw_app.h`) holds what every part shares: the release's data, the paths, the settings, the
  log, the crash reporter, the workers, the open folder, the shown document, the navigation lists and the main window's
  handles. A window class keeps its own state in a static struct in its file, reached through the handles in `app.ui`.
  Nothing in `app` is allocated by itself: its arenas are made at start-up and freed at exit, in the order
  `iw_app_free` gives.
- **Arenas by lifetime.** `app.startup` holds the start-up strings; `app.settings.strings` holds the settings,
  favourites among them, and is replaced whole on each load; the folder's arena holds the listing's items, names,
  paths and tags, and is replaced whole when a folder opens or refreshes; a search's matches live in the search's own
  arena, reset when the next search starts; `app.doc.arena` holds the shown document's path and text, and its picture
  has an arena of its own; `app.nav.arena` holds the history until exit. Scratch is a growable arena that the call
  which decodes, saves or prints makes and frees.
- **Thumbnails in pools.** The folder's thumbnails are slots in two pools of fixed-size slots, one per pixel depth,
  sized to the physical layout box and freed whole with the folder or when that box changes. Matrix keeps enough
  pixels for its hover enlargement. Visible items take priority over offscreen pixels; file facts survive cache
  eviction. Jobs carry the box and listing generation, so an old decode cannot write into a resized pool.
  JPEG thumbnails can use the reduced decoder, and resized opaque thumbnails keep full colour.
- **Fit and Down** can start with a reduced JPEG decode while retaining the original dimensions and metadata.
  Zooming in or out requests the smallest JPEG tier that covers the drawn size; live resizing defers that request
  until the drag ends. JPEGs carrying a rotation or mirror still take the full legacy path. Edit, Copy and Save As
  require original pixels; a smaller display raster never replaces a full document.
- **Undo** keeps at most `IW_UNDO_LIMIT` (11) earlier pictures, each deflated into one packed block with its action's
  text (`iw_undo_block`, `iw_doc.h`).

### ImageWalker 1.0

- **One state**, `iw_app` (`iw_app_state` in `iw_app.h`, defined in `iw_main.c`): the paths, a scratch arena that each
  operation marks and restores, a process-lifetime arena, and the frame's, panes' and jobs' states.
- **Text** is UTF-8 inside the program and UTF-16 only at a Win32 call; the manifest makes UTF-8 the process code page
  and declares long paths.
- **Decoding** is bounded: at most 1 GiB of working memory and 64 Mi pixels a picture.
- **Folder thumbnails** use the laid-out grid's physical edge. The cache keeps the visible rows and a limited
  number of nearby thumbnails instead of reducing the resolution for large folders. JPEGs use the reduced decoder when it
  can cover the target, then the resize filter fits the result to the thumbnail. Native decodes whose full raster
  would exceed 16 MiB stream into alpha-weighted, power-of-two boxes at the smallest mip level that covers the
  thumbnail. The viewer smooths a thumbnail while it stands in for the selected image. Resizing the grid keeps
  the first visible item at the start of the drag in view and repaints the new layout instead of scrolling old pixels.
- **Viewer scaling** retains the original JPEG dimensions for zoom and panning, but reloads at the smallest decoder
  resolution that covers the requested size. Zooming out can switch to a smaller decode; zooming in can switch
  back to a larger one or the original. EXIF rotations and mirrors apply to both full and reduced JPEGs, with zoom
  and panning using the upright dimensions. Larger reductions average successive 2-by-2 blocks before the final
  bilinear pass. That pass uses SSE2 for opaque samples when available, with the same rounding as the scalar path.
  Transparent samples use alpha-weighted scalar interpolation. Both sliders size to the monitor DPI and shrink to
  fit a narrow footer. The zoom slider saves its setting when the drag ends. During a splitter or window resize,
  the panes update live using the current preview; the viewer queues the final render at the end of the drag.
- **File actions** are available from File (Open in Windows Explorer), Edit (Copy File Path), and either pane's
  context menu. A mouse context menu targets the clicked item or collage cell without changing the selection.

## Threads

### ImageWalker 3.0

Work runs on libdesktop's scheduler (`sys_tasks`, eight threads) through nine queues (`iw3_queue`, `iw3_async.h`), each
one strand: the items on a queue run one at a time, in order ([threads.md](../../dd/docs/threads.md)).

| Queue | Priority | What it runs |
| --- | --- | --- |
| image | interactive | The shown picture, its smaller copies and video previews; Photo Edit's load. |
| thumbnail | normal | Thumbnails and collages; Photo Edit's strip. |
| metadata | normal | Metadata, dimensions, media inspection, and whether two compared files are identical. |
| folder | normal | The folder scan, and a transfer's selection, queued behind the scan of the folder it selects in. |
| shell | normal | The Copy and Move dialog's folder search, and the screenshot's timer. |
| task | background | Minutes-long work - Convert, Rename, transfers, rotation, saves - never in front of a scan. |
| tools | background | Finding the external tools. |
| web | background | The update check and crash reports. |
| tree | normal | The folder tree's listings: a slow drive the tree opens never holds up a scan, nor a scan the tree. |

- **Posting.** A task is a function and a payload of at most `IW3_TASK_PAYLOAD` (48) bytes, copied at the post, so a
  post allocates nothing; `IW3_PAYLOAD` refuses at compile time a payload that does not fit. A payload carries plain
  values, interned strings, or one pointer to a block the task takes.
- **Ownership.** A plain post owns nothing. A disposable post gives its payload to either the task or its disposer;
  on refusal the caller still owns it. The owned-block helper also releases the block on refusal. Disposers can run
  on any thread and do not change view state.
- **Refusals.** `iw3_async_post` answers `DD_LIMIT` when the queue is full, and `DD_CANCELLED` before `iw3_async_start`
  or once `iw3_async_stop` has begun; the task does not run, and a block it was to take is still the caller's.
- **The way back.** `iw3_ui_post` packs the function and its payload into a libdesktop post (`pf_post`, token
  `IW3_POST_TOKEN_CALL`) to the mailbox view - the title bar - whose callback runs it on the UI thread after the running
  callback returns. Once the window has gone it answers `DD_NOT_FOUND`, and the caller frees what the payload carried.
- **Currency.** A result carries the generation it was asked under, and the UI drops it when the generation has moved:
  `folder_scan_gen` for the folder scan (`on_scan_finish_ui` also checks the folder), `analysis_generation` in Convert
  and Rename. A lost progress post is harmless: the next one supersedes it. The items view keeps one picture request in
  flight and one waiting, the newest replacing it.
- **Stop.** `iw3_async_stop` takes a gate exclusively, so the posts in flight finish, and sets the exit flag that
  refuses later ones; then it stops each strand, disposing of accepted work that will not run and joining work in
  flight. A task that loops over many things polls `iw3_async_exiting()`, so closing the window waits for one of them,
  not the whole batch.
- **Tests.** Posts normally run inline or wait for `iw3_async_drain`. The isolated scheduler disposal case starts the
  real queues without starting the platform.

### ImageWalker 2.x

Three worker threads run beside the UI thread (`iw_work.h`, `iw_folder_workers.c`, `iw_image_loader.c`): the folder
watcher and the thumbnail and search decoder at the lowest priority, and the viewer's loader below normal. Each starts
in COM's multithreaded apartment, has an exit event and a lock, and is joined at exit with an infinite wait;
`app.exiting` is set before they stop, so a late post is dropped.

- **The watcher** waits on `FindFirstChangeNotificationW`. Each change puts the refresh a second later
  (`iw_folder_refresh_in_second`), so a burst of changes refreshes once, a second after the last; no refresh is made
  due while a search shows.
- **The decoder** never holds an item or a slot across slow work: it copies what it needs under the folder's lock,
  decodes outside it, and finds its item again by identity (`hash_code`) when it publishes, so a listing replaced
  meanwhile is not written to.
- **The viewer's loader** serves one request at a time: a newer request sets the flag the decoder polls, and a
  completion whose `load_generation` has moved is dropped (`iw_doc.h`).
- **Publication.** A worker reaches the UI thread only through `iw_post_to_ui`, and a message carries words, never
  memory it allocated for the message. Records are appended to the owner's arena under the owner's lock, and the
  message carries the count after the append and the generation of the request; the UI reads under the same lock and
  drops a message whose generation has moved. One block, such as a decoded document, is handed over whole: the receiver
  owns it from then on, and when the post fails the poster frees it.
- **Queues** link their items through the items, which are the poster's memory, so a queue allocates nothing.

### ImageWalker 1.0

Three worker threads - the image pane's loader, and the items pane's thumbnail loader and folder watch - take jobs from
a pool of `IW_JOB_POOL` (64) slots (`iw_work.c`, `iw_jobs.c`).

- **A job** is a slot with its own arena, reset each time the slot is taken, and an `iw_status` that ties it to its
  owner: it is stale once the owner's order counter moves, because a newer request was made. A job whose view has gone
  (its `alive` flag) is drained, not completed.
- **The way back.** A finished job goes onto the done ring. The message loop (`run_message_loop`, `iw_main.c`) waits
  on input and the ring together, and `iw_ui_drain` (`iw_work.c`) completes each job whose owner is alive, releases its
  slot, then asks the panes again for what a full pool refused.
- At exit each pane's order counters move before its workers stop, so every job in flight is stale.

## Changing files in 3.0

Convert and Rename change files only through rows the user has reviewed, on the review list they share (`view_list.h`,
`view_batch.c`, `view_rename.c`); transfers and the rename of one item go through Undo's guard (`app_files.c`,
`app_undo.h`).

- **The review is never changed by the run.** Analysis runs on the task queue under the view's `analysis_generation`,
  and a result for an older generation is dropped. Run in either view hands its worker a copy of every reviewed row -
  in Rename, with each row's sidecars - or posts nothing: a part would convert or rename some files and not others.
- **No two rows claim one destination.** Analysis records each destination it plans, and in Rename each sidecar's; a
  row whose destination is taken, on disk or by an earlier row, is renamed, skipped or blocked as the user's policy
  says. Neither view replaces a file.
- **What changed since review is not touched.** Before each row acts, its source is checked against the snapshot
  analysis took, and a changed source fails the row ("Analyze again"). A destination that appeared between Review and
  Run is never overwritten: the row is skipped. A Rename copy whose sidecar's destination is taken fails, keeping every
  original.
- **Cancel is a partial completion.** Cancel moves the list's cancel generation; the rows not reached end as not run,
  and the worker still reports what it did through the run status (`iw3_view_command_status`), which the list and the
  worker share by reference count. If the UI mailbox refuses the completion, the status stays alive until the UI
  drains the parked result. The result only updates the list if it still belongs to the current run.
- **Sidecars go with their file.** `iw3_sidecar_paths` gives all of a file's sidecars or none. Rename's copies take
  each sidecar under the new name, and a transfer copies or moves each file's sidecars with it, refusing two selected
  files that share one.
- **Undo secures the originals first.** A transfer protects every path a row will change before it changes any
  (`iw3_undo_batch_protect`), or does not transfer the row, and transfers nothing when a source or destination folder
  changed since it was planned; a dropped transfer that cannot prepare Undo changes nothing. Convert and Rename's copies
  record the files they made as one batch, which Undo removes. `iw3_undo_history_undo` leaves a change whose file or
  folder has changed since, and reports it as a conflict.
- **The task engine.** `iw3_task_plan`, `iw3_run_plan` and `iw3_task_runner` (`view_list.h`, `app_workers.c`) hold the
  same rules as one engine: a plan immutable once analysed (the run works on `iw3_task_plan_copy`), a generation that
  drops a stale completion (`iw3_task_runner_invalidate`), cancel as partial completion (`iw3_task_runner_cancel`), no
  two rows to one destination (`iw3_block_duplicate_destinations`), revalidation before each act, and undo protection
  before a row acts, or of every row before the first (`undo_all_before_run`). Convert and Rename give it their run
  options (`iw3_convert_run_options`, `iw3_rename_run_options`) and the test program drives it; the views' Run posts
  their own workers, which keep the rules above.

## Saving without loss

Every generation writes a new file beside its destination under a temporary name and publishes it only when it is
whole.

- **3.0** (`iw3_save_image`, `files_update.c`) writes the stage `<destination>.iw3tmp.<unique>` with create-new,
  flushes it, and publishes it. A new destination that exists answers `DD_EXISTS`. An overwrite needs the snapshot
  taken when the file was read (`iw3_matches_snapshot`) and refuses directories, read-only files and reparse points with
  `DD_CHANGED`; the original is kept as `<stem>-original<ext>`, made unique, and is put back if the publish fails. A
  `before_commit` guard, asked first, can still cancel (`DD_CANCELLED`).
- **2.x** (`iw_file.h`, `iw_doc.h`): a save over the file needs the stamp taken when it was read, and the file must
  still match it; the original is kept as `<stem>-original<ext>`. Save As never replaces a file, and a batch rename
  never replaces one (`iw_rename.h`).
- **1.0** saves no pictures. Its screenshot (`iw_shot.c`) is written by `iw_publish_write_new` (`iw_publish.c`) to a
  temporary sibling created new, flushed, and renamed onto a name that does not exist: it never replaces a file.

## 2.x: one code, three releases

The three releases share every line of `src2x`; what differs is data.

- **The release's data.** Each executable links one data file, `release/release_<ver>.c`, whose `iw_release_get()`
  returns a constant `iw_release` (`iw_release.h`) kept in `app.rel`. Shared code branches on its fields, never on the
  release number: the year and names; the mode selector (a tab strip in 2.0, a column of buttons at the left in 2.2,
  toggles in each toolbar in 2.3); the panes' style, framed or borderless; the chrome and palette (the system's, or
  2.3's black skin and moods); the image controls; the status bar's
  style; and flags - 2.0's and 2.2's film strip and full-screen mode, 2.2's favourites bar, and 2.3's mode buttons in
  its toolbars, info panel and mood controls. Its `ops` (`iw_release_ops.h`) are the entries the
  frame calls once each, in a fixed order, as it creates its windows: each makes what one release-only choice needs,
  so shared code never links a release-only module the release does not use.
- **The release's resources.** Each executable compiles `res/<ver>/imagewalker<ver>.rc`, and its `res/<ver>` folder is
  first on the include path, so `resource.h` and `Ver.h` - menus, dialogs, toolbars, shortcuts, the version label - are
  the release's own. `tests/iw2x/release_check.c` checks each release's data, and `tests/iw2x/boundary.cmake` fails
  when shared code names a resource the release's `resource.h` lacks.
- **The groups.** `src2x/cmake/wp1.cmake` to `wp10.cmake` name the shared files of each group: foundation and start-up;
  system services; shell and COM; the imaging engine; codecs, metadata and the document; the folder model and its
  workers; the frame, commands and menus; the browser's panes and 2.3's skin; the image pane and photo editor; and the
  dialogs, the metadata report, print and tools. The boundary check fails when a shared `iw_*.c` is in no group.
- **Metadata.** All three releases fit the focused picture within 60% of the image viewport and draw a centered,
  read-only, two-column report below it on the same scroll surface. The report uses decoded metadata, including
  from reduced JPEG decodes, only when the document matches the focused item. Full screen omits the report and
  restores regular zoom and navigation.
- **Codecs.** 2.x reads and writes through libfiles' C API (`iw_libfiles.c`) and `iw_jpeg.c`'s lossless transforms,
  with Windows as the codec for WIC, metafiles, the thumbnails of compound documents and compressed BMP, each in a
  fenced `iw_codec_*_win.c`. A file is read by its extension's loader, then by its signature's.
- **Address bar.** `iw_address.c` gives the native ComboBoxEx enough height for its folder list at creation. The
  chrome layout then sizes only the closed control; the popup keeps its own height.

## Files each application keeps

| Application | Settings | Log |
| --- | --- | --- |
| 1.0 | `<exe stem>.ini` beside the executable, section `Default` | `<exe stem>.log` beside it |
| 2.x | `<exe stem>.ini` beside the executable: the release's sections and keys | `<exe stem>.log` beside it |
| 3.0 | `imagewalker 3.0.ini` | `imagewalker 3.0.log`, and the last run's `imagewalker 3.0.previous.log` |

- **1.0 and 2.x** keep their settings in an ini file named after the executable, beside it, through the profile API
  (`iw_settings.c`, `src2x/iw_sys_ini.c`); 2.x writes its keys in the release's own order, because that order fixes a
  new file's layout (`iw_settings.h`). The log is the latest run's, truncated at each start, and is
  `<exe stem>-<pid>.log` when another copy holds it. The crash reporter formats its report in static buffers,
  allocating nothing as the process fails, and writes `<app>-crash-<date>-<time>-<pid>.log` and a `.dmp` beside the
  executable, or in the temporary folder when that folder is not writable.
- **3.0** keeps its settings and log where libdesktop keeps a portable application's (`PF_DATA_BESIDE_PROGRAM`), named
  after the application's name in lower case, never in the registry. `-profile:<folder>` keeps the settings in that
  folder instead, as `imagewalker30.ini`, and the undo history beside them; an agent session opens that file under an
  overlay in memory that is never written. Crash reports are read at the next start, outside an agent session, and
  sent from the web queue (`app_crash_report.c`).
- **3.0's tools file**, `imagewalker30-tools.json` in the application's data folder (`pf_app_data_folder`: beside the
  program where that folder is writable), is bounded to 256 KiB; a malformed file gives no tools. Each tool names an
  executable's base name and an invocation that starts with `{exe-path}`, and runs only from an executable found on
  disk (`iw3_tools_discover`, `app_tools.h`).

## Help

- `Help/` holds one HTML Help project, `imagewalker.hhp`, with its contents, index, pages, style sheet and images;
  `include/iw/helpids.h` holds its context ids, so the programs and the help take their ids from one edit.
- `tools/chmbuild.py` writes `exe\ImageWalker.chm` without Microsoft's compiler; `tools/checkhelp.py` checks that every
  id is defined and resolves through the project's aliases, and that every local link exists.
- **1.0 and 2.x** embed the CHM as the resource `IMAGEWALKER_HELP`. Showing help writes it to the temporary folder
  under a name made from its hash, `ImageWalker-<hash>.chm`, and opens it: a CHM opened from a downloaded ZIP or a
  network share shows blank pages.
- **3.0** embeds the pages themselves, with `imagewalker30-help.txt` listing them; showing help writes them to
  `ImageWalker-help-<hash>` in the temporary folder and opens `iw30.html` in the browser, on every system
  (`app_help.c`).

## Checks the code keeps

- **Allocation sites** (`cmake/alloc-sites.cmake`): only `src10/iw_base.c`, `src2x/iw_base.c` and `src30/iw3_base.c`
  call the C runtime's allocator.
- **1.0's boundary** (`cmake/check-iw10-sdk.cmake`): C alone, the Windows SDK's headers and libraries, and libfiles.
- **2.x's boundary** (`tests/iw2x/boundary.cmake`): C alone in `src2x`; each release's files in its own folders; every
  resource id a release's `resource.h` defines; every shared file in a group. `iw2x-headers` compiles each header alone
  and all together.
- **dd.h** (`imagewalker30-dd-h`): the copy in `include/` matches the sibling `dd` checkout.
- **3.0's icon and agent mode** (`tools/test_icon.py`, `tools/test_iw30_mcp.py`, libdesktop's agent test); the agent
  mode is in [mcp.md](mcp.md).

## Where this lives

| Part | File and symbol |
| --- | --- |
| 3.0's start and window | `src30/app.c`: `iw3_app_start`, `main_slots`, `iw3_frame_open_folder`, `on_scan_finish_ui` |
| 3.0's state | `src30/app_internal.h`: `iw3_app_state` |
| 3.0's base | `src30/iw3_base.h`: `iw3_alloc`, `iw3_alloc_use`, `iw3_intern`, `iw3_shared`, `iw3_shared_slot` |
| 3.0's queues | `src30/iw3_async.h`: `iw3_queue`, `iw3_async_post`, `iw3_ui_post`; `src30/app_workers.c`: `iw3_async_stop` |
| 3.0's view contract | `src30/ui_view.h`: `iw3_view_type`, `iw3_view_ops`, `iw3_task_ops` |
| The review list | `src30/view_list.h`: `iw3_view_list`, `iw3_view_command_status`, `iw3_status_sink` |
| The task engine | `src30/view_list.h`: `iw3_task_plan`, `iw3_task_runner`; `src30/app_workers.c`: `iw3_run_plan` |
| Convert and Rename | `src30/view_batch.c`: `on_batch_run_worker`; `src30/view_rename.c`: `on_rename_worker` |
| Transfers and renames | `src30/app_files.c`: `xfer_op`, `rename_op`; `src30/files.h`: `iw3_sidecar_paths` |
| Undo | `src30/app_undo.h`: `iw3_undo_history`, `iw3_undo_batch_protect`, `iw3_undo_transfer_file` |
| 3.0's saving | `src30/files_update.c`: `iw3_save_image`, `iw3_matches_snapshot` |
| 3.0's settings | `src30/app_settings.c`: `iw3_settings_store`, `iw3_settings_use_folder` |
| 3.0's tools | `src30/app_tools.h`: `iw3_tools_discover` |
| 3.0's version | `src30/CMakeLists.txt`: `IW30_VERSION`; `src30/app_version.c` |
| 2.x's state | `src2x/iw_app.h`: `iw_app`, `iw_app_free` |
| 2.x's releases | `src2x/iw_release.h`: `iw_release`; `src2x/iw_release_ops.h`; `src2x/release/release_<ver>.c` |
| 2.x's groups | `src2x/cmake/wp1.cmake` to `wp10.cmake` |
| 2.x's threads | `src2x/iw_work.h`: `iw_post_to_ui`; `src2x/iw_folder.c`: `iw_folder_refresh_in_second` |
| 2.x's files and saving | `src2x/iw_file.h`, `src2x/iw_doc.h`, `src2x/iw_rename.h`, `src2x/iw_sys.h` |
| 1.0's state and jobs | `src10/iw_app.h`: `iw_app_state`, `iw_job`, `iw_status`; `src10/iw_work.c`: `iw_ui_drain` |
| 1.0's screenshot | `src10/iw_shot.c`; `src10/iw_publish.c`: `iw_publish_write_new` |
| Help | `Help/imagewalker.hhp`, `include/iw/helpids.h`, `tools/chmbuild.py`, `tools/checkhelp.py`, `src30/app_help.c` |
| Checks | `cmake/alloc-sites.cmake`, `cmake/check-iw10-sdk.cmake` |
| 2.x's checks | `tests/iw2x/boundary.cmake`, `tests/iw2x/header_alone.c.in`, `tests/iw2x/release_check.c` |
