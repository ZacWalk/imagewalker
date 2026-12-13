ImageWalker Legacy Collection
=============================

Setup installs four editions side by side for the current user and chooses x86
or x64 for this PC. Open Start > ImageWalker Legacy Collection and select the
edition you want.

For a portable ZIP, extract the whole archive into a writable folder.
imagewalker-legacy-portable.zip holds the 64-bit builds, and
imagewalker-legacy-portable-x86.zip the 32-bit ones. Run any of these:

  imagewalker10.exe  ImageWalker 1.0 (1998): read-only thumbnail browser
  imagewalker20.exe  ImageWalker 2.0 (2001): descriptions and print preview
  imagewalker22.exe  ImageWalker 2.2 (2003): Favourites and Print mode
  imagewalker23.exe  ImageWalker 2.3 (2006): tagging and EXIF auto-rotation

Use the collection on Windows 10 or 11. It does not include every historical
feature; for example, slide shows, Compare mode and Web galleries are not
included. Press F1 in each application to open its guide. ImageWalker 3.0 is a
separate download at https://imagewalker.com/.

Report problems at https://github.com/ZacWalk/imagewalker/issues.

Settings and logs are kept beside the executable. Setup installs for the
current user without elevation. It updates an ImageWalker Collection install
in place and removes that collection's ImageWalker 3.0, whose settings the
ImageWalker 3.0 setup takes over. Uninstall removes program files and
shortcuts, but leaves settings and logs in the install folder.

Close all ImageWalker editions before updating or uninstalling. If either
operation reports a blocked path before it starts, the existing installation
is unchanged. Close any program using that path or restore write access,
then retry.

Source and redistribution
-------------------------

ImageWalker's source code is at https://github.com/ZacWalk/imagewalker.
Use the release's tag, legacy- followed by its version, and follow
docs/build.md for the build instructions and pinned dependencies. ImageWalker
is MIT licensed; libdesktop and libfiles are MPL 2.0. libfiles' IPTC table and
EXIF presentation code retain LGPL 2.1 or later.
The source and build instructions allow you to rebuild and relink with modified
libraries. You may modify these files for your own use and reverse engineer the
program to debug those modifications. See Licenses for the full texts.

The JPEG transform code uses software of the Independent JPEG Group.
The English dictionaries are from the MySpell era. The US wordlist draws
on Kevin Atkinson's Aspell/Pspell list (LGPL); its affix rules derive from
Geoff Kuenning's Ispell. The British dictionary credits David Bartlett and
Andrew Brown and its affix file states LGPL. Dictionary source is included
in the distribution and in the ImageWalker source under exe/dic.
