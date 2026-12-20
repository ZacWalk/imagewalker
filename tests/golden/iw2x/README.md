# iw2x golden outputs

Reference outputs of the legacy ImageWalker 2.x, which the checks in `tests\iw2x` compare against. The legacy imaging
code at git commit `aaf00b257c832e979e7a534e38873a886b1f70a6` produced `imaging.golden`, `fixtures\` and `full\`. The
harnesses that wrote the goldens are not in the repository.

## Contents

- `imaging.golden` - one line per case (485 cases).
- `fixtures\*.iwpg` - the twelve fixture pages, in the binary layout below.
- `full\*.bin` - the canonical byte streams of four cases, for byte-level diffing (`scale/c555/0/60x45` is compared row by row against its stream: see `tests\iw2x\wp4_goldens.c`).
- `codec\` - `codec.golden`, the legacy's decodes, encodes, lossless turns and metadata values, with the `fixtures\` it
  read and its `full\` outputs and metadata lists; read by `tests\iw2x\wp5_golden_tests.c`. Metadata lists are compared
  byte-for-byte after normalizing line endings to LF. The placeable WMF is rasterized using the current display metrics:
  the test compares the saved hash at the original size, or checks the size and sampled fixture colors at other sizes.
- `folder\` - `folder.golden`, the legacy's sorted listings of a fixture folder, the fixture's files, and
  `fixture_times.txt`, the times the fixture is given; read by `tests\iw2x\wp6_folder_tests.c`.
- `search\` - `search.golden`, the legacy search rules' answers to its inputs; read by `tests\iw2x\wp6_search_tests.c`.
- `frame\` - each release's menus, accelerators, toolbars and command table; see the WP7 section below.

## Photographs (by name, under `%USERPROFILE%\Pictures\test-media`)

- `photos\camera-samples\kodak_easyshare_m5370_05.jpg` (4608x3456): photo24, photo32, gray8,
  c555, c565. Centre crops; the first JPEG in path order (case-insensitive) of 300 KiB-3 MiB
  at least 1200 px wide.
- `corpora\libavif\abc.png` (512x256): photo32a. The first PNG of 3 MiB or less whose WIC pixel
  format has an alpha channel. The fixtures do not use the derived-alpha fallback.
- Bench only: `photos\camera-samples\dpreview\Apple\Apple iPhone 18 Pro Max.jpg` (5712x4284),
  the first JPEG at least 2000 px wide; its 1600x1200 centre crop gives big-photo24 and big-photo32.

Units: KiB = 1024 bytes, MiB = 1048576 bytes. Path order is the lower-cased full path, ordinal.

## Fixtures (`fixtures\NAME.iwpg`)

| name | format | size | source |
|---|---|---|---|
| photo24 | PF24 | 96x72 | photo crop, SetLine |
| photo32 | PF32 | 96x72 | photo crop, alpha byte 0 |
| photo32a | PF32Alpha | 96x72 | PNG crop |
| pal8 | PF8 | 96x72 | palette and index formula |
| pal8a | PF8Alpha | 64x48 | palette and index formula |
| gray8 | PF8GrayScale | 96x72 | luma of photo24 |
| p1 / p2 / p4 | PF1 / PF2 / PF4 | 37x23 / 35x19 / 45x17 | palette and index formula |
| c555 / c565 | PF555 / PF565 | 61x43 | photo crop 61x43, SetLine |
| synth24 | PF24 | 61x37 | synthetic gradient |

Layout, little-endian: `IWPG`, u32 format (PF1=0 ... PF32Alpha=10), width, height, stride
(`CalcStorageWidth`), palette_count, palette u32s, u32 bits_length, then stride*height bytes,
bottom row first. Padding and the unused bits of packed rows are zero.

Bench fixtures (`build\iw2x-wp4-bench`, not committed): big-photo24 (PF24), big-photo32 (PF32),
big-pal8 (PF8, 1600x1200).

## Golden grammar (`imaging.golden`)

ASCII, LF, `#` comments. Lines sorted by key in plain byte order. Each line is one of:

- `<case> page <format> <width> <height> <palette_count> <hash>` - the page 0 of the legacy's
  output; format is the numeric PixelFormat value.
- `<case> hash <hash>` - histograms and draw results.
- `<case> values <count> <v1> ... <vcount>` - signed decimal int32s.

Hash rule: FNV-1a 64 (offset 0xcbf29ce484222325, prime 0x100000001b3) over the canonical
stream, written as 16 lowercase hex digits.

- Page stream: u32 LE format, width, height, palette_count, the palette entries (u32 LE), then
  each row's first row_bytes bytes, bottom row first (row_bytes = (width*bits+7)/8). Bits after
  the last pixel of a packed row are zeroed.
- Histogram stream: r[0..255], g[0..255], b[0..255] as int32 LE, then max as int32 LE.
- Draw stream: the destination DIB's pixels, top-down, width*4 bytes per row.

Case families and counts: scale 136, thumb 72, preview 12, rot90 12, rot270 12, rot180 12,
mirrorlr 12, mirrortb 12, hist 12, edit 18, cropbounds 4, autocolour 3, autostraighten 2,
fit 10, collage 48, zoom 96, draw 12. The harness fails if any count is off.

Full streams (`full\`): `thumb_photo32a_64x64_1.bin`, `thumb_photo24_96x72_0.bin`,
`scale_pal8_6_60x45.bin`, `scale_c555_0_60x45.bin`. The last one holds the legacy's rows 11 and 33 as residue (the
legacy never writes them), so its test compares the other 43 rows and checks rows 11 and 33 for the port's own determinism.

## Draw cases

`draw/<fx>/<w>x<h>` (fx photo24, photo32a, pal8, c555; sizes 96x72, 60x45, 144x108) run
`DrawToDC` on a cleared 32-bit top-down DIB. The opaque branch is the legacy's `StretchDIBits`
call with DrawToDC's own arguments. The alpha branch copies the RenderSurface methods it
reaches (Create, Fill, DrawImage, Flip, GetLine, SetLine) from the legacy `ViewRenderSurface.h`,
and drives the same `RenderImage.h` composite through the legacy `WithBlitter` (SIMD on this
machine). The harness prints StretchDIBits' result and the first pixel as diagnostics.

## Observed legacy behaviour (from the golden, not changed)

- DrawToDC's StretchDIBits path reads page bytes as BGR, but the legacy stores colour with R in
  the low byte, so red and blue swap. Verified for PF24 and PF555. Example: photo24 pixel (0,0)
  is stored as `74 70 67`, and the draw writes `0x00677074`.
- The palette copy in `CImageBitmapInfoHeader` does not reorder COLORREF to RGBQUAD. pal8 index 0
  (blue, `0xFFFF0000`) draws as red (`0x00FF0000`).
- PF555's header says 15 bits per pixel; GDI accepts it and returns the row count.
- Thumbnails that need scaling come out as PF555 (non-HQ) or PF32 (HQ), and PF32Alpha for alpha
  sources. A source that already fits the box keeps its format (p1, c565, synth24 do).
- In the alpha branch, RenderSurface's Fill byte-swaps the colour while SetLine and GetLine do
  not (read in code; the golden background is black, so the golden does not show it).

## WP7 frame goldens (`frame\`)

Read by `tests\iw2x\wp7_commands_tests.c`, `wp7_menu_tests.c` and `wp7_keys_tests.c`, for the running release's number.

- `frame\menu-NN.txt` (NN = 20, 22, 23): the legacy release's command bar menu, its `IDR_MAINFRAME` accelerator table and its
  toolbars, dumped by the WP7 hook from the legacy release's reference executable. Lines: `menu`, `accel`, `toolbar` (a
  header) and `button`. The menu test compares the labels, IDs, separators, accelerators and the toolbars 100,
  30006 and 30011; it masks a menu item's flags, a button's state and a toolbar's window styles, which show the frame's state
  when the dump is taken. It compares toolbar heights but not the default button width reported by the native control:
  captions use per-button autosizing. The Metadata labels reflect the shared read-only pane. Toolbars of other IDs belong to WP8
  to WP10 and are skipped.
- `frame\commands-NN.txt`: the rows of the legacy command table, `s_commands`, lines 14 to 261 of its source, read with
  the same rules as the legacy compiler. Each row is `image`, `id`, `update`, `style` and `string`.

The harness that wrote the dumps is in the WP7 work folder (`build\iw2x-wp7-legacy-menus`, `build\iw2x-wp7-legacy-commands`)
and is not committed.

