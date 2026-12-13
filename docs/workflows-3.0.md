# ImageWalker 3.0 file workflows

Five workflows act on files: Open with, Copy to and Move to folder, Convert or
Resize, Batch Rename, and Photo and Media Edit. Convert, Rename and Edit are
task views sharing the model below, and Convert and Rename also share its
planning and safety rules. Copy and Move use a dialog, and Open with acts
directly. [features.md](features.md) describes the rest of the application, and
[app-rules.md](app-rules.md) the development rules.

## 1. Shared model

### Target

A command that acts on several items uses the complete visible selection, shown
as thumbnails and a count. A command that edits one photo acts on the photo
focused in Edit.

A workflow rejects a target it cannot process — no selection, a non-local item,
a folder where only a file is supported, a read-only file, or an item that is
not an editable photo — and states the refusal rather than doing nothing.

### Task views

Convert, Rename and Edit replace the Items surface with a task view in a pane of
its own, laid out as Diffractor's. The title bar names the task, with **Close
task** at its right, separate from the window's Close button. While a task is
open, the browsing sidebars are hidden. Close or Escape returns to Items, after
resolving any active work or unsaved draft. The review list, comparison or photo
is on the left; its tools are in a panel on the right, on the dialogs' shade.

The panel opens with the task's card: its symbol on a tinted square, its name in
the title font - Convert, Rename files, Edit - and what it does. Convert and
Rename then show the selection's thumbnails, up to seven and how many more, and
what the run will do to it, such as "2 items will be converted and copied to a
folder", then a divider and the settings. A section of Edit's panel is titled in
the title font with its symbol, and a row of symbols stands for its tools, each
named in a bubble while the pointer is over it. A folder in a panel is chosen
with the folder button beside its field; the field shows the choice read-only.

The status bar says what the run will do and what becomes of any collision, or
why it cannot run, and ends with the task's commands: Refresh, Cancel while it
works, and the run command last - Convert, or Create copies for Rename. The
review list's columns fit what they hold under a band of headings, every other
row shaded.

### Analyze, review, run

Convert and Rename separate planning from writing:

- **Analyze** reads the files and folders and builds a snapshot of proposed
  actions; Refresh on the status bar analyzes again.
- **Review** shows the destination or action for every row before Run is
  enabled. Convert shortens a long path in the middle, so its file name stays
  visible.
- **Run** acts only on that reviewed snapshot.
- Changing a source, destination, output format or collision policy discards
  the plan, because each changes what is written where.
- A disabled Run states its reason: a missing destination, an invalid dimension
  or name, an unresolved collision, or a need to analyze again.

Convert and Rename re-analyze automatically when one of those controls changes.
Convert's encoding controls — quality, lossless and the maximum dimension —
change no destination, so they redraw the Changes column in place and are read
when Run starts.

### Progress, cancellation, results

While analysing or running, the status reads Analyzing or Processing, Run and
Analyze cannot be reinvoked, the current row is scrolled into view, and progress
carries a position and total once the total is known. Convert and Rename put a
Cancel command on the status bar while they work. Photo Save runs to
completion; Media Save can be cancelled until the staged file is published.

Cancel stops future work; it is not a rollback, and rows that already succeeded
stay done. Closing a task while work is active asks whether to cancel the
operation or keep it running.

After a run every reviewed row is Success, Failed, Skipped or Not run, and the
status summarises the counts with the first actionable error. One failed item
does not prevent later independent items from being attempted.

### Collisions

Convert and Batch Rename ask "If the destination already exists:" and offer
three policies as radio buttons, Auto-rename chosen when the task opens:

- **Block run** — do not allow Run while any reviewed destination is occupied.
- **Skip** — leave the existing destination alone and do not write that row.
- **Auto-rename** — choose a free name and show it in Review.

The status bar counts what the chosen policy does: the items that will be
skipped because the destination exists, or given a new name to avoid a
collision.

A destination claimed by two rows of the same plan is also a collision, and no
plan silently merges two sources into one destination. A destination that
appears between Review and Run is never silently overwritten: Convert and Rename
skip the row when it is the primary destination, and Rename fails it when a
sidecar companion was taken.

## 2. Open with

The Open menu lists Windows applications registered for the selected extension,
then external tools discovered from `exe\imagewalker30-tools.json`, then a
general **Open with** entry that opens a Diffractor-style searchable chooser,
also on `Ctrl+Enter`. Type at the top to filter results across the dialog body;
registered programs carry an **App** badge and configured or internal commands
carry a **Tool** badge, with frequently used entries ranked first.

A registered application receives every selected file when the selection is all
files of one extension; registered Windows applications are offered only for a
uniform extension. A configured tool using `{item-paths}` receives the complete
selection; one using `{item-path}` receives only the first item, and its menu
entries and chooser rows say so. Configured batch tools may receive mixed file
types when the executable and template declarations accept every selected item.

### Configuration

Configure tools in `imagewalker30-tools.json` before starting ImageWalker. The
`tools` object holds `folders`, the roots to search, and `apps`, the tool
declarations:

| Value | Purpose |
|---|---|
| `exe` | Executable base name, without a full path |
| `invoke` | Command template used to launch it |
| `extensions` | Comma-separated extensions the tool accepts |
| `group` | Optional media group, such as photo, video or audio |
| `text` | Name shown to the user |

A declaration needs an `exe` and an `invoke` template that begins with
`{exe-path}`. On Windows `exe` names an `.exe` image, the extension optional; on
Linux it names a program file as it is, and a program reached through a link is
taken, as most in `/usr/bin` are. The roots are scanned four folders deep,
matching the executable base name case-insensitively; a tool whose executable is
not found is omitted, as is a root this computer lacks. **Help > Tool
configuration** lists the file's problems - a relative root, an entry it cannot
use, an unknown group - then the tools found and those not found; only a problem
puts a note in the status bar. Extension-specific tools are ordered before group
tools and are never listed twice for one file type. A Linux build writes
`src30/Res/imagewalker30-tools-linux.json` beside its executable as
`imagewalker30-tools.json`, searching `/usr/bin`, `/usr/local/bin` and
`/snap/bin`.

The template expands `{exe-path}` to the discovered executable, `{item-path}` to
one selected file, and `{item-paths}` to individually quoted selected paths,
quoted as each system's command line is read: Windows' rules on Windows, the
shell's double quotes on Linux. The path handed to the operating system is
always the one found on disk, never text from the configuration file. Missing
files, invalid declarations, unavailable search roots and executables that could
not be found are kept as configuration issues and written to the latest-run
diagnostic log.

Launching an external application is not itself a modification. Whatever that
application then does is outside ImageWalker's control and its results.

## 3. Copy to and Move to folder

Copy and Move are not task views. `Ctrl+Shift+C` and `Ctrl+Shift+X` open a
Diffractor-style search-and-results dialog with selection thumbnails, count and
total size, a search box at the top, an inline folder-browse button, and
predicted destinations filling the body — recent transfers, favourite folders,
nearby subfolders and siblings, visited folders, places and drives. Type a
folder name or path to filter results, press `Tab` to step into a folder's
subfolders, or type a new full path to create it. Sidecar companions — `.xmp`,
`.thm`, `.aae` — travel with their file and are surveyed for collisions together
with it, so a decision is never made for half a set.

Where a collision is found, choose Auto-rename (default), Replace (when all
colliding targets are regular files, recoverable with Session Undo) or Cancel.
Auto-rename keeps existing items and chooses unused names for incoming files.
The destination folder is created only after this decision.

The run itself is not cancellable: a status window pumps messages so the
application stays responsive, but there is no Cancel. Per-item results are kept
afterwards, and the last report can be reopened from the menu. The selection is
refreshed once the run finishes.

Move keeps no copy of a source once that row has succeeded.

## 4. Convert or Resize

Output is JPEG, PNG, WebP, JPEG XL or AVIF, each a radio button under the
destination folder, matching Diffractor. WebP, JPEG XL and AVIF support lossy
quality or lossless output with alpha. Quality and lossless controls apply where
the format supports them, and the panel ends with the chosen format's own
options and HDR/gain-map note alone. A maximum dimension scales down only; it
never enlarges. Press `Ctrl+C` in the review list to copy the table as
tab-separated text.

Originals are kept, and a source file is never used as its own output. Outputs
are encoded to a temporary sibling and published only after the encode
completes, so a failed or refused write leaves existing bytes untouched.

Outputs are upright and carry the source's colour profile where the format can
hold one, so they look like their source. Camera fields, dates and GPS positions
are deliberately not copied, so converted copies can be shared without them.

## 5. Batch Rename

`Ctrl+Shift+R`. In the template, a run of `#` is the zero-padded sequence number
and `{token}` is a metadata substitution; the button beside the template offers
ready-made templates, and the panel ends with how templates are written. The
camera, date and exposure tokens read the photo's metadata in every format
ImageWalker reads it from; a photo without a capture date takes its modified
date. Templates, sequences and the resulting names are validated before Run is
enabled. Review lists each old name, an arrow, and the new name in the accent
colour.

The snapshot covers each file and its sidecars. Create copies copies them under
the reviewed new names without moving the originals; if stopped, completed
copies remain. To rename one file or folder in place, use Rename (`F2`) instead.

## 6. Photo Edit

`E`. Rotation, straightening and nine colour adjustments are applied as a live
draft over a scaled preview, with auto straighten and auto colour. A filmstrip
under the photo offers the folder's photos, each its picture with its name under
it; the wheel scrolls it.

Auto straighten levels a tilted photo. Auto colour adjusts its brightness range
and white balance.

Drag the blue comparison handle to see the original on the left and the finished
result on the right. Compare keeps the divider visible; Preview shows the result
side by side with the original. Neither writes to disk.

The panel opens with Edit's card, then Straighten, Colour and Save options. A row
of symbols under the straighten sliders holds rotate left and right, auto
straighten, detect document, corners, crop, reset crop and reset, the handles in
use picked out; auto colour and reset colour follow the colour sliders. The live
RGB histogram has draggable Darks, Midtones and Lights handles, shaded as the
tones they move. Double-click a handle to reset it, or click a numerical readout
and type an adjustment. The sliders' labels share a column; a label too wide for
it goes above its slider on a narrow pane.

The status bar ends with Undo, Redo and Compare, then Preview, Save and open
previous, Save and open next, Save as and Save. Save and open previous and next
save a changed draft before moving on; Left and Right, and the filmstrip, ask
first.

Straightening turns the picture inside the frame it was given, and the save
crops away the emptied corners. Nothing is written until Save, which re-renders
at full resolution.

The draft starts from the upright photo, and Save writes upright pixels with the
orientation reset to 1. Saving a JPEG as JPEG copies its metadata segments byte
for byte, maker notes included; only the EXIF and XMP orientation, the EXIF
pixel size and the stale EXIF and JFIF thumbnails are corrected, and a
multi-picture index pointing into the old file is dropped. Other saves,
including Save as into another format, carry the source's metadata blocks -
camera, date and GPS fields among them - and an RGB colour profile wherever the
destination format can hold them. A BMP holds none, and a WebP save writes none;
see [known-issues.md](known-issues.md).

An in-place Save always keeps the original at an unused `-original` name. Save
options cover JPEG, WebP, JPEG XL and AVIF quality and lossless settings, and
surface an HDR/gain-map notice when the source photo carries HDR, a gain map, or
more than 8 bits per channel. A format that cannot hold the result asks for an
explicit save as JPEG (or AVIF for HDR/wide-depth sources) rather than silently
changing the extension. In-place Save refuses multi-page TIFFs, animations, HDR
and higher bit depth images, and files whose content does not match their
extension. Save as writes the edited visible frame to a separate file (`.jpg`,
`.png`, `.webp`, `.jxl` or `.avif`), proposing `-edit`, then `-edit 2`, and
never an existing name. Leaving or changing photo with a changed draft offers
Save, Don't Save or Cancel - Save and open previous and next save it without
asking - and the target changes only after a successful write. A failed save
keeps the draft. Saved pixels are refreshed in the item and image caches on
return to Items.

Horizontal and Vertical correct perspective with sliders. Corners places four
normalized points on the original photo and rectifies their quadrilateral before
rotation, straightening, crop and colour adjustments. Crop edges and corners can
be dragged; the interior moves the crop. Escape cancels an active drag rather
than closing the task.

Auto document looks for a complete, contrasting quadrilateral. It refuses
clipped, low-contrast, transparent or non-quadrilateral subjects instead of
inventing a page, and its result remains editable through the corner handles.
Perspective output is limited to about 134 million pixels (2^27) and four times
the source area; rejected geometry and allocation failures keep the draft.

Draft Undo/Redo restores geometry and colour adjustments without writing files.
A successful save or a new photo establishes a new draft baseline.

### Media Edit

Press `E` on the focused audio or video file; SID tunes and tracker modules,
which are rendered as they play, are not edited. The panel opens with Edit's
card, then Trim, Rotate and Save options, as Diffractor's. Drag the trim handles
under the preview, or press `I` and `O` or Start here and End here to mark the
playhead; Space plays or pauses, and Left and Right, or `,` and `.` as in
Diffractor, jump five seconds back or on. Keep all restores the whole recording. Remove
the sound omits audio tracks from a video; Rotate left and Rotate right set a
quarter turn on supported MP4 and QuickTime outputs. **Write MP4s with their
index at the front** enables progressive playback, and **Attempt to fix damaged
files (don't fail on file errors)** skips corrupt packets during copy and
reports any dropped parts or truncation afterwards.

FFmpeg copies compressed packets rather than re-encoding: the export can start
at an earlier keyframe, and the end uses packet boundaries. Edit saves in the
source container where it can, or offers an MP4 copy when compatible. Save As
can rebuild a readable file without edits. If the staged result does not keep
the expected tracks, the save fails; track count and codec checks do not
guarantee preservation of all private container metadata.

Before publication, Cancel save leaves the source and destination unchanged.
Save As requires an unused name, and in-place Save verifies and keeps the
original under `-original`. The preview uses the same bundled decoding as
ordinary playback, with Windows codecs as a compatibility fallback. Packet copy
and playback support are distinct.

## 7. Recovery

| Workflow | Source retained | Existing-destination risk | After a partial run |
|---|---|---|---|
| Open with | Yes | Controlled by the external application | No write, and no rollback for external edits |
| Copy | Yes | Uses new names only | Not cancellable; per-item results retained |
| Move | No, once a transfer succeeds | Uses new names only | Not cancellable; moved items stay moved |
| Convert | Yes | Block, Skip or Auto-rename | Completed outputs remain |
| Batch Rename | Yes | Block, Skip or Auto-rename | Completed copies remain |
| Edit Save | Kept beside the edited photo and in session Undo | Acts only on the verified original | A failed save leaves the draft |
| Edit Save as | Yes | Uses a new name only | A failed save leaves the draft |

### Session Undo

Edit > Undo (`Ctrl+Z`) undoes the active Photo Edit draft or, after closing the
task, the latest completed file task. File Undo asks for confirmation and
reports restored paths, conflicts and failures. It covers Convert, batch and
direct Rename, the Copy/Move dialog and Photo Edit saves. Partial runs keep
history for the parts that actually completed, including partially transferred
sidecars.

Recovery copies are secured before destructive changes. Undo checks file
identity, contents, parent identity and bundle relationships; later external
edits and newly appeared destinations are refused rather than overwritten. A
file or folder whose file system gives no usable identity - a share that reports
none, or a ReFS volume whose file IDs are wider than 64 bits - cannot be
checked, so Undo refuses it rather than proceeding unverified. Directory merges
record only the nodes and files actually changed, and an unrelated child
prevents removal of a created directory.

Automatic Undo is current-session only. Flushed manifests and original bytes
remain in `exe\imagewalker30.undo\` after exit or a crash for manual recovery.
They are neither replayed nor evicted automatically, and a failed or conflicting
operation reports where its recovery copies are. Cross-volume recovery can also
leave a `.iw30-undo-*` staging item beside the original path, named in the
recovery record.

Clipboard and drop operations managed by the system's file manager, and
deletions to the Recycle Bin or, on Linux, the Trash, use the system's recovery,
not this history. Changes made by external applications, and settings and
navigation, are not tracked. The file Undo confirmation names the recorded task,
so it cannot be mistaken for undoing an untracked action.
