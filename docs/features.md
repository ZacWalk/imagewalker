# Features

What each release offers. [versions.md](versions.md) tells the releases apart, [workflows-3.0.md](workflows-3.0.md)
describes how ImageWalker 3.0 changes files, and [known-issues.md](known-issues.md) lists what each release lacks.

## ImageWalker 1.0

A browser and viewer of pictures, which it never changes:

- A folder's pictures as thumbnails or details, arranged by name, type, size or date, beside a preview of the picture
  selected. A selection of several pictures is previewed as a collage of up to 24.
- Back (Alt+Left), Forward (Alt+Right), Browse Parent (Alt+Up) and Refresh (F5); the toolbar, the address bar and the
  status bar, each shown or hidden.
- A picture fitted to the window, at its actual size, reduced or enlarged to fit, or at 25%, 50%, 75%, 100%, 150% or
  200%. **Navigate** drags a thumbnail of the whole picture to scroll it. F11 shows the picture full screen, and Space
  shows the next.
- Copy (Ctrl+C), Select All (Ctrl+A), Invert Selection (Ctrl+D) and Help Topics (F1).
- The formats libfiles decodes, and others through the Windows image codec.

It has no editing, printing, search, folder tree or batch tools.

## ImageWalker 2.x

ImageWalker 2.0, 2.2 and 2.3 share their menus, commands and dialogs, and their windows differ as the next sections
say. Each offers:

- A folder as Thumbnail, Detail or Matrix, arranged by name, size, type, date modified or date taken, or by
  **More...**, with the folder tree or the search pane beside it.
- The Normal, Folders, Search, Metadata, Edit, Print and Full Screen modes.
- Open, Open With, Open containing folder and Open in Windows Explorer; Save, Save and Move Next, and Save As; Copy
  To and Move To, which offer the favourite folders on the toolbar, as its Goto Folder does; New Folder, Rename and
  Properties; Cut, Copy, Copy File Paths, Paste and Delete.
- Search of the current folder or of My Pictures, and of images in sub folders.
- **Metadata** (`Ctrl+Shift+D`) fits the focused picture within the top 60% of the image pane and draws a centered,
  read-only key/value table below it. Scroll the picture and table together to read file details, captions, tags,
  EXIF, IPTC and XMP. Metadata mode hides the zoom controls and horizontal scrollbar; full screen hides the table
  and restores regular zoom.
  **Select tagged images** still selects images in the folder matching the tags typed.
- Editing: crop, rotate left and right, compare before and after, discard the changes or undo an image edit, and copy
  the image. A picture is scaled to fit or fill the window, up or down, to 100%, to half or to double.
- Print, Page Setup and contact sheets, with image thumbnails on each page of the print preview.
- **Convert Images**, **Loss-Less Jpeg** and **Resize Images** on the Tools menu, beside Options.
- A JPEG turned upright by its EXIF orientation as it opens, while Options' **Auto rotate using EXIF orientation** is
  on.
- **Navigate** (the **+** button in 2.3) switches to 100% and shows a preview for panning. In full screen, drag the
  splitter above the film strip to resize it; thumbnails scale to fit.

## ImageWalker 2.0

A tab strip above the panes chooses the mode, and the window has the system's colours and caption. Full screen
has a film strip.

## ImageWalker 2.2

A column of buttons at the left chooses the mode, with a button under it for each favourite folder. The colours and
film strip are 2.0's.

## ImageWalker 2.3

Folders, Search, Edit and Print are toggle buttons in every toolbar. The window has a black skinned caption and
borders, a dark scheme and an orange selection. Image > **Metadata** shows the report below the picture.
The separate compact image-info overlay has **More Image Details** and **Close** controls.

## ImageWalker 3.0

A minimal photo, video and audio browser on Diffractor's window and views, without Diffractor's index, for Windows,
Linux and macOS; [known-issues.md](known-issues.md#imagewalker-30-on-linux) lists what it lacks on Linux.

### The window

- **The title bar**: ImageWalker's icon and name; Back,
  Forward, Parent folder and Refresh; the folder's path as breadcrumbs, each part opening its folder and each chevron
  listing its subfolders, with a path typed in their place; the Favorite star, which adds the folder to the side bar
  or removes it; Open folder; and "..." (**Settings and more**, Alt+F). While a task is open, the title names it
  beside a **Close** button. As the bar narrows the name gives way first, leaving the icon. The update notice,
  Favorite, Refresh, Forward, Open folder and Parent then give way in order, keeping Back, the path, the menu
  and the window buttons available.
- **The side bar** down the left edge, each icon named in a tooltip: Folders, which shows or hides the folder tree;
  Edit, Convert, Rename and Full screen; then the places - Pictures, Videos, Music, Documents, Desktop and Downloads
  among them - and the starred folders, which overflow into a menu when the window is short. A subtle tint and a
  short line on the left mark active buttons.
- **The folder tree** lists the drives, or on Linux the home folder, the volumes and the file system. Selecting a
  folder shows it; Left, Right, + and - close and open folders; its context menu holds Open folder, Refresh, Copy to
  folder and Move to folder; F5 in the tree lists the drives again.
- **Pane dividers** beside the folder tree and media preview have a three-dot resize grip. When a pane overflows,
  the top 40% of the divider resizes it and the bottom 60% scrolls it. Otherwise the whole divider resizes it.
- **Verbose metadata** shows values beside their names. Use the chevron or Right to expand long text, a picture
  or hexadecimal data in place. Left collapses it. Copy includes the full text even when the row is closed.
- **The status bar**: Show on another screen, when there is a second screen, then Options, Playback options, Tools
  and Open with; the status, with Undo after a drop, and the progress; Zoom out, Fit and Zoom in; filters that show
  only photos, videos or audio; Sort; Details and Thumbnails; and the item size, from 64 to 256 pixels. While a task
  is open, it holds the task's commands and Cancel. A short bar gives up labels and shortcuts before Playback,
  Undo or progress. Zoom out returns to Fit and restores the surrounding panes when the
  picture reaches its fitted size.
- **Settings and more**, the main menu: Open folder, Open file, Forward, Parent folder, Refresh and Favorite; Cut, Copy and
  Paste in one row, and Zoom out, the zoom, Zoom in and Full screen in another; Play, Slideshow and Mute; Edit image,
  Convert or resize and Batch rename; the Tools and Organize menus; Settings, Open with, Playback options and Help;
  and Exit. Settings holds the theme, the layout - the folder tree, the side bar, verbose metadata, full screen file
  properties, the full screen filmstrip and Show on another screen - Details, Thumbnails, Fit, Sort, media filters
  and Options. Help holds the user guide, **Tool configuration...**, any update notice, **Check for updates...**
  and About. A dimmed item says why.
- **Check for updates...** uses the daily check if it is still running. A newer version offers the download page
  or **Not now** to hide the notice for a week. A failed check leaves the last known version intact.
- **Options**: the appearance - Follow the system, Light or Dark; the format a pasted image is saved as - PNG, JPEG,
  WebP, JPEG XL or AVIF; checking for updates; and sending crash reports.
- **The theme** is Light or Dark, following the system's unless Options or Settings chooses one; a Windows contrast
  theme wins over either.
- The computer and its screen stay awake while a video or sound plays, a Commodore 64 runs, a slideshow runs or the
  window is full screen.

### Items

- A folder's items in groups - folders, photos, videos, audio, documents and other - with SID tunes and tracker
  modules among the audio and Commodore 64 files among the other. A group shows as thumbnails, in rows justified to
  the list's width, or as detail rows, and pressing its heading switches it. K and the status bar's Details turn
  every group to details, or all back; Shift+K switches the focused item's group; Thumbnails turns every group to
  thumbnails. Detail rows show the item's type icon until a thumbnail is available.
- Names and the overview use yellow for folders, green for images, blue for video, purple for audio and grey for
  documents. Blue marks in the overview locate selected items.
- Sort by name, date modified, type, size, dimensions or duration. In Details, click a column heading to sort
  all groups or reverse the current sort. Narrow lists keep the most useful columns for each group.
- When the items overflow the list, its scroll bar is an overview of them. Hover over a group in the overview to see
  the first item's modified date (or the group name if there is no date) and its thumbnail when available.
- A video's thumbnail shows the video's frames as the pointer crosses it.
- [Selecting and dragging](versions.md#item-selection-and-dragging) work alike in thumbnails and details.

### The selection

[versions.md](versions.md#what-the-selection-displays) says what each selection shows as.

- **The left pane** keeps its share of the window when resized. A photo fits the space above its controls and
  details. The whole stack is centred when it fits; long details scroll rather than shrinking a tall photo below
  half the pane. Zoom presets sit beside the heading for a single photo or a pair.
- **Ctrl+wheel** zooms about the pointer. The wheel alone scrolls the pane when it overflows; otherwise it steps
  through the items over the picture. Hold Shift to extend the selection.
- **One item** shows its title - the metadata's, or else the file name - and its rating; its name, type and size;
  when it was taken and modified; its pixels and colour profile, or a video's pixels, duration, frame rate and codec;
  the camera, lens and exposure; the music's artist, album, genre and year; the sound's codec, rate, channels and
  sample type; and its copyright, people, place, tags and any error in reading it. A folder shows its parent and when
  it was modified.
- **The description** - the file's description, synopsis and comment, and Windows' title, subject and comment where
  they differ - is text that can be selected. Its Copy button copies it all, its first web address is a link, and its
  Edit button opens the file in Edit.
- **Show detailed metadata** opens a Metadata panel of the file's blocks, XMP as properties and each row as text, hex
  or a picture; **Copy to clipboard** copies every row, those in collapsed groups too.
- **Two photos, two videos or two sounds** are compared as A and B - size, dates, dimensions, duration, rating,
  camera, lens, exposure, codec, location, tags, the sound, album, artist, copyright, people, description, comment and
  synopsis - with = where B's value equals A's. Each side can be pinned, unselected or deleted, and Flip swaps them.
  A three-dot divider separates two fitted photos. Hold and drag it to compare both photos fitted
  across the view; release or press Escape to return to side by side without changing the selection.
  **Split compare** (C) separately toggles the split layout, and two videos play frame against frame.
- **Pin item for comparison** (P) holds the focused item, so that selecting another compares the two; clicking its pin
  badge lets it go.
- **Three or more files**, with no folder among them, show as a collage of up to 24 cells. Pictures fill their
  cells, the pinned picture comes first, and the last cell counts files without a preview or room to show one.

### Full screen and another screen

- F11 or Ctrl+Shift+Space shows the selection full screen; so does double-clicking a photo, video or sound, which also
  ends a slideshow. A fitted photo, video or audio monitor uses the client area. Its description, if present, sits in a
  padded panel in the left 30%. The panel backgrounds are translucent. The center 40% uses the same selection
  heading and inline property styling as Items, with
  **Zoom presets** and rotation for photos, **Slideshow**, and **Exit full screen**. The buttons wrap in groups
  when the heading runs out of space. Videos and sounds keep
  their playback controls above the heading. A single row of whole thumbnails in the right 30% keeps the current item centered.
  Drag the top rail up for fewer, larger thumbnails, or click a thumbnail to select that item. Photo and video controls fade after
  five seconds without pointer motion and return on movement without resizing the picture.
- Playback updates leave unchanged controls and layout alone, including the position of a scrubber being dragged.
- The sound visualizer reuses precomputed FFT tables and repaints the bounds of changed stereo pairs.
  It colours each pair by frequency and level. The bars follow playback rather than
  decoded sound waiting to play, and stay low during quiet passages. The band sits centred with margins and
  grows in whole steps up to 768 by 288 pixels. In full screen its background follows the band with 8 DIP of
  padding on each side. The visualizer, SID and tracker monitors share video's full-screen
  title, properties, playback controls and filmstrip. Below 720 DIP the playback row moves to a separate strip,
  hiding the clocks only below 320 DIP. File properties switches between the monitor and its details.
  Audio controls stay visible. The description uses body text. SID and tracker monitors stay centred above the
  controls without enlarging. SID uses up to 896 DIP of width. The tracker shows up to 33 rows, with 640 DIP
  for four channels and more width for additional channels.
  Compact previews keep complete tracker rows or SID voices; click Full screen if
  the preview is too small. Zoom and comparisons use their own layouts.
- **Show on another screen** shows the selection full screen on a second screen: a photo, a video with its subtitles,
  a comparison or a collage, a running Commodore 64, a SID tune's or a tracker module's monitor, or a sound's
  visualizer. A photo zooms there apart from the window, and each screen frames on the picture what the other shows of
  it. A single photo, video or ordinary sound shows its date and title when available. The caption hides after five
  seconds of inactivity unless that sound or video has a playable session that isn't playing. **Close** fades in
  while the pointer moves and hides three seconds after it stops.
- A photo's colour profile is mapped to sRGB for display. Video that does not say how its colour is encoded is read as
  BT.709 at 1280 pixels wide or 720 high and above, and as BT.601 below.

### Playback

- On Windows with GPU rendering, playback uses Direct3D 11 video decoding where the adapter supports the stream.
  After a crash during hardware playback the next run uses software. Supported progressive NV12 and P010 pictures
  stay on the GPU through conversion, scaling and display on either screen. The player falls back to memory
  when necessary and maps PQ and HLG to SDR on the GPU or in software. The display holds the
  prepared picture until its replacement. Edit keeps packed pixels for rotation.
- Videos and sounds play in the selection panel, full screen and the slideshow, with play and pause, the time, a
  scrubber that shows a video's picture under the pointer, the volume, and a menu of the video tracks, audio tracks and
  subtitles. The scrubber reserves a compact frame while the preview loads so the time stays in place.
  Audio shows the time alone. In Items, **Edit**, **Open with** and **Tools** align right across from the title when they fit. Properties
  and any description follow. Sounds use the same preview area as photos. When comparing videos the preview
  keeps its height as new frames arrive, so the timeline stays under the pointer.
- **Playback options**: the volume - Mute, 25%, 50%, 75%, 100% or 200%; **Autoplay selected media**; **Continue with
  the next item**; **Resume playing media from last position**; repeating all, one or none; and the audio output.
- When a video or sound ends, the next photo, video or sound follows if Continue is on or a slideshow runs, and
  repeating all goes on from the first after the last. Repeating one plays the item again; otherwise it rests at its
  start.
- Subtitle files beside a video, named as it is or with a language, "forced" or "sdh" after its name, are offered
  with its own streams: SubRip, WebVTT, SubStation, SAMI, MPL2, MicroDVD, PGS and VobSub (`.idx` with its `.sub`).
  A video's own text, PGS, DVD and DVB subtitles show too. English subtitles show by themselves where the speech is in
  another language, and a forced English track always.

### Commodore 64, SID tunes, tracker modules and documents

- **A Commodore 64 disk, tape, cartridge or program** (`.d64`, `.d71`, `.d81`, `.t64`, `.crt`, `.prg`, `.p00`) is
  listed as the C64 lists it, in its blue; a cartridge is drawn as one, with its title on its label. Scroll to a
  program, select it and press **Start** to run it on lib64's emulator. The picture fills the space above the centred
  Back and joystick buttons without stretching. The arrows and Space are the joystick, in the port its button names; Page Up is RESTORE and
  Pause or F9 RUN/STOP; Escape stops it.
- **A SID tune** plays as a sound does. For multiple tunes, select a numbered button at the top. Use the wheel
  or horizontal scroll bar to see more tunes. The monitor shows each voice's waveform,
  note, envelope and ADSR with Mute and Solo, and the output, the filter, the volume and the register writes.
- **A tracker module**, in any format libopenmpt reads, plays as a sound does, with its pattern grid, each channel's
  level with Mute and Solo, Follow, and its samples and instruments.
- **Documents** show the first 256 KiB above properties. **Full screen** expands the reader; Escape leaves it. Switch between
  Markdown or CSV **Preview**, **Text** and **Hex**. Code has line numbers; **Wrap** changes line wrapping.
  CSV with multiline fields, over 16 columns, over 4096 lines or lines longer than 16 KiB opens as text.
- **ZIP** lets you browse folders, sizes and dates without decompressing members. Open an unencrypted stored
  or deflated entry to preview its first 256 KiB in memory. **Back** returns to the containing folder or moves
  up one level. Split archives, ZIP64 and central directories
  larger than 4 MiB are not supported. Commodore previews read complete images up to 1 MiB.

### Keys

| Keys | Command |
| --- | --- |
| Alt+Left, Alt+Right, Alt+Up | Back, Forward, Parent folder |
| Backspace | Back |
| F5, Ctrl+O | Refresh, Open file |
| Enter | With no selection, select the next item for preview only. Otherwise open a folder, show media full screen, advance one item in full screen, or use Open with for other files |
| Ctrl+Enter, Shift+Enter | Open with, Show in file browser |
| Space, Shift+Space | Play or pause, or stop a slideshow. Space alone does nothing on a still photo at rest. Shift+Space toggles Slideshow |
| F11, Ctrl+Shift+Space | Full screen |
| Escape | Dismiss the active control, return focus from the bars or folder tree to the main view, or back out one step |
| Ctrl+F4 | Back out; if there is no step left, close the active task or exit from Items |
| E, Ctrl+F8, Ctrl+Shift+R | Edit image, Convert or resize, Batch rename |
| Ctrl+C, Ctrl+X, Ctrl+V | Copy, Cut, Paste |
| Ctrl+Shift+C, Ctrl+Shift+X | Copy to folder, Move to folder |
| F2, Delete | Rename, Delete |
| Ctrl+Z, Ctrl+Y | Undo; Redo, in Photo Edit |
| Ctrl+A, Ctrl+D, Ctrl+U | Select all, Invert selection, Select nothing |
| P, C | Pin item for comparison, Split compare |
| K, Shift+K | Details for every group, or for the focused item's |
| Ctrl+plus, Ctrl+minus | Zoom in, Zoom out |
| Ctrl+0, Z, Ctrl+1 | Fit on or off; actual size |
| Shift+F4, F6, F7 | Folder tree, Options, Mute |
| F1, Alt+F | User guide, Settings and more |

In full screen, Left, Right, Home and End move through the items. Zoomed in, the arrows pan, Home and End go to the
edges, and Page Up and Page Down select the previous or next photo, video or sound, without wrapping. In Edit, Ctrl+S
and Ctrl+Shift+S save and save as, Alt+Enter saves, and Alt+Left and Alt+Right save and step to the previous or next
item; Photo Edit redoes on Ctrl+Y and Ctrl+Shift+Z, and Media Edit plays on Space, trims the start and the end on I and
O, and steps 5 seconds on Left, Right, `,` and `.`. [versions.md](versions.md#keys) sets every release's keys side by
side.

### Files

- Photos are read through libfiles, camera raw files among them, and the platform's codecs. WebP is read and written,
  lossless or lossy and with its transparency, and an animated WebP shows its first frame. A photo is shown and
  edited upright, by its orientation.
- **Edit** (E) opens the selected photo, video or sound. Photo Edit straightens, corrects perspective, crops and
  adjusts colour, by hand or automatically, with a histogram, a before and after comparison and draft Undo and Redo;
  the compared after image is fitted to the result that will be saved. A Save in place keeps the original at an
  `-original` name. Media Edit trims a video or sound without re-encoding,
  removes a video's sound, and rotates MP4 and QuickTime video. SID tunes and tracker modules are not edited.
- **Convert or resize** and **Batch rename** review every file before they run, and show each collision and each
  file's result. Each encoder-quality row fills the available view width and puts its label, slider and
  editable number from 1 to 100 on one line; WebP, JPEG XL and AVIF show Lossless compression beneath it
  and retain the previous quality while lossless is selected.
- **Copy to folder** and **Move to folder**, and items dropped on a folder, carry their sidecars, ask what to do with
  a collision, and can be undone.
- **Open with** offers the configured tools and ImageWalker's own commands; a tool that takes every selected file
  receives them all.
- **Undo** reverses the latest file task of the session, refusing what has changed since.
- **Delete** moves items to the Recycle Bin, or on Linux the Trash.
- Rotate left and right turn a JPEG, PNG, WebP, JPEG XL or AVIF photo in place, a JPEG losslessly, keeping a backup;
  they are not in Undo.

### Reports and agents

- After a crash, the next desktop start sends a report and, on Windows when available and small enough, a minidump
  to diffractor.com. Logs stay local and record the outcome. Reports are sent by default
  unless Options' **Send crash reports to help fix them** is cleared. The self-test, a `-profile:` run, a screenshot and
  an agent session send none. The Store build leaves reporting to Windows. No media file is uploaded;
  [imagewalker.com/legal](https://imagewalker.com/legal) says what a report holds.
- An agent session (`-mcp`) drives the window over the Model Context Protocol, as Diffractor's does; [mcp.md](mcp.md)
  lists its tools.

## Where this lives

- `src10/ImageWalker.rc`: 1.0's menus and keys. `src10/iw_load.c`: its decoding. `src10/iw_image.c`: the picture
  pane and its collage.
- `src2x/release/release_20.c`, `release_22.c`, `release_23.c`: what differs between the 2.x releases, described in
  `src2x/iw_release.h`. `src2x/res/`: each release's menus, dialogs and strings. `src2x/iw_commands.c`: which
  release has which command. `src2x/iw_toolbar.c`: each release's toolbars.
- `src30/app_commands.c`: 3.0's commands, keys and menus. `src30/app_toolbar.c`: the title and status bars.
  `src30/app_tasks.c`, `view_mode_bar.c`: the side bar. `src30/app_breadcrumbs.c`: the breadcrumbs.
- `src30/app.c`: Options, Enter, Escape and the keys of the window. `src30/app_theme.c`: the theme.
  `src30/view_folder_tree.c`: the folder tree.
- `src30/model.c`: what a selection shows as. `src30/view_items.c`, `view_items_media.c`: the items, the selection
  panel, comparison, playback and documents. `src30/view_media.c`: the other screen.
- `src30/av_player.c`, `av_format.c`, `av_subtitle.c`, `av_visualizer.c`: playback. `src30/av_sid.c`, `ui_sid.c`,
  `av_tracker.c`, `ui_tracker.c`, `ui_c64.c`: SID tunes, tracker modules and the Commodore 64.
- `src30/files.c`, `files_update.c`: reading, saving and rotating. `src30/view_edit.c`, `media_edit.c`,
  `view_batch.c`, `view_rename.c`, `app_files.c`, `app_undo.c`: the file tasks ([workflows-3.0.md](workflows-3.0.md)).
- `src30/app_crash_report.c`: crash reports. `src30/app_mcp.c`: agent sessions.
