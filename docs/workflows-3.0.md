# ImageWalker 3.0 file workflows

Five workflows act on files: Open with, Copy to and Move to folder, Convert or
Resize, Batch Rename, and Photo and Media Edit. Convert, Rename and Edit are
task views sharing the model below, and Convert and Rename also share its
planning and safety rules. Copy and Move use a dialog, and Open with acts
directly. [features.md](features.md) describes the rest of the application, and
[design.md](design.md#changing-files-in-30) the code that keeps these rules.

## 1. Shared model

Views and dialogs use the same vertical gaps as Diffractor: 4 DIPs for supporting text, 6 for compact
controls, 8 for ordinary controls and form rows, and 12 between groups. The window applies display scaling.

### Target

A command that acts on several items uses the complete visible selection, shown
as thumbnails and a count. A command that edits one photo acts on the photo
focused in Edit.

A workflow rejects a target it cannot process — no selection, a non-local item,
a folder where only a file is supported, a read-only file, or an item that is
not an editable photo — and states the refusal rather than doing nothing.

### Task views

The title bar centres the folder breadcrumb between the navigation buttons and
the folder actions. The status bar holds the browsing controls and the status
text; at narrow widths Tools and Open with give way before Playback. The
main menu also holds these commands. The selection panel puts Edit, Open with and Tools
beside the title when they fit and below it otherwise.

On a fitted photo, press and hold to see it at 100% around the pointer, and move
to look around. While the button is held the wheel changes the magnification,
Space keeps the zoomed view, and releasing the button or pressing Escape returns
to the fitted view. Once zoomed, dragging pans the photo. Shift-click zooms in a
step at the pointer and Shift-right-click zooms out, as Ctrl with the wheel does;
Ctrl-drag zooms in a step on the centre of the region drawn, and a double-click
switches fit on and off.

Convert, Rename and Edit replace Items with a task view laid out like
Diffractor's. The title bar names the task and keeps one back-arrow
**Close** on the right, in place of the application Close. A system close request
also closes only the task, after resolving active work or an unsaved draft; quit
from Items. The status bar shows an icon before each task action label. At narrow
widths, **More task actions** holds the actions that do not fit and the final
action stays visible.
The review list, comparison or photo is on the left, and its tools are on the
right. Drag the divider to change the tools' width. Each task remembers its
own width across sessions. A narrow window can temporarily limit it.

The tools start at the top and scroll when needed. A shaded header puts a
large symbol beside the task's name - Convert, Rename files, Edit - with
the explanation across the width below it. Convert and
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
when Run starts. In Convert and Edit, long quality labels wrap beside their slider and value.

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
sidecar companion's name is taken.

## 2. Open with

Open with, Copy to and Move to put the title and Close on one row, the selection
below it and the action and Cancel at bottom right. Search has focus on opening;
typing replaces any prefilled path. Close and Escape both cancel.

**Open with...** (`Ctrl+Enter`) opens a searchable chooser for the selected
files, with up to six available selection thumbnails. It lists the configured tools that apply to the selection and
ImageWalker's own commands for it - Edit, Convert or Resize, Batch Rename, Copy
to and Move to folder, Rotate left and right, and Show in file browser - each
badged **Tool**, the most used first and configured tools ahead of commands used
as often. Type at the top to filter by name and description, use Up or Down to
choose a result, and press Enter to open it after the chooser closes. Escape
cancels without opening anything. The selection must be local files; a folder
is refused.

The tools offered are those for the focused item's type. A tool taking
`{item-paths}` stays only when it accepts every selected item, so such a batch
tool may receive a mix of file types; a tool taking `{item-path}` receives only
the first item, the focused one, and its row says "First item only".

### Configuration

Tools are declared in `imagewalker30-tools.json`, read once at startup from the
application's data folder, which is beside the program where that is writable.
Its `tools` object holds `folders`, the roots to search, and `apps`, the tool
declarations; keys are matched case-insensitively:

| Value | Purpose |
|---|---|
| `exe` | Executable base name, without a full path |
| `invoke` | Command template used to launch it |
| `extensions` | Extensions the tool accepts, separated by commas, semicolons or spaces |
| `group` | Optional media group: photo (or image), video, audio or document |
| `text` | Name shown to the user |

A declaration needs an `exe` and an `invoke` template that begins with
`{exe-path}`, quoted or not. On Windows `exe` names an `.exe` image, the
extension optional; on Linux it names a program file as it is, and a program
reached through a link is taken. The roots are scanned four folders deep,
matching the executable base name case-insensitively and skipping linked
folders; a root this computer lacks is skipped. **Help > Tool configuration...**
lists the file's problems - a missing, empty, unreadable or invalid file, one
larger than 256 KiB, a relative root, an entry it cannot use, an unknown group -
then the tools found and those not found on this computer. Only the problems are
written to the run's log, and only a problem puts a note in the status bar.
Extension-specific tools are ordered before group tools and are never listed
twice for one file type. A Linux build copies
`src30/Res/imagewalker30-tools-linux.json` beside its executable as
`imagewalker30-tools.json`, searching `/usr/bin`, `/usr/local/bin` and
`/snap/bin`.

The template is split into words, double quotes grouping a word with spaces.
`{exe-path}` becomes the discovered executable and `{item-path}` one selected
file wherever they appear in a word, and a word holding `{item-paths}` becomes
one argument for each selected file. The arguments reach the tool as they are -
no shell reads them - and the program started is always the one found on disk,
never text from the configuration file.

Launching an external application is not itself a modification. Whatever that
application then does is outside ImageWalker's control and its results.

## 3. Copy to and Move to folder

Copy and Move are not task views. `Ctrl+Shift+C` and `Ctrl+Shift+X` open a
Diffractor-style search-and-results dialog with selection thumbnails, count and
total size, a search box with a folder icon for Browse, and predicted destinations
filling the body — recent transfers, favourite folders, nearby subfolders,
siblings and the parent, visited folders, places and drives. Type a folder name
or path to filter results, then use Up or Down to pick a result and Enter to
accept it. A valid full path in the edit takes precedence over the highlighted
result, and can name a new folder. Browse fills the destination without
accepting it. Tab moves focus without accepting; Escape
cancels. Sidecar companions — `.xmp`, `.thm`, `.aae` —
travel with their file and are surveyed for collisions together with it, so a
decision is never made for half a set.

Where a collision is found, choose Auto-rename (the default), Replace or Cancel.
Auto-rename keeps existing items and chooses unused names for incoming files.
Replace is offered only when no colliding part is a folder, no destination is
claimed twice and none is its own source, and Session Undo can reverse it. The
destination folder is created only after this decision.

The transfer runs on a worker behind a status dialog and cannot be cancelled.
Its per-item report shows afterwards when the dialog started the transfer or an
item failed. The source folder reopens with the items selected or, with **Open
the destination folder afterwards** ticked, the destination does.

Items dropped on a folder, in the folder tree or among the items, take the same
course, collision choice and Session Undo included. When a dropped transfer
succeeds, the status bar names how many items it copied or moved, and where, and
offers Undo while it is the latest file task.

Move keeps no copy of a source once that row has succeeded.

## 4. Convert or Resize

Output is JPEG, PNG, WebP, JPEG XL or AVIF, each a radio button under the
destination folder, matching Diffractor. WebP, JPEG XL and AVIF support lossy
quality or lossless output with alpha. Quality and lossless controls apply where
the format supports them, and the panel ends with the chosen format's own
options and HDR/gain-map note alone. A maximum dimension scales down only; it
never enlarges. Press `Ctrl+C` in the review list to copy the table as
tab-separated text.

Originals are kept, and a source file is never used as its own output. Convert
checks the source before and after decoding and refuses a changed photo. Outputs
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

The snapshot covers each file and its sidecars. A file is never renamed without
its companions: where a companion's new name cannot be formed, as when it would
be too long, the file's row is marked invalid and Run stays off. Create copies
copies them under the reviewed new names without moving the originals; if
stopped, completed copies remain. In Items, press `F2` on a single selected
file or folder to edit its name inline, `Enter` to apply, or `Esc` to cancel.
With several selected items, `F2` opens the Batch Rename task.

## 6. Photo Edit

`E`. Rotation, straightening and nine colour adjustments are applied as a live
draft over a scaled preview, with auto straighten and auto colour. A filmstrip
under the photo offers the folder's photos, each with a thumbnail and name. Use
the wheel or the scrollbar below to browse, and drag the divider above to resize
the strip.

Auto straighten levels a tilted photo when strong near-axis edges agree, and
refuses random or ambiguous texture. Auto colour adjusts a real tonal range and
balances white from the photo's near-neutral pixels; saturated colour and a flat
picture are not treated as cast or invented detail. The auto functions analyze a
scaled preview on the image worker and apply only while their photo and draft
remain current.

Hold and drag the blue handle to reveal the original on the left and the edited
photo on the right; release to return to the edited photo. Compare keeps the
divider visible. Preview stays checked while it shows the original and edited
photo side by side, without the handle. None of these writes to disk.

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
first. **Save & close** is the last action under **More task actions**. It returns
to Items only after the current photo is saved, including when the format
requires saving a copy. Cancelling or failing a save leaves Edit open.

Straightening turns the picture inside its own frame, and the save
crops away the emptied corners. The preview and save use the same cubic
resampling and shared colour grade. Nothing is written until Save, which
re-renders at full resolution.

The draft starts from the upright photo, and Save writes upright pixels with the
orientation reset to 1. Saving a JPEG as JPEG copies its metadata segments byte
for byte, maker notes included; only the EXIF and XMP orientation, the EXIF
pixel size and the stale EXIF and JFIF thumbnails are corrected, and a
multi-picture index pointing into the old file is dropped. Other saves,
including Save as into another format, carry the source's metadata blocks -
camera, date and GPS fields among them - and an RGB colour profile wherever the
destination format can hold them. A BMP holds none, and a WebP save writes none;
see [known-issues.md](known-issues.md).

An in-place Save always keeps the original at an unused `-original` name, and
secures it in Session Undo. Save options cover JPEG, WebP, JPEG XL and AVIF
quality and lossless settings, and surface an HDR/gain-map notice when the
source photo carries HDR, a gain map, or more than 8 bits per channel. PNG and
JPEG XL Save as keep a 16-bit SDR or HDR signal; AVIF keeps HDR and up to 12
bits; JPEG and WebP use the reviewed SDR rendition. The original HDR gain map is
not rewritten with edits: any destination that omits it asks before saving. In
place,
Save writes JPEG, PNG, WebP, JPEG XL and AVIF; for any other format it asks for
an explicit save as JPEG (or AVIF for HDR/wide-depth sources) rather than
silently changing the extension. In-place Save refuses multi-page TIFFs,
animations, HDR and higher bit depth images, and files whose content does not
match their extension. Save as writes the edited photo to a separate file
(`.jpg`, `.png`, `.webp`, `.jxl` or `.avif`), proposing `-edit`, then `-edit 2`,
and never an existing name; Edit then goes on with the new file. Leaving or
changing photo with a changed draft offers Save, Don't Save or Cancel - Save and
open previous and next save it without asking - and the target changes only
after a successful write. A failed save keeps the draft.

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
card, then Trim, Rotate and Save options, as Diffractor's. The upper line shows
the whole recording and marks the previous range while you drag a handle.
The lower bar highlights the clip to keep. Click the track to preview a frame
without trimming. Drag the handles, or press `I` and `O` or Start here and End here to mark the
playhead; Space plays or pauses, and Left and Right, or `,` and `.` as in
Diffractor, jump five seconds back or on. Keep all restores the whole recording.
Remove the sound omits audio tracks from a video; Rotate left and Rotate right
set a quarter turn on supported MP4 and QuickTime outputs. **Write MP4s with
their index at the front** enables progressive playback, and **Attempt to fix
damaged files (don't fail on file errors)** skips corrupt packets during copy
and reports any dropped parts or truncation afterwards.

FFmpeg copies compressed packets rather than re-encoding: the export can start
at an earlier keyframe, and the end uses packet boundaries. Edit saves in the
source container where it can, or offers an MP4 copy when compatible. Save as
can rebuild a readable file without edits. If the staged result does not keep
the expected tracks, the save fails; track count and codec checks do not
guarantee preservation of all private container metadata.

Undo restores the previous trim, rotation or sound choice. If a save fails or
is cancelled, playback uses the draft's rotation and sound settings. If you
change the draft during Save As, Edit keeps the newer draft on the source
instead of switching to the copy.

Cancelling a save before publication leaves the source and destination
unchanged. Save as requires an unused name and is available even when Session
Undo is unavailable. In that case Edit refuses to replace the original.
An in-place Save checks that the
file still matches what Edit opened, secures the original in Session Undo,
writes a new, uniquely named file in the chosen format beside it and replaces the original in one step; it
keeps no `-original` copy. The preview plays through the same player as Items.

## 7. Recovery

| Workflow | Source retained | Existing-destination risk | After a partial run |
|---|---|---|---|
| Open with | Yes | Controlled by the external application | No write, and no rollback for external edits |
| Copy | Yes | Auto-rename, or Replace (recoverable with Undo) | Not cancellable; a per-item report |
| Move | No, once a transfer succeeds | Auto-rename, or Replace (recoverable with Undo) | Not cancellable; moved items stay moved |
| Convert | Yes | Block, Skip or Auto-rename | Completed outputs remain |
| Batch Rename | Yes | Block, Skip or Auto-rename | Completed copies remain |
| Photo Edit Save | Kept beside the edited photo and in session Undo | Acts only on the verified original | A failed save leaves the draft |
| Media Edit Save | Kept in session Undo | Acts only on the verified original | Cancelled before publication, nothing changes |
| Edit Save as | Yes | Uses a new name only | A failed save leaves the draft |

### Session Undo

Undo (`Ctrl+Z`, in the Organize and Items menus) undoes the active Edit draft
or, outside a task, the latest completed file task; Convert and Rename are
undone once they close. File Undo asks for confirmation, naming the recorded
task so it cannot be mistaken for undoing an untracked action, and reports the
paths restored, the conflicts and the failures. It covers Convert, batch and
direct Rename, Copy and Move - from the dialog or a drop on a folder - and Photo
and Media Edit saves. Partial runs keep history for the parts that actually
completed, including partially transferred sidecars.

Recovery copies are secured before destructive changes. Undo checks file
identity, contents, parent identity and bundle relationships; later external
edits and newly appeared destinations are refused rather than overwritten. A
path whose file system reports no file identity cannot be checked, so it is
refused rather than changed unverified. Directory merges record only the nodes
and files actually changed, and an unrelated child prevents removal of a created
directory.

Automatic Undo is current-session only. Its records and the original bytes stay
in `imagewalker30.undo` - beside the program, or in the `-profile:` folder -
after exit or a crash, for recovery by hand, and are neither replayed nor
deleted automatically.

Paste, and files dropped elsewhere on the window, copy into the current folder
under unused names and are not in this history; nor are Rotate left and Rotate
right. The Delete confirmation shows available thumbnails of the selected items.
Delete moves items to the Recycle Bin or, on Linux, the Trash, which is their
recovery. Changes made by external applications, and settings and
navigation, are not tracked.

## Where this lives

- `src30/app_files.c`: Open with, Copy and Move to folder (`plan_transfer`,
  `start_transfer_execution`, `on_xfer_worker`), drops, Paste, Delete and Rename.
- `src30/app_dialogs.c`: the Copy and Move dialog (`iw3_dialog_folder_search`),
  the Open with chooser (`iw3_dialog_open_with_chooser`) and the transfer report.
- `src30/app_tools.c`, `app_tools.h`: the tools file (`iw3_tool_table_load`,
  `iw3_tools_discover`, `iw3_tools_for_targets`, `iw3_tools_build_arguments`).
- `src30/view_list.c`: the review list Convert and Rename bind.
- `src30/view_batch.c`: Convert or Resize. `src30/view_rename.c`: Batch Rename.
- `src30/model_property.c`: the rename tokens (`iw3_expand_tokens`).
- `src30/view_edit.c`, `src30/media_edit.c`: Photo Edit and Media Edit.
- `src30/files_update.c`: sidecars (`iw3_sidecar_paths`) and publishing a staged
  file (`publish_stage_over`).
- `src30/app_undo.c`, `app_undo.h`: Session Undo; `src30/app.c` runs it
  (`iw3_frame_undo_last_action`).
