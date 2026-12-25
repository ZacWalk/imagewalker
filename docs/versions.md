# Versions

What the five releases show in their About boxes, the keys each answers, how each selects and drags items, and what
a selection displays. The [README](../README.md) lists the releases, [features.md](features.md) what each offers, and
[design.md](design.md) how they are built.

## About boxes

- **1.0** shows "ImageWalker 1.0 - released 1998", the build ("64-bit build of" or "32-bit build of", and its date), a
  line saying what the first release holds and leaves out, and a link to its theme song.
- **2.0, 2.2 and 2.3** each show the release's name with "released" and its year (2001, 2003 or 2006), the copyright,
  the release's first sentence, a line saying it is free software, the build (64-bit or 32-bit) and its date, and links
  to www.ImageWalker.com, the source on GitHub and the theme song.
- **3.0** shows its logo beside "ImageWalker 3.0" and the release version. Right-aligned About and Links headings
  separate the description and copyright from the website and theme song links. Close dismisses the dialog.

The Legacy Collection's setup has a version of its own, its year and month ([deployment.md](deployment.md)); the
editions it installs keep theirs.

| Release | Theme song |
| --- | --- |
| 1.0 | "It's Like That" by Run-DMC vs. Jason Nevins |
| 2.0 | "It Wasn't Me" by Shaggy |
| 2.2 | "Where Is the Love?" by The Black Eyed Peas |
| 2.3 | "Crazy" by Gnarls Barkley |
| 3.0 | "Ordinary" by Alex Warren |

## Keys

2.0, 2.2 and 2.3 share one accelerator table. An address bar, a text field, a dialog or an open menu takes its keys
first, and a dash means the release has no key for the command. On macOS, 3.0's items take Cmd for Ctrl. Diffractor's
keys are in [its product design](../../diffractor/docs/product.md).

| Key | 1.0 | 2.0, 2.2 and 2.3 | 3.0 |
| --- | --- | --- | --- |
| Enter | open the focused folder (resolving links) or show the focused picture full screen; in full screen, the next photo | open the focused item: browse a folder, show a picture (not a link) full screen, or open another file with its default verb; in full screen, the next image | outside a task: with nothing selected, select the next item for preview only; one folder: open it; a folder among several: nothing; only photos, videos and sounds: full screen, or the next item when full screen; anything else: the Open with chooser |
| Space | in the list, toggle the focused item; elsewhere, the next photo | in the items, toggle the focused item; elsewhere, the next image | play or pause, or stop a slideshow |
| Ctrl+Space | toggle the focused item (not in full screen) | in the items, toggle the focused item | toggle the focused item |
| Shift+Space | - | - | a slideshow |
| F11, Ctrl+Shift+Space | full screen | full screen | full screen |
| Escape | with the list focused and a selection or a capture: cancel a press or marquee, else clear the selection; otherwise one step back: end a pan, end a split drag, return a zoom to Fit (full screen or the picture focused), leave full screen | with the folder pane focused and a selection or a capture: cancel or clear; otherwise leave full screen, else the view's own step, else return to Normal | cancel a drag or take one step back (below the table) without clearing the item selection |
| Ctrl+F4 | the same step back, else close the window | the same, else close the window (not while a menu is open) | the same step back, else close the task or, outside a task, quit |
| Arrows | in the list: move and select (Shift extends, Ctrl moves the focus only); in full screen: pan a picture that can pan, else Left and Right step through the photos | in the folder pane: move and select; over the picture: Left and Up the previous image, Right and Down the next | in the items: move and select; full screen, without Alt: Left and Right select the previous or next item, wrapping (Ctrl toggles, Shift extends); over a zoomed picture: pan |
| Home, End | in the list: the first or last item | in the pane: the first or last item; over the picture: the first or last image | in the items: the first or last item; full screen: the first or last item; over a zoomed picture: its left or right edge |
| Page Up, Page Down | in the list: a page | in the pane: a page; over the picture: the previous or next image | in the items: the first item of the previous or next group (with Ctrl or Shift, a page); over a zoomed picture: the previous or next photo, video or sound |
| Alt+Left, Alt+Right | back, forward | back, forward | back, forward |
| Backspace | back (Alt+Backspace too) | back | back (outside a task) |
| Alt+Up | parent | parent | parent |
| Ctrl+P | parent | Print | - |
| Ctrl+Shift+P | - | the Print view | - |
| Ctrl+O | - | open a file | open a file |
| Ctrl+Shift+O | - | open the containing folder | - |
| Ctrl+Enter | - | Open with | Open with |
| Shift+Enter | - | - | show in the file browser |
| Ctrl+Shift+Enter | - | Properties | - |
| Alt+Enter | - | save, in Edit | save, in Edit |
| Ctrl+A | select all | select all | select all |
| Ctrl+I | - | select all images | - |
| Ctrl+D | invert the selection | invert the selection | invert the selection |
| Ctrl+U | - | - | select nothing |
| Ctrl+C | copy (Ctrl+Insert too) | copy (Ctrl+Insert too) | copy |
| Ctrl+X, Ctrl+V | - | cut, paste (Shift+Delete, Shift+Insert too) | cut, paste |
| Delete | - | to the Recycle Bin | to the Recycle Bin or the Trash |
| Ctrl+Shift+C, Ctrl+Shift+X | - | Copy To, Move To | copy to folder, move to folder |
| F2 | - | rename | rename one item in a dialog; with several selected, the Rename task |
| Ctrl+Shift+R | - | - | the Rename task |
| Ctrl+N | - | a new folder | - |
| F1 | help | help | the user guide |
| F5 | refresh | refresh | refresh |
| F3, Ctrl+F | - | Search | - |
| Shift+F4 | - | Folders (Ctrl+Shift+F too) | the folder tree |
| F6 | - | Options | Options |
| F7 | - | - | mute |
| E | - | Edit, over the picture; F12 and Ctrl+Shift+E anywhere | Edit the photo, video or sound |
| Z | Fit or 100% | toggle the scale, over the picture | toggle Fit, over a picture |
| Ctrl+0 | - | - | Fit or actual size |
| Ctrl+1 | - | - | actual size |
| Ctrl+Plus, Ctrl+Minus | - | - | zoom in, zoom out |
| P | - | - | pin the focused item for comparison |
| C | - | - | split compare |
| K, Shift+K | - | - | every kind, or the focused item's kind, between details and thumbnails |
| Ctrl+F8 | - | Convert Images | Convert or Resize |
| Ctrl+L, Ctrl+R | - | rotate left, rotate right | - |
| Ctrl+K | - | Reset Crop | - |
| Ctrl+B | - | compare before and after | - |
| Ctrl+Shift+D | - | Metadata | - |
| Ctrl+Shift+N | - | Normal | - |
| Ctrl+S, Ctrl+Shift+S | - | save, save as | save, save as, in Edit |
| Ctrl+Z | - | undo the image edit | undo the Edit draft or, outside a task, the latest file task |
| Ctrl+Y | - | - | redo, in Photo Edit |
| Pause, -, + | - | pause an animation, step its frames | - |

Escape never quits.

**3.0's step back.** Outside a task, Escape and Ctrl+F4 take the view's own step. The items' steps, in order: clear a
text selection, end a quick zoom, stop a slideshow, end split compare, return a zoom to Fit, leave full screen, unpin,
stop a Commodore 64, pause what plays. Failing those, they leave full screen, then take the items' step. In a task
(Convert, Rename, Edit, Media Edit) they leave full screen first, else take the task's step: Convert and Rename clear
their list's state, else close; Edit ends a drag, else turns off the result preview. With no step left in Edit,
Escape and Ctrl+F4 both request Close, asking about unsaved changes before returning focus to Items.
Escape works from task text fields too, after any open suggestion list closes.

**3.0's other keys.** Alt+F opens "Settings and more". A running Commodore 64 takes the keys it maps first; Escape and
Alt combinations stay with ImageWalker. In Edit, Alt+Left and Alt+Right save, then step to the previous or next item.
Photo Edit steps on plain Left and Right too, and redoes on Ctrl+Shift+Z. Media Edit undoes on Ctrl+Shift+Z, plays on
Space, mutes on F7, trims the start and the end on I and O, and steps 5 seconds on Left, Right, `,` and `.`.

**2.x's other keys.** In the items, a letter or digit without Ctrl jumps to the next name that starts with it,
wrapping; 1.0 has no such jump. In Edit, the arrows move the crop, by 10 pixels with Ctrl, and Shift resizes it.

## Item selection and dragging

The three generations select alike:

- A click selects on release. A plain click selects that item alone. A plain click on blank space clears the
  selection in 1.0 and 2.x. In 3.0, blank clicks and marquees enclosing no items preserve the selection and anchor.
- Ctrl-click toggles the item and makes it the anchor. Shift-click selects the range from the anchor, clearing the
  rest unless Ctrl is held too.
- The keys move the focus and select the item it lands on; Shift extends the range, and Ctrl moves the focus alone.
- Checkboxes show while more than one item is selected. A press on one toggles its item and starts no gesture.
- A move of 5 pixels from a selected item, with neither Ctrl nor Shift held, drags the selection out; any other press
  draws a marquee. The pixels are the window's in 1.0 and 2.x (`ITEMS_DRAG_PX`, `PANE_DRAG_PX`) and
  device-independent in 3.0 (libdesktop's `GALLERY_DRAG_PX`).
- The keys held at the press choose the marquee's mode: Shift adds, Ctrl toggles, neither replaces; in 3.0, Shift
  wins over Ctrl. Highlights follow the marquee, the preview changes on release, and the list scrolls while the
  marquee is near an edge (within 40 pixels in 1.0 and 2.x). Escape cancels the marquee and restores the earlier
  selection.

What a drag carries out, and what takes a drop:

- **1.0** drags the selection to the shell as a copy alone, with a badge naming one item or counting several.
- **2.x** drags the selection out allowing a copy, a move or a link, with the same badge. Its items pane and folder
  tree pass drops to the shell's own targets, and its picture pane takes a dropped bitmap.
- **3.0** shows no badge. A drop on a folder tile or in the folder tree runs Copy or Move to folder, with its choice
  on collisions and its Undo ([workflows-3.0.md](workflows-3.0.md)); Shift moves a drag from the window itself that
  offers a move, and otherwise the drop copies. The drop is refused while a file operation or task runs, onto a
  dragged item itself, into its own descendant, and onto its own parent. Files dropped anywhere else on the window
  are copied into the current folder under unused names, outside Undo, and are refused while a task is open.

## What the selection displays

| Release | Nothing or one | Two | More |
| --- | --- | --- | --- |
| 1.0 | nothing clears the preview; one item shows its picture or its name | a collage | a collage of up to 24 cells, captioned with the count selected, their size, and "showing N" when fewer are drawn |
| 2.x | fewer than two leave the pane's picture, ending a collage; moving the focus to a picture loads it | Compare when both are images; otherwise a collage | a collage of up to 24 cells (`IW_PANE_MAX_CELLS`), captioned with the counts of images and files, their size, and "showing N" when there are more items than cells |
| 3.0 | a photo shows the photo; a video or sound, the player; a folder, the folder; a document or other file, the file | two photos, two videos or two sounds compare; otherwise a summary | a summary and, when no folder is selected, a collage of up to 24 cells (`IW3_MAX_COLLAGE_CELLS`) |

In 3.0, P pins the focused item and selects it. The pinned item takes the first place in a comparison, and the pin is
cleared when its item is unselected or leaves the listing.

## Where this lives

- `../src10/`: `iw_items.c` and `iw_selection.c` (the list, its selection and its drag), `iw_frame.c` (the keys and
  the About box), `ImageWalker.rc` (the accelerators), `iw_legacy_drag_badge.h`.
- `../src2x/`: `iw_folder_pane.c` and `iw_folder.c` (the items pane and its selection), `iw_keys.c` (the order keys
  are taken in), `iw_image_pane.c` (the picture pane, Compare and the collage), `iw_com_drop.c` (dragging out),
  `iw_dlg_about.c`, `res/` (each release's accelerators, menus and strings).
- `../src30/`: `app.c` (Enter, Escape and the About box), `app_commands.c` (the commands and their keys),
  `app_files.c` (drops), `view_items.c` and `view_items_media.c` (the items, full screen and zoom), `view_edit.c`,
  `model.c` (`iw3_display_choose`, `iw3_display_enter_action`).
- `../../libdesktop/src/ui/controls/items.c`: 3.0's click, marquee and drag rules.
