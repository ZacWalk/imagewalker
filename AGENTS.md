# ImageWalker agent notes

[README.md](README.md) introduces the five applications - ImageWalker 1.0 to
2.3, which are preserved releases, and ImageWalker 3.0 - gives the build
commands and indexes every document.

## Read before changing

| Document | Read before |
|---|---|
| [docs/app-rules.md](docs/app-rules.md) | Any change to settings, logging, workers, resources or the 3.0 file tasks |
| [docs/porting.md](docs/porting.md) | Any change to the 1.0 SDK or 2.x WTL releases |
| [docs/architecture-2x.md](docs/architecture-2x.md) | Any change to ImageWalker 2.0, 2.2 or 2.3 |
| [docs/reliability.md](docs/reliability.md) | Any change to file writes, pixels, metadata or threading |
| [docs/imaging.md](docs/imaging.md) | Any change to shared image loading, codecs or manipulation |
| [docs/workflows-3.0.md](docs/workflows-3.0.md) | Any change to the ImageWalker 3.0 task views |
| [docs/build.md](docs/build.md) | Any change to CMake, presets, tests, help or dependencies |
| [docs/deployment.md](docs/deployment.md) | Any change to packaging, setup, signing, releases or the site's downloads |
| [docs/warnings.md](docs/warnings.md) | Fixing or suppressing a compiler warning or a clang-tidy finding |
| [docs/known-issues.md](docs/known-issues.md) | Fixing or finding anything a user of a release would notice |

## Rules

- Describe each release by its name, year and feature additions, never as a
  presentation of another version or as a snapshot of the code. Write
  development guidance as instructions, not as a record of changes.
- `dd.ps1` (Windows) and `./dd` (Linux/macOS) are thin local wrappers over
  `CMakePresets.json` ([build.md](docs/build.md#the-dd-driver)); dependencies are
  pinned in `cmake/dd-dependencies.json` and fetched by `cmake/dependencies.cmake`.
- Format ImageWalker 3.0 and the modern shared code with `.clang-format`; never
  reformat what `.clang-format-ignore` lists, the preserved releases among it
  ([porting.md](docs/porting.md#formatting)).
- Give each ImageWalker 3.0 UI object one owner - a member, a `std::unique_ptr`
  or a local, never a `std::shared_ptr` or `enable_shared_from_this` - as
  libdesktop's element tree has them (libdesktop's `docs/ui.md`). The window
  owns its panes - the mode bar, the folder tree, the canvas and the task open -
  as `ui::pane_of` elements of its tree, each owning the host that draws in it
  and holds the pane by reference; the window reaches a host through its pane's
  `host()`. Refer up to an owner by reference, keep an id (`ui::frame_id`,
  `ui::element_id`) for what may go first, and bring back work that is queued,
  handed to a worker or kept by a command through the owner's
  `platform::ui_scope`. Serve background queues on libdesktop's pooled strands
  (`platform::start_strand`) so disk I/O stays serialised without dedicated
  per-queue OS threads.
- Use `.\dd.ps1 run` for an interactive session.
- `.\dd.ps1 clean` removes `build\x64-debug` and `build\x64-release` (`./dd clean`
  removes the Linux/macOS build directories). Never delete `build/` wholesale.

## Diffractor parity (ImageWalker 3.0 only)

ImageWalker 3.0 (`src30/`) is a minimal Diffractor (no indexing or complex
search) with Light and Dark themes: the app to use when you don't want what
Diffractor's index gives. Call it minimal in docs and copy, never superseded or
obsolete. Never modify ImageWalker 1.x/2.x (`src10`,
`src20`, `src22`, `src23`) or change shared `include/iw/imaging/` behavior for
them. Keep general-purpose UI widgets in `libdesktop::ui` (`slider_row`,
`property_tree_element`, `numeric_table_element`, `audio_spectrum`, theme-aware
`panel_element`, `selectable_text`) so both apps share one implementation; when updating any
parity surface below in `src30/` or in `..\diffractor\src\`, keep both repos in
sync (respecting ImageWalker 3.0's deliberate light/dark theme support and
absence of indexing/search) and verify with MCP harnesses.

| Feature / surface | ImageWalker 3.0 (`src30/`) | Diffractor (`..\diffractor\src\`) | Shared `libdesktop::ui` / libraries |
|---|---|---|---|
| Selection stack, Compare 2 items (Pin, A/B, split curtain, equality, video sync), description, verbose toggle | [SelectionStack.h](src30/SelectionStack.h), [SelectionStack.cpp](src30/SelectionStack.cpp), [ImageCanvasProperties.cpp](src30/ImageCanvasProperties.cpp), [ImageCanvasLayout.cpp](src30/ImageCanvasLayout.cpp), [ImageCanvasInput.cpp](src30/ImageCanvasInput.cpp) | `view_items.cpp`, `view_items.h`, `view_media.h` | `panel_element`, `table_element`, `property_tree_element`, `selectable_text`, `link_element` |
| Verbose metadata blocks (EXIF/IPTC/XMP/ICC/Structure/Raw/Media) & FFmpeg streams | [VerboseMetadata.h](src30/VerboseMetadata.h), [VerboseMetadata.cpp](src30/VerboseMetadata.cpp), [Files.h](src30/Files.h), [Files.cpp](src30/Files.cpp) | `files.cpp`, `metadata.cpp`, `view_items.cpp` | `libfiles` (`scan`, `read_exif`, `read_xmp`, `read_iptc`, `read_icc`, `scan_raw`), `property_tree_element` |
| SID, Tracker (MOD/XM/S3M/IT + bank table), MP3 spectrum & C64 monitors | [RetroView.h](src30/RetroView.h), [RetroView.cpp](src30/RetroView.cpp), [Tracker.h](src30/Tracker.h), [Tracker.cpp](src30/Tracker.cpp), [AudioScope.h](src30/AudioScope.h), [AudioScope.cpp](src30/AudioScope.cpp), [ImageCanvasMedia.cpp](src30/ImageCanvasMedia.cpp) | `ui_sid.cpp`, `ui_tracker.cpp`, `ui_c64.cpp`, `av_visualizer.h`, `av_tracker.cpp` | `audio_spectrum`, `lib64::host`, `libopenmpt`, `table_element` |
| Photo Edit & Media Edit (JPEG, PNG, WebP, JPEG XL, AVIF; HDR notices; packet-copy trim/turn/repair) | [TaskEdit.h](src30/TaskEdit.h), [TaskEdit.cpp](src30/TaskEdit.cpp), [TaskMedia.h](src30/TaskMedia.h), [TaskMedia.cpp](src30/TaskMedia.cpp), [MediaEdit.h](src30/MediaEdit.h), [MediaEdit.cpp](src30/MediaEdit.cpp) | `view_edit.cpp`, `media_edit.cpp` | `slider_row`, `libfiles` encode/decode, FFmpeg |
| Convert (exact 5 formats: JPEG, PNG, WebP, JPEG XL, AVIF; per-format options & HDR notices; review table) | [TaskConvert.h](src30/TaskConvert.h), [TaskConvert.cpp](src30/TaskConvert.cpp), [TaskView.h](src30/TaskView.h), [TaskView.cpp](src30/TaskView.cpp) | `view_batch.cpp`, `view_list.h` | `slider_row`, `table_header`, `libfiles` encode/decode |
| Copy to / Move to folder, Open with, Rename, Delete dialogs & status bar controls | [MainWindowFiles.cpp](src30/MainWindowFiles.cpp), [MainWindow.cpp](src30/MainWindow.cpp), [CollectionState.h](src30/CollectionState.h) | `app_commands.cpp`, `view_items.cpp` | `ui::show_search_dialog`, `ui::show_modal_dialog`, `ui::status_bar` |
| Combined splitter + scrollbar dividers (folder tree, media/items, task panel) & favorite star next to address bar | [MainWindow.cpp](src30/MainWindow.cpp), [FolderTree.cpp](src30/FolderTree.cpp), [ImageCanvasLayout.cpp](src30/ImageCanvasLayout.cpp), [ImageCanvasInput.cpp](src30/ImageCanvasInput.cpp), [TaskView.cpp](src30/TaskView.cpp) | `view_items.cpp`, `app.cpp`, `app_toolbar.cpp` | `ui::split_scroll_control`, `ui::splitter_controller`, `ui::scroller`, `ui::scroll_controller`, `ui::draw_splitter_handle` |

## Validation

Validate a source edit with the narrowest relevant test, such as
`.\dd.ps1 test-app iw23`, then run `.\dd.ps1 test -L headless`. Validate
help edits with `.\dd.ps1 check-help`. Validate a change to ImageWalker
3.0 or the shared imaging code on Linux and macOS too, with `./dd test`
([build.md](docs/build.md#linux)).
[build.md](docs/build.md#tests) describes the suites and the environment some of
them need. To check what ImageWalker 3.0's window shows, drive it through its own
MCP server, `-mcp`, which draws it out of sight ([docs/mcp.md](docs/mcp.md)).
