ImageWalker 3.0
===============

Setup installs ImageWalker 3.0 for the current user: imagewalker-3.0-setup.exe
on 64-bit Windows, imagewalker-3.0-setup-x86.exe on 32-bit Windows. Open
Start > ImageWalker 3.0.

For a portable ZIP, extract the whole archive into a writable folder and run
imagewalker30.exe. imagewalker-3.0-portable.zip holds the 64-bit build, and
imagewalker-3.0-portable-x86.zip the 32-bit one.

ImageWalker 3.0 (2026) browses and edits photos, plays and trims video and
audio, and converts, resizes and renames files. Use it on Windows 10 or 11, and
press F1 to open its guide. On Windows N, video and audio playback may require
the Windows Media Feature Pack. ImageWalker 1.0 to 2.3 are a separate download,
the ImageWalker Legacy Collection, at https://imagewalker.com/.

Report problems at https://github.com/ZacWalk/imagewalker/issues.

Settings, logs, the tools configuration and recovery files are kept beside the
executable. Setup installs for the current user without elevation, and moves
these files from an ImageWalker Collection install into its own folder.
Uninstall removes the program files and the shortcut, but leaves settings,
logs, the tools configuration and recovery files in the install folder.

Close ImageWalker 3.0 before updating or uninstalling. If either operation
reports a blocked path before it starts, the existing installation is
unchanged. Close any program using that path or restore write access, then
retry.

Source and redistribution
-------------------------

ImageWalker's source code is at https://github.com/ZacWalk/imagewalker.
Use the release's tag, v followed by its version, and follow docs/build.md for
the build instructions and pinned dependencies. ImageWalker is MIT licensed;
libdesktop and libfiles are MPL 2.0, and libfiles' IPTC table code retains
LGPL 2.1 or later.

This software uses code of FFmpeg licensed under the LGPL 2.1 or later;
Licenses\FFmpeg.txt names the revision, where to download its source and how
it was configured. The source and build instructions allow you to rebuild and
relink with modified libraries. You may modify these files for your own use
and reverse engineer the program to debug those modifications. See Licenses
for the full texts.

ImageWalker 3.0 also includes libopenmpt (BSD-3-Clause), the Fluent UI System
Icons (MIT) and lib64 (MIT), whose Commodore 64 ROM images belong to their
copyright holders. The JPEG code uses software of the Independent JPEG Group.
