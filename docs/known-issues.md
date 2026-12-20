# Known issues

Limitations of the current builds, with workarounds.

## ImageWalker 3.0

| Issue | Workaround |
|---|---|
| **Only the first frame or page is shown for animated GIF, PNG and WebP and for multi-page TIFF.** Convert and Photo Edit's Save as write that one picture. Photo Edit's in-place save refuses an animated image or a multi-page TIFF and asks for Save as. | View animations and further pages in another application. |
| **A picture past the decode budget is not decoded at full size**: one over 65,535 pixels a side, over 256 megapixels, or whose pixels would pass 512 MiB decoded (about 134 megapixels at four bytes a pixel). Convert reports "The photo could not be decoded." and Photo Edit's save "The full-resolution photo could not be decoded. Nothing was saved." | Inspect, convert or edit such pictures in another application. |
| **Media trims copy packets, so they follow keyframes.** The copy starts at the keyframe at or before the selected start. A file whose timing starts again part way cannot be copied, and a packet the output refuses fails the save unless Edit's **Attempt to fix damaged files** option is on; then refused packets are left out and reported. | Use a frame-accurate editor for exact cuts. |
| **Playback depends on the bundled FFmpeg decoders or Windows' Media Foundation codecs.** Software AV1 decoding is included through dav1d. | Convert unsupported formats with another application. |
| **Commodore 64 files have no thumbnails, and some programs do not run.** lib64 does not emulate the disk drive's serial bus, disk fastloaders or `SAVE` ([lib64's README](../../lib64/README.md)), so a program that loads through a fastloader of its own stops loading. | Run such programs in a complete emulator, such as VICE. |

Convert deliberately copies the colour profile but no camera data or GPS
position; see [workflows-3.0.md](workflows-3.0.md#4-convert-or-resize).
Printing, contact sheets, search and descriptions are not in ImageWalker 3.0;
ImageWalker 2.3 has them.

## ImageWalker 3.0 on Linux

Browsing, viewing, the folder tree, playback, Help, the Trash and the workflows
that review files before changing them - Convert, Rename, Copy and Move to a
folder, the editors' saves and Undo - work as on Windows;
[build.md](build.md#linux) describes the Linux build. These differ:

| Issue | Workaround |
|---|---|
| **ICO files, and other files only Windows' codecs decode, do not open.** HEIF, AVIF, JPEG XL and camera raw open through libfiles; AV1 video uses FFmpeg's dav1d decoder. | Convert unsupported files with another application. |
| **Files cannot be dragged out of ImageWalker to another application.** | Drag them from the file manager. |

## ImageWalker 1.0 and 2.x

| Issue | Workaround |
|---|---|
| **Some features of the original releases are absent.** See the list below. | Use another application for these functions. |
| **Grayscale and black-and-white TIFFs of up to 8 bits stored in strips do not open.** libfiles' TIFF reader refuses them. | Open them in ImageWalker 3.0 on Windows, which falls back to Windows' codecs. |
| **ImageWalker 1.0 opens photos, not embedded PowerPoint or Visio document previews.** | Open the document in its own application. |
| **ImageWalker 2.x: auto-rotated JPEGs can show a strip of unturned blocks along one edge.** A JPEG whose EXIF orientation asks for a turn is turned by its blocks as it opens, and when its width or height is not a multiple of the JPEG block size, the partial edge blocks stay where they were stored. | Turn the file with Tools > **Loss-Less Jpeg**, choosing the turn its orientation asks, with **Drop non-transformable edge blocks**; the turned file is marked upright. Or clear Options' **Auto rotate using EXIF orientation**, and pictures open as they are stored. |

1.0 and 2.x lack these features of the original releases:

- Web galleries, the `iw://` protocol and the embedded browser.
- Screen capture, MAPI e-mail and TWAIN/STI scanning.
- DirectShow video thumbnails and COM automation.
- Thumbnail caching, zip browsing, wallpaper and file associations.
- Toolbar and keyboard-shortcut customisation.
- Slide shows, Compare mode, and the Filters and Actions views.

## Where this lives

| Subject | Code |
| --- | --- |
| 3.0's decoders, their order and the decode budget | `src30/files.c` (`decode_photo`, `iw3_exceeds_decode_budget`), `src30/files.h` |
| 3.0's in-place saves, and what they refuse | `src30/files_update.c` |
| Convert's copied metadata | `src30/view_batch.c` |
| Media trims | `src30/media_edit.c`, its options in `src30/view_edit.c` |
| The bundled FFmpeg, and Media Foundation | libfiles' `cmake/media/`, `src30/platform_win_media_foundation.c` |
| The Commodore 64 | `src30/ui_c64.c`, `src30/av_sid.c`, and lib64 |
| 2.x's turn on opening, and Loss-Less Jpeg | `src2x/iw_codec.c` (`iw_load_finish`), `src2x/iw_jpeg.c`, `src2x/iw_tool_jpeg.c` |
| 2.x's PowerPoint and Visio previews | `src2x/iw_codec_compound_win.c` |
