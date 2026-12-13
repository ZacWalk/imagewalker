# Features

What each release offers. The 1.0 and 2.x entries describe each release as first
published, and each 2.x entry lists what it added to its predecessor;
[known-issues.md](known-issues.md) lists what their rebuilt editions lack.

## ImageWalker 1.0

- Thumbnail and detail browsing beside an image preview.
- Fit-to-window and fixed zoom, panning and multi-image collages.
- Read-only fullscreen photo viewing with native keyboard navigation.
- Clipboard copy, and address, tool and status bars shown or hidden
  individually.
- BMP, GIF, JPEG, PCX, PNG and TIFF viewing.

ImageWalker 1.0 is read-only, and has no folder tree, editing, batch tools,
printing or search.

## ImageWalker 2.0

- Image descriptions.
- Print preview.
- Slide shows.

## ImageWalker 2.2

- Compare mode.
- A dedicated Print mode.
- Filters and Actions views.
- Six batch-processing tools.

## ImageWalker 2.3

- Image tagging.
- Automatic rotation using EXIF orientation.
- The Resize Images wizard.

## ImageWalker 3.0

Media browsing, photo and media editing, and reviewed file operations, in
Diffractor's window but without its index:

- Diffractor's title bar: ImageWalker's four-colour mark and name; Back,
  Forward, Up and Refresh; breadcrumbs for the folder shown in place of an
  address box - each part opening its folder, each chevron its subfolders - and
  then the Favorite star button (to add or remove the folder on the side bar),
  Open folder and "..." (Settings and more, Alt+F). The status bar holds
  the status, its progress and the view's buttons, and a task's commands while
  it is open.
- The main menu laid out as Chrome's and Diffractor's: Open folder and Open
  file; Cut, Copy and Paste in one row, and Zoom out, the zoom, Zoom in and Full
  screen in another, with Play, Slideshow and Mute; the tools, and Organize for
  what is done to the files; Settings, with the theme and the layout; Help;
  Exit. Each item shows its icon and keys; a dimmed one says why in a bubble.
- An icon-only side bar of navigation and modes down the left edge, each symbol
  named in a tooltip bubble with its shortcut: Folders to toggle the folder
  tree; Edit, Convert, Batch rename and Full screen; and places (Pictures,
  Videos, Music, Documents, Desktop and Downloads) before starred favourite
  folders, with an overflow menu when the window is short.
- Diffractor's items list: a folder's items in groups by type - folders,
  photos, videos, audio, documents and other - each headed by its name and how
  many it holds, SID tunes and tracker modules with the audio and Commodore 64
  files with the other. A group is listed as thumbnails, in rows justified to
  the list's width that keep every picture's shape, or as details under column
  headings chosen for the type. A group's own button turns that group to details
  or back; K turns every group and Shift+K the focused item's, and the status
  bar's Details and Thumbnails buttons choose for all. Each type keeps its
  choice.
- The list's scroll bar is a minimap of it, a guide as an editor's is: the list
  drawn small at one scale, so a short list's map ends short of the bar's foot;
  each item a grey block where it lies, a pixel clear of the next; a line across
  where each group starts, with the group's symbol centred on a faint band below
  it; a framed window over the part of the list on screen; and a blue line for
  each item selected, even offscreen. Pointing at it names the item level with
  the pointer, with its picture, and pressing it scrolls there. The fullscreen
  filmstrip marks its photos on its track and the selected one with a blue line.
- Show on another screen: with a second monitor, the status bar's first button,
  its arrow pointing to the side that screen is on, shows the selection full
  screen there - the photo, or the video as it plays with its subtitles - while
  the window keeps the list and the properties. A photo zooms there apart from
  the window, as the window zooms one: the wheel steps it about the pointer, a
  press held looks at it at 100% until let go, a drag moves it and a
  double-click goes between Fit and 100%. Changing the picture ends any held
  inspect or pan gesture before carrying its durable zoom to the new picture.
  Each frames on its picture what the
  other shows of it, and the window's frame, dragged, moves what that screen
  shows. Close fades in at its top right while the pointer moves over it. Full
  screen hides it, as full screen shows the picture already. With nothing to
  present, ImageWalker's icon is centred on black.
- The display stays awake while a video or sound plays, a Commodore 64 runs, a
  slideshow runs or the window is full screen.
- Pictures are shown in sRGB: a photo's embedded colour profile is mapped to
  sRGB for the preview, full screen and the thumbnails, while Edit and Convert
  work on the photo's own pixels. Video that does not say how its colour is
  encoded is read as BT.709 at HD sizes and BT.601 below, as Diffractor reads
  it.
- Light and dark appearance, following the system's unless Options or the main
  menu's Settings chooses one, with support for Windows contrast themes. In the
  dark look the breadcrumbs, the address and every text field are dark with
  white text.
- About and Options open as dialogs over the window, drawn in its colours.
- A crash leaves a report - with a minidump on Windows - that the next start
  sends to diffractor.com as `ImageWalker CRASH report`, with the crashed run's
  log, unless Options' **Send crash reports to help fix them** is cleared. The
  self-test, a `-profile:` run, a screenshot and an agent session without
  `network` report nothing. No photo, video or other file is ever uploaded;
  [imagewalker.com/legal](https://imagewalker.com/legal) says what a report
  holds, and must change with it.
- An agent session (`-mcp`) that drives the window over the Model Context
  Protocol, as Diffractor's does; see
  [build.md](build.md#imagewalker-30-agent-sessions).
- Diffractor's display of the selection: one photo is the photo; one video or
  sound opens in the player, paused unless Autoplay plays it; two photos or two
  videos show side by side, each with its name and facts; more show as a
  collage over a summary - how many of each kind, their size and the dates they
  span. One item states its name and grade, size, dates, pixels, camera and
  exposure, place and tags, and its description - and, as Diffractor's does, a
  photo's title, subject or comment that Windows' Explorer shows otherwise. The
  description is text to read: a drag selects it, a double click a word, and
  Copy and Select all act on it while it has the keyboard, until a press lands
  elsewhere; its web and mail addresses, and those in the title, are links a
  click opens, and a right-click offers them opened or copied, the text selected
  and the title copied.
- Playback after Diffractor's, decoded by FFmpeg on its own threads and kept to
  the sound's clock, on Windows and Linux alike: a play and pause button; a
  scrubber with the time played and the length, showing the time and the
  video's picture under the pointer and the frames it passes as it is dragged;
  keyboard seeking; volume and mute; a menu of the file's video, audio and
  subtitle streams; subtitles over the picture; and a long file resumed where it
  was left. A sound shows Diffractor's visualizer while it plays: bars for its
  frequencies that rise with the music and fall back as it quietens. Full screen
  and the slideshow show videos and sounds as well as photos.
- Diffractor's Playback Options, on the status bar after Options: the volume -
  Mute, or 25% to 200%, which plays a quiet recording louder than its own level
  - Autoplay selected media, Continue with the next item, Resume playing media
  from last position, Repeat - all, one or none - and the audio output the sound
  plays through, all kept with the window's settings. A selected video or sound
  opens paused unless Autoplay is on, and Play is remembered as Autoplay:
  playing turns it on and pausing turns it off. When a video or sound ends, the
  next photo, video or sound follows where Continue with the next item is on or
  a slideshow runs, Repeat all goes on from the first after the last, Repeat one
  plays the same item again, and otherwise it rests at its start, paused.
- Subtitle files beside a video, paired with it as Diffractor pairs them -
  named as the video is, or with a language or "forced" after its name, as
  `Movie.srt` and `Movie.en.forced.srt` are - are offered in the streams menu
  beside the video's own subtitle streams: SubRip, WebVTT, SubStation, SAMI,
  MPL2 and MicroDVD text. As in Diffractor, English subtitles show by themselves
  where the speech is in another language, and a forced English track always.
- Diffractor's read-only previews of what is neither a photo nor a recording:
  - A Commodore 64 disk, tape, cartridge or program is listed as the C64 lists
    it, in its blue. Clicking an entry that runs, or Start under a file that
    holds just one, runs it live on lib64's emulator: its picture as large as
    the pane allows, at a whole multiple of its pixels where that gives up less
    than a fifth; its sound through the chosen audio output; the arrows and
    Space its joystick, in the port the Joystick port button names; and the rest
    of the keyboard its keys, the window's shortcuts among them, with Page Up
    RESTORE and Pause or F9 RUN/STOP. It runs until Escape or Back switches it
    off, as selecting anything else or opening a task does.
  - A SID tune plays as a sound does, and its panel shows Diffractor's tune
    information - title, author, release, chip and clock - a chip for each of
    the file's tunes to choose between, each voice's waveform, note and envelope
    with Mute and Solo, the output, the filter and the registers the tune
    writes; the tune shown plays for as long as running it finds it lasts.
  - A tracker module - MOD, XM, S3M, IT and the other formats libopenmpt reads -
    plays as a sound, with Diffractor's pattern display, each channel's level,
    and Mute and Solo.
  - Any other file shows its first megabyte as text - Markdown laid out, CSV in
    columns, code coloured - or, where it is not text, as a hex dump.
- Diffractor's keys: Enter opens a folder, shows photos, videos and sounds full
  screen - moving on to the next item there - and opens anything else in its own
  application; Space plays and pauses; Shift+Space runs a slideshow; F11 and
  Ctrl+Shift+Space toggle full screen; Escape unwinds; Shift+Enter shows the
  item in the file browser and Ctrl+Enter opens it with another application.
- Video poster thumbnails, media properties and sorting by duration.
- Static WebP reading and writing, including lossless output and transparency.
- RAW viewing when the camera's Windows codec is installed.
- Convert and Batch Rename workflows with a review before writing, collision
  choices and per-file results.
- External tools that accept multiple selected files.
- Copy and Move with sidecar companions and collision previews.
- Photo Edit with perspective correction, interactive crop handles, automatic
  document detection, a live colour histogram, before/after comparison and
  draft Undo/Redo.
- Media Edit with packet-copy trimming, sound removal, and rotation for
  supported video containers.
- Upright photo viewing and editing using the camera's orientation, with saves
  that keep the photo's metadata in every format but BMP and WebP.
- Session Undo for file tasks, with conflict checks and recovery copies.

[workflows-3.0.md](workflows-3.0.md) describes the file workflows: output
formats, cancellation, metadata handling and recovery. ImageWalker 3.0 also runs
on Linux; [known-issues.md](known-issues.md#imagewalker-30-on-linux) lists what
it lacks there.
