# Windows WSL installer

`make windows-installer` builds a small native Windows bootstrapper on Ubuntu.
It does not embed Ubuntu, HStream, DeepStream, or pretrained assets. At install
time it:

1. requests administrator approval only when machine-level WSL prerequisites
   need to be installed, while keeping the distro and launchers in the invoking
   user's account; the installer hash-verifies the exact helper bytes before
   executing them elevated, and stages the signed WSL MSI in a random
   Administrators/SYSTEM-only directory;
2. when WSL is absent or older than 2.0, silently installs Microsoft's pinned,
   verified WSL runtime; newer installed WSL 2 releases are accepted instead of
   forcing an unnecessary machine-level upgrade;
3. downloads a dated Canonical Ubuntu 24.04 AMD64 WSL root filesystem and
   verifies it against the SHA-256 digest embedded in the bootstrapper;
4. imports a dedicated per-user distribution named `HStream`;
5. downloads the versioned Ubuntu 24.04 HStream package and verifies it against
   the `SHA256SUMS` from the same GitHub Release;
6. asks the repository's Debian installer, inside the distribution, whether the
   user-selected local DeepStream package is the release and version that
   HStream package declares, and stops here when it is not;
7. before the first APT network operation, synchronizes the current user's and
   machine's valid Windows trusted roots into that distribution, excluding any
   certificates explicitly present in either Windows Disallowed store, so
   corporate TLS inspection works without disabling certificate verification;
8. installs the selected DeepStream package and HStream with that Debian
   installer, then requires HStream at the release's version and the DeepStream
   package the installed HStream declares to be installed; and
9. creates an `HStream Tools` Start-menu folder with shortcuts for the UI,
   shell, games, and output folders. This is separate from WSLg's generated
   `HStream` app folder, which WSL periodically reconciles.

The install directory is `%LOCALAPPDATA%\Programs\HStream` on a first
installation. The installer's directory page starts from the directory an
earlier installation that did not fail recorded, and takes another. The
directory holds the two scripts, the icon, the uninstaller and the licence
texts: `LICENSE.md`, `LICENSING.md`, and three texts `LICENSING.md` names, each
at the path it names it by under that directory:
`third_party\DeepStream-Yolo-LICENSE.txt`,
`third_party\DeepStream-samples-MIT.txt` and `third_party\deepstream\LICENSE`.
The last is NVIDIA's licence file for its DeepStream repository and has no
extension. It opens with NVIDIA's copyright line and a sentence that the
repository is under two licences, then the Creative Commons Attribution 4.0
text; the Apache License 2.0, under which NVIDIA publishes the DeepStream
files the application is built on, starts at its line 404. The
Debian package carries the same three beside its copyright file. The
uninstaller deletes every file the installer wrote there: the three under
`third_party` before it removes `third_party\deepstream` and then
`third_party`, and all of them before it removes the install directory, which
goes only when nothing else is in it.

## Which DeepStream release

An HStream package depends on the DeepStream release it was built against and
says so in its `Depends` field: `deepstream-9.2 (>= 9.2.0-1), deepstream-9.2
(<< 9.3~)` for v0.1.17. `dpkg-deb -f PACKAGE Depends` prints it. No source file
of the installer names a release:

- The dialog asks for a DeepStream package before the HStream package is
  downloaded, so the release it names is compiled in.
  `scripts/make_windows_installer.sh --hstream-deb FILE` reads it from the
  package the installer will download, with the bundled Debian installer's
  `--print-deepstream-requirement`, and `make publish` passes the Ubuntu 24.04
  package it has just built. FILE has to be that package: this version, amd64,
  built for Ubuntu 24.04. An installer built without it asks for the release
  the HStream package requires and names none.
- A wrong selection is refused in step 6 by the Debian installer's
  `--check-artifacts`, which reads the downloaded HStream package and the
  selected DeepStream package and changes nothing in the distribution
  (`dpkg-deb` makes and removes a temporary directory of its own). Its message
  names the release the HStream package needs and the one that was selected.
- After installation, `hstream-wsl.ps1` asks the Debian installer which
  DeepStream package the installed HStream declares and requires that package
  to be installed.

The installers of v0.1.14 through v0.1.17 were built before this. They ask for
DeepStream 9.1 and check for `deepstream-9.1`, while the Ubuntu 24.04 package
each of them downloads requires 9.2. They finish with neither package: a 9.1
package is refused by the Debian installer once Ubuntu has been prepared, and
with a 9.2 package everything installs and the last check then fails for want
of `deepstream-9.1`. An installer built from this source for one of those
releases, with that release's Ubuntu 24.04 package as below, asks for 9.2,
checks for the package the installed HStream declares, and downloads the
package that release published:

```bash
make windows-installer WINDOWS_INSTALLER_VERSION=v0.1.17 \
  WINDOWS_INSTALLER_HSTREAM_DEB=/path/to/hstream_v0.1.17_ubuntu24.04_amd64.deb
```

"Build on Ubuntu" below says when such a build is signed.

The installer and UI shortcut resolve the invoking Windows user's Videos known
folder and configure it as the dedicated Linux user's standard XDG Videos
directory. Browse therefore opens in the real Windows Videos folder, including
local redirected or OneDrive-backed locations, instead of `/home/hstream`.
The Existing game list and HStream-owned configuration remain under the managed
Linux game root by default. This keeps Linux locking and symlink behavior while
allowing source videos to stay on the Windows filesystem. An explicit
`HM_GAME_DIR` or `paths.game-root` in `~/.hstream/hstream.yaml` can still
relocate the managed game root.

The NVIDIA DeepStream package is deliberately not embedded or uploaded by the
bootstrapper. The installer validates the selected package's name, version, and
architecture before installation, but the local package is an explicitly
trusted input: Debian maintainer scripts run as root inside WSL and can access
the invoking user's mounted Windows files. Obtain it from NVIDIA and verify it
before selecting it.
Public GitHub releases download anonymously. When the release repository is
private, the installer reuses an existing GitHub CLI login only after verifying
that it can access the requested release. If authentication is still needed, it
opens GitHub's device-login page and shows and copies the one-time code. The
installer uses a pinned, checksum-verified GitHub CLI for this flow and deletes
its temporary authentication state after provisioning.

## Build on Ubuntu

Install the small cross-build toolchain once:

```bash
sudo apt-get install nsis librsvg2-bin icoutils file osslsigncode
```

Then build an installer for the highest local release tag:

```bash
make windows-installer
```

Or select the release explicitly:

```bash
make windows-installer WINDOWS_INSTALLER_VERSION=v0.2.0
```

Give it that release's Ubuntu 24.04 package and the dialog names the DeepStream
release the package declares:

```bash
make windows-installer WINDOWS_INSTALLER_VERSION=v0.2.0 \
  WINDOWS_INSTALLER_HSTREAM_DEB=/path/to/hstream_v0.2.0_ubuntu24.04_amd64.deb
```

`scripts/nsis_installer_strings.py INSTALLER.exe` prints the texts compiled
into an installer. With `--files` it prints instead the `SetOutPath`,
`CreateDirectory`, `File`, `WriteUninstaller`, `Delete` and `RMDir`
instructions as the compiler stored them, for the installer and for the
uninstaller it carries.

The output is written under `dist/windows/`. A build signs and timestamps the
installer when `WINDOWS_SIGNING_PKCS12` and `WINDOWS_SIGNING_PASSWORD_FILE` are
set, and leaves it unsigned without them. It takes them from the environment
too, so an account that exports them signs every build. Empty them for one
command to build unsigned, and `WINDOWS_SIGNING_CA_FILE` with them, which is
refused without a certificate:

```bash
WINDOWS_SIGNING_PKCS12= WINDOWS_SIGNING_PASSWORD_FILE= WINDOWS_SIGNING_CA_FILE= \
  make windows-installer WINDOWS_INSTALLER_VERSION=v0.2.0
```

Release publication requires an Authenticode code-signing certificate and its
password in separate files:

```bash
WINDOWS_SIGNING_PKCS12=/secure/hstream-code-signing.p12 \
WINDOWS_SIGNING_PASSWORD_FILE=/secure/hstream-code-signing.password \
make publish
```

The password is read from its file instead of being placed on a command line.
The builder signs and RFC 3161 timestamps the executable with `osslsigncode`,
and the publisher independently verifies the embedded signature before staging
the `.exe` beside the Debian packages and `SHA256SUMS`. Override the timestamp
service with `WINDOWS_SIGNING_TIMESTAMP_URL` when needed.

For a deliberately private or development release, a self-signed certificate
can be supplied as the explicit verification trust anchor. This verifies the
signature and timestamp without claiming that Windows trusts the publisher:

```bash
make publish \
  WINDOWS_SIGNING_PKCS12=/secure/hstream-self-signed.p12 \
  WINDOWS_SIGNING_PASSWORD_FILE=/secure/hstream-self-signed.password \
  WINDOWS_SIGNING_CA_FILE=/secure/hstream-self-signed.cert.pem
```

Do not set `WINDOWS_SIGNING_CA_FILE` for normal public releases. Windows shows
an unknown-publisher warning for a self-signed installer unless the certificate
is separately installed into the target machine's Trusted Root Certification
Authorities store and, where publisher policy requires it, Trusted Publishers.
Private-signing releases also prepend a prominent warning to the generated
GitHub release notes.

## Tests

No build host has Windows or PowerShell, so nothing below runs the installer.

- `//scripts:make_windows_installer_test` runs the builder with stand-ins for
  its tools, both ways of writing each option and the release's own `make`
  invocation, and reads the texts of both branches of the NSIS block. It also
  reads the script's file commands as text and runs them over an empty
  directory: `SetOutPath`, `CreateDirectory`, `File`, `WriteUninstaller`,
  `Delete` and `RMDir`. The installer has to write its nine files and no
  other, each from its own source, the five licence texts each under its path
  in the repository. The uninstaller's `Delete` and `RMDir` lines, run over
  that, have to leave nothing, the install directory included.

  That half reads the script one line at a time, in the order the lines are
  written, and takes a command for a line's first word. It refuses, sound or
  not: a path written with a `/`, because NSIS takes the `/` out of a
  directory's name; one of the six commands in another form than the script's
  own, `RMDir /r` among them; one inside a function or a macro; in a section,
  every line that begins with neither one of the six nor a word of the test's
  list of what the two sections hold besides them, which refuses a label in
  front of a command, a command in quotes, `!insertmacro`, `!if`, `Goto` and
  any command the list does not have; anything the uninstaller makes;
  anything the installer removes outside the Start menu; a `File` under a
  name with a directory in it. A sound macro is refused with the rest. A
  change to a line that one of the test's own cases edits ends the test by
  that case's name, and the case is then rewritten with the line.

  It does not follow everything NSIS can spell, and is not meant to: a file
  command in a function or a macro that is not its line's first word; a
  command there that is none of the six and moves or makes a file all the
  same (`Rename`, `CopyFiles`, `FileOpen`); what an `!include` brings; the
  order in which sections run and whether one runs; a line that is skipped
  when the installer runs (an `${If}` that is false, a `MessageBox` that
  jumps).

  Where `makensis`, `rsvg-convert` and `icotool` are installed the test also
  compiles the installer, reads its texts back, and compares what the
  compiler stored with the script's commands, the uninstaller's too: the
  lines that name `$INSTDIR` and the `File` lines with a bare name, in order.
  A line the compiler leaves out, or one the first half did not see, fails
  there when it is such a line, so run the test where NSIS is installed after
  a change to the script's file commands. A command with another path is on
  neither side: one under `$OUTDIR` or `$TEMP`, and the Start menu's. So a
  `Delete "$OUTDIR\LICENSING.md"` written in quotes in a function that the
  install section calls passes both halves. So does a
  `Rename "$INSTDIR\LICENSING.md" "$INSTDIR\LICENSING.txt"` there, whatever
  its path: the compiled half reads the six commands and no other. Of the
  Start menu's `Delete`, `CreateDirectory` and `RMDir` lines the first half
  holds the form: a flag, a function and a `CreateDirectory` in the
  uninstaller are refused. Neither half holds that they are there, or where.
- `//packaging/windows:hstream_wsl_test` runs `Install-HStream` from
  `hstream-wsl.ps1` under PowerShell 7 against a stand-in `wsl` that runs the
  Debian installer's own `--check-artifacts` and
  `--print-deepstream-requirement` and emulates the installation. It needs a
  `pwsh`, named by `HSTREAM_TEST_PWSH` or found on `PATH`:

  ```bash
  bazelisk test //packaging/windows:hstream_wsl_test \
    --test_env=HSTREAM_TEST_PWSH=/path/to/pwsh --test_output=all
  ```

  Without one it compares the script's statements with the ones those cases
  ran, prints `SKIPPING` and passes. That comparison is a pin of text. It
  fails on any edit of the statements it names, a harmless one included. It
  does not see an edit inside the functions they call (`Invoke-Checked`,
  `Get-WslPackageState`), a line added beside them (a `return` put before the
  lookup of the installed DeepStream skips it), or a script that no longer
  parses; only the PowerShell cases see those, so run them after a change to
  `hstream-wsl.ps1`. Neither sees an edit in what the cases replace or never
  run: the downloads, the preparation of Ubuntu, the lines that dispatch
  `-Action`.
  PowerShell 7 on Linux is not Windows PowerShell 5.1: the run shows the order
  of the calls and what the script makes of the helper's answers, not how 5.1
  passes arguments to `wsl.exe` or what it does with the helper's stderr.
- `//scripts:test_scratch_directory_test` checks what those two tests and
  `//scripts:deploy_test` remove. Each makes a directory with
  `mktemp -d` and removes it when it ends. With uutils coreutils, which Ubuntu
  26.04 has, `readlink -f` of an empty name is the current directory, so a
  test that resolved the name before it looked at it removed the directory it
  was started in wherever `mktemp` made nothing. The test reads how each of
  the three takes and removes its directory, and asks the two functions they
  do it with, given a `mktemp` and a `readlink` that answer wrongly in one way
  at a time. It then starts each of the three from a directory that holds a
  marker, with a `TMPDIR` that does not exist and with its own `mktemp` or
  `readlink` answering wrongly: each has to fail and leave the marker, and
  where its own `mktemp` or `readlink` is wrong to end with its own message.
  That last part needs `dpkg-deb` and `dpkg-query`: without them none of the
  three reaches the lines that make its own directory.

## Releasing without every platform

`make publish EXCLUDE=jetson` publishes a release without the Jetson package,
for when that hardware or its toolchain is unavailable. `EXCLUDE` takes a
comma- or space-separated list of `ubuntu24`, `ubuntu26`, `jetson`, and
`windows`; `make publish-dry-run EXCLUDE=...` shows the reduced artifact list
first. An excluded platform's tools are not required, so `EXCLUDE=windows`
publishes without NSIS, `osslsigncode`, or the signing certificate, and
excluding `jetson` also drops the Hugin and VIGRA corresponding-source
archives, which accompany only the Jetson binaries. The release notes name the
missing targets so the gap does not read as a failed upload.

The Windows installer downloads `hstream_<tag>_ubuntu24.04_amd64.deb` from its
own release, so `EXCLUDE=ubuntu24` is rejected unless `windows` is excluded
too.

## Runtime requirements

- Windows 11 with hardware virtualization and WSL 2 support.
- WSLg for the Qt UI.
- An NVIDIA Windows driver that exposes CUDA to WSL at
  `/usr/lib/wsl/lib/libcuda.so.1`.
- The local AMD64 DeepStream package in the release and version range the
  HStream package declares: `deepstream-9.2` at `>= 9.2.0-1` and `<< 9.3~` for
  v0.1.17. Debian revision suffixes are not required.

The installer never installs a Linux display driver. A small dependency marker
inside the dedicated distro tells APT that the Windows-projected WSL CUDA driver
satisfies HStream's `libcuda.so.1` dependency.

The installer refuses to reuse or unregister an existing WSL distribution named
`HStream` unless it can verify installer ownership. The primary proof is a
marker written inside the distro at import time. A pending import transaction
records a random, per-import WSL directory before it is created so a failed
import can be safely removed before retry. If execution stops just after WSL
registers it, that random path safely identifies the registration whose GUID
must be bound on the next run. After registration, the transaction and durable
record under `%LOCALAPPDATA%\HStream` are bound to the Lxss registration GUID as
well as its name and base path. This lets the uninstaller verify the same
registration even when the distro is damaged and cannot boot to expose its
in-distro marker, without accepting a later distro that reuses its name/path.

Uninstall removes the Windows launcher by default. Removing the dedicated WSL
distribution is a separate, explicit confirmation because it permanently
deletes the distro's games, configuration, and output. If WSL cannot unregister
the distro, uninstall stops and retains its normal retry entry and helper files.
