# Deployment

ImageWalker ships as two products, each with signed setups and a portable ZIP of
each architecture, published as
[GitHub releases](https://github.com/ZacWalk/imagewalker/releases) that
[imagewalker.com](https://imagewalker.com/) links to. This document takes a
release from its version number to the live site, and describes how installs
update.

| Product | Editions | Version | Tag | Files |
|---|---|---|---|---|
| ImageWalker 3.0 | 3.0 | `IW30_VERSION` in `src30/CMakeLists.txt`, which its version resource and About box show | `v3.0.0.8` | 64-bit: `imagewalker-3.0-setup.exe`, `imagewalker-3.0-portable.zip`; 32-bit: `imagewalker-3.0-setup-x86.exe`, `imagewalker-3.0-portable-x86.zip` |
| ImageWalker Legacy Collection | 1.0, 2.0, 2.2 and 2.3 | A year and month, such as `2026.12`, given when packaging; the editions keep their own versions | `legacy-2026.12` | `imagewalker-legacy-setup.exe`, with both builds; 64-bit: `imagewalker-legacy-portable.zip`; 32-bit: `imagewalker-legacy-portable-x86.zip` |

The 64-bit files keep the names of the setups and ZIPs that carried both builds,
which ImageWalker 3.0.0.9 and earlier update from, and the 32-bit files end in
`-x86`. ImageWalker 3.0 also ships a Debian package for Linux amd64. The Legacy
Collection is Windows-only.

Release 3.0 whenever it changes, and the Legacy Collection only when 1.0 to 2.3,
or the libraries they link, change - a codec fix, say. Give every release a new
version: never replace a published file or move a tag.

## What you need

- The Windows toolchain in [build.md](build.md#toolchain), with Visual Studio's
  x86 and x64 C++ tools and ATL.
- NSIS 3.08 or later in `%ProgramFiles(x86)%\NSIS`, and the Windows SDK's
  SignTool.
- The current code-signing certificate in the current user's Personal store,
  with its signing service connected: the Certum certificate's key is held by
  SimplySign, so sign in to SimplySign Desktop before packaging.
  `Get-ChildItem Cert:\CurrentUser\My -CodeSigningCert` lists the thumbprints.
- The GitHub CLI, signed in with push rights to
  [ZacWalk/imagewalker](https://github.com/ZacWalk/imagewalker).
- For the site, a checkout of
  [imagewalker-site](https://github.com/ZacWalk/imagewalker-site) with its
  `.venv`, and the Google Cloud CLI signed in to an account that can deploy the
  `imagewalker-site` App Engine project.

## Release steps

1. [Prepare the commit](#prepare-the-commit).
2. [Package](#package) both products.
3. [Test the packages](#test-the-packages).
4. [Publish the GitHub releases](#publish-the-github-releases).
5. [Update imagewalker.com](#update-imagewalkercom).

### Prepare the commit

For a 3.0 release, raise `IW30_VERSION` in `src30/CMakeLists.txt` in a commit of
its own. Validate as [AGENTS.md](../AGENTS.md#validation) says:
`.\dd.ps1 test -L headless`, `.\dd.ps1 check-help` and, for a change
to 3.0, the Linux presets ([build.md](build.md#linux)). Under WSL, run the Linux
tests from a checkout in the Linux file system: on `/mnt/c` the 3.0 Undo
self-tests fail, because Windows drives mounted there do not keep Linux's
rename and file-identity behaviour.

Push the commit and wait for the Windows validation workflow to pass on it. A
signed package refuses uncommitted changes and a commit that is not on GitHub,
because each release's tag names its exact source.

### Package

Connect the signing service, then:

```powershell
.\dd.ps1 package -LegacyVersion 2026.12 -CertificateThumbprint <publisher-thumbprint>
```

`package` runs `tools\package-release.ps1`. It builds both architectures in
`build\shipping-x64` and `build\shipping-x86` from the published dependency
pins, never a sibling checkout, and runs their headless tests. It checks each
executable's architecture and version resource, copies each product's binaries,
notices and Readme into its payload - the dictionaries for the Legacy
Collection, the tools file for 3.0 - and signs the executables. It builds the
setups from `Setup\ImageWalker.nsi` - one for each build of 3.0, given its
`ARCH`, and the Legacy Collection's one, carrying both - signing each
uninstaller as it is built, signs the setups, and writes a ZIP of each build,
`SHA256SUMS.txt` and `imagewalker-release.json`, which records the version,
tag, commit, dependency pins and each file's size and SHA-256. The setups show
the four squares `tools\generate_icon.py` draws: the application's icon, rows of
photographs over the squares on the welcome and finish pages, and the squares in
the other pages' header (`Setup\installer-*.bmp`).

```text
out\release-<time>\
  3.0\      imagewalker-3.0-setup.exe, imagewalker-3.0-setup-x86.exe, imagewalker-3.0-portable.zip,
            imagewalker-3.0-portable-x86.zip, SHA256SUMS.txt, imagewalker-release.json
  legacy\   imagewalker-legacy-setup.exe, imagewalker-legacy-portable.zip, imagewalker-legacy-portable-x86.zip,
            SHA256SUMS.txt, imagewalker-release.json
  payload\  what the setups and ZIPs are made from
```

`-DryRun` reports the commit, versions, tags and files without building.
`-Unsigned` packages any tree without signing, to test a setup change;
`publish` refuses the result. `-OutputDirectory` and `-Jobs` choose where the
package goes and how many builds run at once.

On Linux, build the published pins and run the headless gate before producing the Debian package:

```sh
cmake --preset linux-release -DDD_SIBLINGS=OFF
cmake --build --preset linux-release
ctest --preset linux-release -L headless --no-tests=error
cpack --config build/linux-release/CPackConfig.cmake -G DEB
```

Attach `imagewalker_<version>_amd64.deb` to the 3.0 release alongside the Windows files.
The launcher uses `$XDG_CONFIG_HOME/imagewalker` (or `~/.config/imagewalker`) for settings,
leaving the system-installed application files read-only.

### Test the packages

- Check that every executable, every setup and each installed `Uninstall.exe`
  carry a valid, timestamped publisher signature.
- Clean-install, and update over the previous release, on Windows 10 and 11.
  Update a 3.0.0.7 Collection install with the two setups run in each order, and
  run the Collection's own uninstaller after only the 3.0 setup. Use a native
  32-bit Windows 10 machine or VM for the 32-bit 3.0 setup and the Legacy
  Collection setup's x86 branch, and check that each 3.0 setup, run on the other
  Windows, names the other setup, offers imagewalker.com and changes nothing.
- Launch every Start shortcut and verify its About version, F1 topics and
  settings persistence. Exercise browse, zoom and fullscreen in 1.0,
  descriptions and print preview in 2.x, tagging and metadata in 2.3, and video
  and audio, Edit, Convert, and Rename with Undo on expendable copies in 3.0.
- Run a setup while an edition is open: it must name the blocked path and change
  nothing.
- Uninstall, and confirm that the shortcuts and the uninstall entry go and the
  settings stay.
- Extract each ZIP to a writable path with spaces and run it: each holds one
  build, with its files at the top level.
- Check Windows N separately if advertising its media support.

### Publish the GitHub releases

```powershell
.\dd.ps1 publish -PackageDirectory out\release-<time>\legacy -NotesFile <legacy-changes.md>
.\dd.ps1 publish -PackageDirectory out\release-<time>\3.0 -NotesFile <changes.md>
```

`publish` runs `tools\publish-release.ps1`. It refuses an unsigned package, a
file that does not match its manifest, a commit that is not on GitHub and a tag
that already exists. It tags the package's commit and publishes the release
with the setups, the ZIPs, `SHA256SUMS.txt` and `imagewalker-release.json`. The
notes start with the `-NotesFile` file - what changed, and what to know before
upgrading - and go on to the downloads and the source: the commit, each
dependency pin and the build instructions. ImageWalker 3.0 becomes the latest
release; the Legacy Collection never does. `-DryRun` prints the `gh` command
and the notes.

The tags run the validation workflow again. Download each file from its release
and compare it with `SHA256SUMS.txt`.

### Update imagewalker.com

In the imagewalker-site checkout:

```powershell
.\tools\sync-releases.ps1
.\.venv\Scripts\python.exe -m unittest discover -s test -q
git commit -m "<message>" web/releases.json
git push
.\dd.ps1 deploy
```

`sync-releases.ps1` writes `web/releases.json` from each product's latest
published release, or from `-Tag30` and `-LegacyTag`, after checking that each
release holds the files its manifest names, at their sizes. The site never hosts
a setup or ZIP: the page links each file as `/download/<name>`, which redirects
to the current release's copy, as do `/imagewalker-3.0-setup.exe` and
`/imagewalker-3.0-setup-x86.exe`, which ImageWalker 3.0's update check fetches,
and links to the Collection's old downloads, `/static/collection/...`, redirect
to the ImageWalker 3.0 download at the top of the page.

`.\dd.ps1 deploy` deploys `web` to the `imagewalker-site` App Engine project,
whichever project gcloud has selected, and moves all traffic to it. Check that
the live page shows both versions and that each `/download/` link reaches
GitHub. To undo a deploy, send the traffic back to the previous version:

```powershell
gcloud app versions list --project imagewalker-site
gcloud app services set-traffic default --splits <version>=1 --project imagewalker-site
```

## How installs update

Each setup installs for the current user, without elevation, into
`%LOCALAPPDATA%\Programs\<product>`, and adds Start shortcuts: ImageWalker 3.0
at the top of Start, and the Legacy Collection's four editions in a folder of
their own. A 3.0 setup installs its one build on its own Windows alone, and on
the other names the setup that Windows takes, offering imagewalker.com; the
Legacy Collection's setup picks the build for the PC's architecture. The
uninstall entries are `ImageWalker30` and `ImageWalkerCollection` under
`HKCU\Software\Microsoft\Windows\CurrentVersion\Uninstall`.

- ImageWalker 3.0's update check downloads the setup for the Windows it runs
  on. 3.0.0.9 and earlier know only `imagewalker-3.0-setup.exe`, the 64-bit
  setup, which on 32-bit Windows names the other.
- A newer setup updates an install in place. Setup and uninstall first check
  every path they manage, and stop without changing anything at a running
  edition, a read-only file or a link; they do not roll back a later I/O
  failure. Close every edition before updating.
- Settings, logs, 3.0's tools file and its undo history sit beside the
  executable, and updates and uninstall leave them. The 3.0 setup installs the
  default tools file only where there is none.
- The ImageWalker Collection, 3.0.0.0 to 3.0.0.7, installed all five editions in
  one folder. The Legacy Collection keeps its uninstall entry, so its setup
  updates such an install in place, keeping the settings of 1.0 to 2.3, and
  removes the Collection's 3.0 and its Start folder. The 3.0 setup moves 3.0's
  settings, tools file and undo history from that folder into its own and
  removes the Collection's 3.0 and its shortcut. Either order gives the same
  result, and the Collection's uninstaller still works after the 3.0 setup.
- `/S` installs silently. `"<install folder>\Uninstall.exe" /S` uninstalls
  silently; it copies itself to `%TEMP%` and returns before it finishes.

The editions are portable: a copy needs only the chosen executables, with the
dictionaries in `exe\dic` for 2.x and the optional `imagewalker30-tools.json`
for 3.0, together in a writable folder. Each executable carries its help, and
nothing needs installing, registering or elevation. A portable copy updates by
replacing its executables; the settings beside them carry over.

## Licences and source

Each package's `Licenses` folder holds the notices for what its editions link,
and its Readme names them:

| Package | Notices |
|---|---|
| Both | ImageWalker (MIT); libdesktop and libfiles (MPL 2.0); the LGPL 2.1 of libfiles' IPTC and EXIF code; giflib, libjpeg-turbo with the IJG's notice, libpng, libtiff, libwebp with its patent grant, RapidJSON and zlib-ng |
| ImageWalker 3.0 | `FFmpeg.txt`, which the package script writes with FFmpeg's attribution, revision, source download and configuration; libopenmpt (BSD-3-Clause); lib64 (MIT); the Fluent UI System Icons (MIT) |
| Legacy Collection | WTL (MS-PL), the colour button, RSA's MD5, Hunspell and MySpell |

When a release links a new library, add its notice to
`tools\package-release.ps1` and check the lists against the shipping tree's
`_deps`. FFmpeg is statically linked under the LGPL 2.1 or later: a distributed
3.0 binary carries FFmpeg's attribution, its licence, where to get the
corresponding source, and the instructions to relink it with a modified FFmpeg
([FFmpeg's legal guidance](https://ffmpeg.org/legal.html)). The release's tag
holds ImageWalker's source, these instructions and the dependency pins, which
give the corresponding source of everything it links;
[build.md](build.md#dependencies) describes relinking with a modified library,
and the [README](../README.md#licence) states the obligations.

## Supported Windows

Advertise both products for Windows 10 and 11 on x86/x64, as the OS's
architecture supports. The 1.0 and 2.x targets use Windows 7-era SDK
declarations and a 6.01 subsystem header, but that proves no OS compatibility:
the [v145 toolset](https://learn.microsoft.com/en-us/cpp/overview/what-s-new-for-msvc?view=msvc-180)
does not target Windows 7, 8 or 8.1, and its x86 legacy builds import
`GetSystemTimePreciseAsFileTime`, which Windows 7 lacks. ImageWalker 3.0 is a
modern Windows build. A Windows 7 edition would need a separate v143 toolchain
investigation and tests on Windows 7 SP1 (both architectures, including signed
setup, browsing and Help); do not infer support from the manifest or linker
switches.

## Retired downloads

Never publish these again:

- The ImageWalker Collection, 3.0.0.0 to 3.0.0.7, which has no tag and whose
  source cannot be identified. Links to its downloads redirect to the site's
  Downloads section.
- The original 2.01, 2.20 and 2.31 installers. A site test checks that
  imagewalker.com does not serve them.
