#!/usr/bin/env bash
# shellcheck disable=SC2016 # The $ and ${} in single quotes are PowerShell's and NSIS's own.
# The Windows/WSL installer asks for a DeepStream package before it has
# downloaded the HStream package that states which one.  So its build is told:
# make_windows_installer.sh --hstream-deb reads the release from the package
# the installer will download, and the installer's texts name it.  This holds
# that reading, the texts, the way the release hands the package over, and
# that nothing a user is shown names a release of its own.  It also holds the
# files the installer writes, the licence texts among them, and that its
# uninstaller leaves none of them.
# //packaging/windows:hstream_wsl_test holds what the installer's PowerShell
# script does with the package.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
NSIS_SCRIPT="${SCRIPT_DIR}/../packaging/windows/HStreamWslInstaller.nsi"
POWERSHELL_SCRIPT="${SCRIPT_DIR}/../packaging/windows/hstream-wsl.ps1"
HELPER="${SCRIPT_DIR}/install_deb.sh"
BUILDER="${SCRIPT_DIR}/make_windows_installer.sh"

fail() {
  echo "FAIL: $*" >&2
  exit 1
}

expect_equal() {
  local actual="$1"
  local expected="$2"
  local label="$3"
  [[ "${actual}" == "${expected}" ]] || fail "${label}: expected '${expected}', got '${actual}'"
}

# scratch_directory: makes a directory of this test's own with mktemp -d and
# names it in scratch_made, resolved as readlink -f gives it.  It fails and
# names nothing unless what mktemp printed is a directory named tmp.* in
# ${TMPDIR:-/tmp} that is no link and shows nothing in it, and readlink -f
# gives that same directory back by an absolute name.  A test removes what
# this names when it ends, and with uutils coreutils readlink -f of an empty
# name is the current directory.
scratch_directory() {
  local made resolved same=1
  made="$(mktemp -d)" || return 1
  [[ "${made}" == */* ]] || return 1
  [[ "${made##*/}" == tmp.?* ]] || return 1
  [[ -d "${made}" ]] || return 1
  [[ ! -L "${made}" ]] || return 1
  [[ "${made%/*}" -ef "${TMPDIR:-/tmp}" ]] || return 1
  [[ -z "$(shopt -s nullglob dotglob && printf '%s' "${made}"/*)" ]] || return 1
  resolved="$(readlink -f -- "${made}")" || same=0
  [[ "${resolved}" == /* ]] || same=0
  [[ "${resolved}" -ef "${made}" ]] || same=0
  if [[ "${same}" -eq 0 ]]; then
    # What mktemp made is new and empty: it goes, and nothing is named.
    rmdir -- "${made}"
    return 1
  fi
  scratch_made="${resolved}"
}

# remove_scratch_directory DIRECTORY: removes what bears the name that
# scratch_directory recorded in this run, when DIRECTORY is that directory by
# whatever name and it is a directory and no link.  It never removes the
# current directory or one that holds it, and nothing where it cannot tell.
remove_scratch_directory() {
  local made="${scratch_made:-}" above
  [[ "${1:-}" -ef "${made}" ]] || return 0
  [[ -d "${made}" ]] || return 0
  [[ ! -L "${made}" ]] || return 0
  above="$(pwd -P)" || return 0
  while [[ -n "${above}" ]]; do
    [[ ! "${above}" -ef "${made}" ]] || return 0
    above="${above%/*}"
  done
  rm -rf -- "${made}"
}

# Nothing here may sign.  The builder signs whenever these name a certificate,
# and a release host's account can carry the release's own.
unset WINDOWS_SIGNING_PKCS12 WINDOWS_SIGNING_PASSWORD_FILE WINDOWS_SIGNING_CA_FILE \
  WINDOWS_SIGNING_TIMESTAMP_URL

# No text a user is shown and no check may name a DeepStream release: the
# release an installation needs is the one its HStream package declares.  Two
# shapes are looked for, in any spelling of the name:
#   the name, at most one separator, a digit      DeepStream 9, deepstream-10
#   the name, at most 16 other characters, N.M    DeepStream release 9.2,
#                                                 $DeepStreamRelease = "9.1"
# The two Windows files are read whole.  The helper and the builder give
# releases as examples in their comments, so of those the lines that are not
# comments are read, and what the helper prints as its usage.
# The second shape cannot tell a release from another number close behind the
# name.  The licence identifier Apache-2.0 is let through, so that a copy of
# DeepStream's licence can join the installer's file list under a name with
# the identifier; the samples below say what else the shapes refuse and miss.
release_named() {
  sed -E 's/apache-2\.0/apache-licence/Ig' \
    | grep -iE 'deepstream[ _-]?[0-9]|deepstream[^0-9]{0,16}[0-9]+\.[0-9]+'
}
while IFS='|' read -r verdict sample; do
  if release_named <<<"${sample}" >/dev/null; then reading=named; else reading=clear; fi
  expect_equal "${reading}" "${verdict}" "the scan's reading of '${sample}'"
done <<'SAMPLES'
named|Select NVIDIA DeepStream 9.2 for AMD64
named|deepstream-10
named|--deepstream-deb=/path/to/deepstream-9.1_9.1.1-1_amd64.deb
named|Select the local DeepStream release 9.2 Debian package
named|[string]$DeepStreamRelease = "9.1"
named|dependencies required by DeepStream 9.1.
clear|Select the DeepStream ${DEEPSTREAM_RELEASE} Debian package that HStream ${VERSION_TAG} requires.
clear|File "${PROJECT_ROOT}/third_party/DeepStream-Yolo-LICENSE.txt"
clear|File "${PROJECT_ROOT}/third_party/DeepStream-Apache-2.0.txt"
named|DeepStream needs CUDA 13.2
named|DeepStream on Ubuntu 24.04
clear|The selected package does not exist; select version 9.2.0-1.
SAMPLES
# Of those, "DeepStream needs CUDA 13.2" and "DeepStream on Ubuntu 24.04" name
# no release and are refused all the same: write such a text with the number
# before the name, or more than 16 characters after it.  The last sample does
# name one, apart from the name, and passes: the scan is no proof.
for windows_file in "${NSIS_SCRIPT}" "${POWERSHELL_SCRIPT}"; do
  if named="$(grep -n '' "${windows_file}" | release_named)"; then
    fail "$(basename "${windows_file}") names a DeepStream release: ${named}"
  fi
done
for script in "${HELPER}" "${BUILDER}"; do
  if named="$(grep -n '' "${script}" | grep -vE '^[0-9]+:[[:space:]]*#' | release_named)"; then
    fail "$(basename "${script}") names a DeepStream release outside its comments: ${named}"
  fi
done
if named="$(bash "${HELPER}" --help | release_named)"; then
  fail "the helper's usage names a DeepStream release: ${named}"
fi

# The page's label holds its longest text, the one without a release.  Four
# lines of the dialog font, 8 units each: that text takes three at this width
# in the fonts it was measured with, and nobody has seen it in Windows' own.
# The label also ends above the field under it.
label_height="$(sed -n 's/^ *\${NSD_CreateLabel} 0 0 100% \([0-9]*\)u "\${DEEPSTREAM_SELECT_TEXT}"$/\1/p' "${NSIS_SCRIPT}")"
field_top="$(sed -n 's/^ *\${NSD_CreateFileRequest} 0 \([0-9]*\)u .*$/\1/p' "${NSIS_SCRIPT}")"
[[ "${label_height}" =~ ^[0-9]+$ && "${field_top}" =~ ^[0-9]+$ ]] \
  || fail "the page's label or the field under it is no longer where this looks: '${label_height}', '${field_top}'"
[[ "${label_height}" -ge 32 ]] || fail "the page's label is ${label_height} units high; four lines need 32"
[[ "${label_height}" -le "${field_top}" ]] \
  || fail "the page's label, ${label_height} units high, reaches into the field at ${field_top}"

# What NSIS makes of one of the installer's texts, for a build given these
# symbols.  It reads the two branches of the "!ifdef DEEPSTREAM_RELEASE" block
# the way the compiler does: the first definition of a symbol is the branch
# with a release, the second the branch without, and ${NAME} is replaced by
# the symbol's value.  The compiled installer is read further down, where NSIS
# is installed; this runs everywhere.
nsis_text() {
  local symbol="$1" branch="$2"
  shift 2
  local text assignment
  text="$(sed -n "s/^ *!define ${symbol} [\"']\\(.*\\)[\"']\$/\\1/p" "${NSIS_SCRIPT}" | sed -n "${branch}p")"
  [[ -n "${text}" ]] || fail "the NSIS script has no definition ${branch} of ${symbol}"
  for assignment in "$@"; do
    text="${text//\$\{${assignment%%=*}\}/${assignment#*=}}"
  done
  printf '%s' "${text}"
}
expect_equal "$(grep -cE '^!ifdef DEEPSTREAM_RELEASE$' "${NSIS_SCRIPT}")" 1 \
  "the NSIS script has one block that depends on the release"
expect_equal "$(grep -cF '"${DEEPSTREAM_SELECT_TEXT}"' "${NSIS_SCRIPT}")" 1 \
  "the page's label shows the text the release block defines"
expect_equal "$(grep -cF '"${DEEPSTREAM_MISSING_TEXT}"' "${NSIS_SCRIPT}")" 1 \
  "the page's message shows the text the release block defines"
grep -qF -- '-DeepStreamDeb "$DeepStreamDeb"${DEEPSTREAM_RELEASE_ARGUMENT}'"'" "${NSIS_SCRIPT}" \
  || fail "the installer does not hand the release to the PowerShell script"
for release in 9.2 9.1 10.3; do
  minor="${release#*.}"
  symbols=(
    VERSION_TAG=v1.2.3 "DEEPSTREAM_RELEASE=${release}" "DEEPSTREAM_PACKAGE=deepstream-${release}"
    "DEEPSTREAM_MIN_VERSION=${release}.0-1" "DEEPSTREAM_MAX_VERSION=${release%%.*}.$((minor + 1))~"
  )
  expect_equal "$(nsis_text DEEPSTREAM_SELECT_TEXT 1 "${symbols[@]}")" \
    "Select NVIDIA DeepStream ${release} for AMD64: package deepstream-${release}, version ${release}.0-1 or newer and below ${release%%.*}.$((minor + 1))~. It remains local and is not embedded or uploaded." \
    "the page's text in an installer built for DeepStream ${release}"
  expect_equal "$(nsis_text DEEPSTREAM_MISSING_TEXT 1 "${symbols[@]}")" \
    "Select the DeepStream ${release} Debian package that HStream v1.2.3 requires." \
    "the message of an installer built for DeepStream ${release}"
  expect_equal "$(nsis_text DEEPSTREAM_RELEASE_ARGUMENT 1 "${symbols[@]}")" \
    " -DeepStreamRelease \"${release}\"" \
    "the argument an installer built for DeepStream ${release} gives the PowerShell script"
done
for symbol in DEEPSTREAM_SELECT_TEXT DEEPSTREAM_MISSING_TEXT; do
  without_release="$(nsis_text "${symbol}" 2 VERSION_TAG=v1.2.3)"
  # Apart from HStream's own version: no version, no release after the name,
  # and no symbol left for NSIS to print as it stands.
  if grep -qE '[0-9]\.[0-9]|[Dd]eep[Ss]tream[ _-]?[0-9]|\$\{' <<<"${without_release//v1.2.3/}"; then
    fail "an installer built without the package says: ${without_release}"
  fi
done
[[ "$(nsis_text DEEPSTREAM_SELECT_TEXT 2 VERSION_TAG=v1.2.3)" == *"The HStream package of that release states which DeepStream release it needs."* ]] \
  || fail "an installer built without the package does not say where the release is stated"
expect_equal "$(sed -n "s/^ *!define DEEPSTREAM_RELEASE_ARGUMENT \\(.*\\)\$/\\1/p" "${NSIS_SCRIPT}" | sed -n 2p)" '""' \
  "an installer built without the package gives the PowerShell script no release"

# The files the installer writes, and what its uninstaller leaves of them.
# The installer installs LICENSING.md, which names LICENSE.md and three more
# licence texts by their paths in the repository.  Whoever reads the installed
# file has to find each under that path beside it.
carried_texts=(LICENSE.md LICENSING.md third_party/DeepStream-Yolo-LICENSE.txt
  third_party/DeepStream-samples-MIT.txt third_party/deepstream/LICENSE)
expected_writes="$(
  for carried in "${carried_texts[@]}"; do
    printf 'writes $INSTDIR\\%s <- ${PROJECT_ROOT}/%s\n' "${carried//\//\\}" "${carried}"
  done
  printf '%s\n' 'writes $INSTDIR\hstream-wsl.ps1 <- ${POWERSHELL_SOURCE}' \
    'writes $INSTDIR\install-hstream-deb <- ${LINUX_INSTALLER_SOURCE}' \
    'writes $INSTDIR\hstream.ico <- ${ICON_FILE}' \
    'writes $INSTDIR\Uninstall.exe <- WriteUninstaller'
)"

# file_commands SCRIPT: the SetOutPath, CreateDirectory, File,
# WriteUninstaller, Delete and RMDir commands of an NSIS script, a line each
# as scripts/nsis_installer_strings.py --files prints the compiled ones: the
# command, then its path as the script writes it without the quotes; a File
# by the name it is written under; "uninstaller:" before the commands of the
# section named "Uninstall".  A File has the file it takes after a tab.
#
# This reads the script a line at a time, in the order the lines are written,
# and takes a command for a line's first word.  Two kinds of line stay behind
# a mark that no expectation matches, and no other line is marked.  Behind
# "?": a line whose first word is one of the six, when it is in another form
# than this script's own (a flag, another spelling of the command) or stands
# inside a function or a macro, which runs where it is called or inserted.
# Behind "!": a line of a section whose first word is none of the six and no
# word of the list below.  The list is what the two sections hold besides the
# six, and no line that begins so carries a file command.  A label in front
# of a command, a command in quotes or behind a symbol or ${IfThen},
# !insertmacro and !if do not begin so: in a section they are marked.  In a
# function or a macro they get no mark, and neither does a command there
# that is none of the six, such as Rename: this does not see those.
file_commands() {
  awk '
    BEGIN {
      count = split("DetailPrint Call StrCpy Pop ClearErrors SetRebootFlag SetErrorLevel Abort MessageBox" \
        " ExecShellWait nsExec::ExecToLog WriteRegStr WriteRegDWORD DeleteRegKey" \
        " ${If} ${ElseIf} ${Else} ${EndIf} ${DisableX64FSRedirection} ${EnableX64FSRedirection}", words, " ")
      for (number = 1; number <= count; number++) harmless[words[number]] = 1
    }
    # Whether a line of a section that is none of the six is known all the
    # same: empty, a comment, a word of the list, a shortcut in the Start
    # menu, or a label and nothing else.
    function known(line) {
      if (line == "" || line ~ /^;/ || ($1 in harmless)) return 1
      if (line ~ /^CreateShortcut "\$SMPROGRAMS\\/) return 1
      return NF == 1 && $1 ~ /^[A-Za-z0-9_.]+:$/
    }
    { line = $0; sub(/^[ \t]+/, "", line); word = tolower($1) }
    word == "function" { in_function = 1 }
    word == "functionend" { in_function = 0 }
    word == "!macro" { in_macro = 1 }
    word == "!macroend" { in_macro = 0 }
    word == "section" {
      if ($2 == "\"Uninstall\"") print "uninstaller:"
      in_section = 1
      next
    }
    word == "sectionend" { in_section = 0; next }
    word ~ /^(setoutpath|createdirectory|file|writeuninstaller|delete|rmdir)$/ {
      command = $1
      rest = substr(line, length(command) + 2)
      if (in_function) {
        print "? in a function: " line
      } else if (in_macro) {
        print "? in a macro: " line
      } else if (command !~ /^(SetOutPath|CreateDirectory|File|WriteUninstaller|Delete|RMDir)$/) {
        print "? " line
      } else if (command == "File" && rest ~ /^"[^"]*\/[^"\/]+"$/) {
        from = substr(rest, 2, length(rest) - 2); name = from; sub(/^.*\//, "", name)
        print "File " name "\t" from
      } else if (command == "File" && rest ~ /^\/oname=[^ "]+ "[^"]+"$/) {
        name = rest; sub(/^\/oname=/, "", name); sub(/ .*$/, "", name)
        from = rest; sub(/^[^"]*"/, "", from); sub(/"$/, "", from)
        print "File " name "\t" from
      } else if (command != "File" && rest ~ /^"[^"]+"$/) {
        print command " " substr(rest, 2, length(rest) - 2)
      } else {
        print "? " line
      }
      next
    }
    in_section && !known(line) { print "! " line }
  ' "$1"
}

# installation: those commands, on standard input, run in order over an empty
# install directory.  A SetOutPath makes its directory and the ones above it,
# and a File goes to the directory of the SetOutPath before it.  A Delete
# removes a file, and an RMDir removes a directory that is empty, which is
# what NSIS does without /r.  It prints "writes PATH <- FILE" for each file
# that is there when the installer is through and "leaves PATH" for each file
# and directory that is there when the uninstaller is through.
installation() {
  awk -F '\t' '
    function inside(path) { return path == "$INSTDIR" || index(path, "$INSTDIR\\") == 1 }
    function make(path) {
      while (inside(path)) {
        directories[path] = 1
        if (path == "$INSTDIR") break
        sub(/\\[^\\]*$/, "", path)
      }
    }
    function holds(path,    other) {
      for (other in files) if (index(other, path "\\") == 1) return 1
      for (other in directories) if (index(other, path "\\") == 1) return 1
      return 0
    }
    function installed(    path) {
      for (path in files) print "writes " path " <- " files[path]
      uninstalling = 1
    }
    $1 == "uninstaller:" { installed(); next }
    { command = $1; sub(/ .*$/, "", command); path = substr($1, length(command) + 2) }
    !uninstalling && command == "SetOutPath" { directory = path; make(path) }
    !uninstalling && command == "CreateDirectory" { make(path) }
    !uninstalling && command == "File" { files[directory "\\" path] = $2 }
    !uninstalling && command == "WriteUninstaller" { files[path] = "WriteUninstaller" }
    command == "Delete" { delete files[path] }
    command == "RMDir" && !holds(path) { delete directories[path] }
    END {
      if (!uninstalling) installed()
      for (path in files) print "leaves " path
      for (path in directories) print "leaves " path
    }
  '
}

# file_list_problem SCRIPT: what is wrong with the files an NSIS script
# installs and removes, in a line, or nothing.
file_list_problem() {
  local commands found installed
  commands="$(file_commands "$1")"
  if found="$(grep '^? ' <<<"${commands}")"; then
    found="${found//$'\n'\? /, }"
    echo "a command that writes or removes a file is not written as this test reads them: ${found#\? }"
    return
  fi
  if found="$(grep '^! ' <<<"${commands}")"; then
    found="${found//$'\n'! /, }"
    echo "a line in a section that this test does not know: ${found#! }"
    return
  fi
  # NSIS takes a / out of the name of a directory before it makes it, so a
  # path written with one is another directory when the installer runs.
  if found="$(cut -f1 <<<"${commands}" | grep -F '/')"; then
    echo "a path the installer uses when it runs is written with a /: $(paste -sd, - <<<"${found}")"
    return
  fi
  # The model below has the installer make things and the uninstaller remove
  # them, each file under the name it was written by.  What NSIS would do and
  # the model would not is refused: something the uninstaller makes, something
  # the installer removes outside the Start menu, and a File written under a
  # name with a directory in it, which NSIS does not make.
  found="$(awk -F '\t' '
    $1 == "uninstaller:" { uninstalling = 1; next }
    { command = $1; sub(/ .*$/, "", command); path = substr($1, length(command) + 2) }
    uninstalling && command ~ /^(SetOutPath|CreateDirectory|File|WriteUninstaller)$/ { print "the uninstaller makes it: " $1 }
    !uninstalling && command ~ /^(Delete|RMDir)$/ && index(path, "$SMPROGRAMS\\") != 1 { print "the installer removes it: " $1 }
    command == "File" && index(path, "\\") { print "a File under a name with a directory in it: " $1 }
  ' <<<"${commands}")"
  if [[ -n "${found}" ]]; then
    echo "a command this cannot follow as NSIS runs it: $(paste -sd, - <<<"${found}")"
    return
  fi
  installed="$(installation <<<"${commands}" | LC_ALL=C sort)"
  if ! found="$(diff <(LC_ALL=C sort <<<"${expected_writes}") <(grep '^writes ' <<<"${installed}"))"; then
    echo "the installer does not write the files it should, each from its own (< expected, > the script's): $(grep '^[<>]' <<<"${found}" | paste -sd, -)"
    return
  fi
  if found="$(grep '^leaves ' <<<"${installed}")"; then
    echo "the uninstaller leaves what the installer wrote: $(paste -sd, - <<<"${found}")"
  fi
}
problem="$(file_list_problem "${NSIS_SCRIPT}")"
[[ -z "${problem}" ]] || fail "${problem}"

# The cases: the script with one edit each, and the problem that has to be
# named for it.  An edit that changes nothing ends the test by the case's
# name: the case would then say nothing of the script as it is written now.
# edited WHAT SED-ARGUMENT...: the script with that edit, on standard output.
edited() {
  local what="$1" text
  shift
  text="$(sed "$@" "${NSIS_SCRIPT}")"
  [[ "${text}" != "$(cat "${NSIS_SCRIPT}")" ]] \
    || fail "the case of ${what} no longer finds the line of the NSIS script it edits"
  printf '%s\n' "${text}"
}
# expect_problem WHAT EXPECTED SED-ARGUMENT...: EXPECTED is how the problem begins.
expect_problem() {
  local what="$1" expected="$2" text
  shift 2
  text="$(edited "${what}" "$@")"
  problem="$(file_list_problem <(printf '%s\n' "${text}"))"
  [[ "${problem}" == "${expected}"* ]] || fail "${what} is not refused as it should be: ${problem:-no problem found}"
}
expect_problem "a / in the path of the licence's directory" \
  'a path the installer uses when it runs is written with a /: SetOutPath $INSTDIR\third_party/deepstream' \
  -e 's|^\([[:space:]]*SetOutPath "$INSTDIR\\third_party\)\\deepstream"$|\1/deepstream"|'
expect_problem "an uninstaller that writes a file after its removals" \
  'a command this cannot follow as NSIS runs it: the uninstaller makes it: SetOutPath $INSTDIR,the uninstaller makes it: File LICENSE.md' \
  -e '/^[[:space:]]*RMDir "$INSTDIR"$/a\  SetOutPath "$INSTDIR"\n  File "${PROJECT_ROOT}/LICENSE.md"'
expect_problem "an uninstaller that makes the install directory its current one" \
  'a command this cannot follow as NSIS runs it: the uninstaller makes it: SetOutPath $INSTDIR' \
  -e '/^[[:space:]]*Delete "$INSTDIR\\hstream-wsl.ps1"$/i\  SetOutPath "$INSTDIR"'
expect_problem "an installer that deletes the licence by another name" \
  'a command this cannot follow as NSIS runs it: the installer removes it: Delete $OUTDIR\LICENSE' \
  -e '/^[[:space:]]*File "${PROJECT_ROOT}\/third_party\/deepstream\/LICENSE"$/a\  Delete "$OUTDIR\\LICENSE"'
expect_problem "a licence written under a name with a directory in it" \
  'a command this cannot follow as NSIS runs it: a File under a name with a directory in it: File deepstream\LICENSE' \
  -e '/^[[:space:]]*SetOutPath "$INSTDIR\\third_party\\deepstream"$/d' \
  -e 's|^\([[:space:]]*\)File "${PROJECT_ROOT}/third_party/deepstream/LICENSE"$|\1File /oname=deepstream\\LICENSE "${PROJECT_ROOT}/third_party/deepstream/LICENSE"|'
expect_problem "a Delete of the licence in a function" \
  'a command that writes or removes a file is not written as this test reads them: in a function: Delete "$INSTDIR\third_party\deepstream\LICENSE"' \
  -e '/^Function RunHStreamProvisioning$/a\  Delete "$INSTDIR\\third_party\\deepstream\\LICENSE"'
# A macro runs where it is inserted: a SetOutPath in one, inserted in front of
# the licence's File line, would send the licence elsewhere.
expect_problem "a SetOutPath in a macro" \
  'a command that writes or removes a file is not written as this test reads them: in a macro: SetOutPath "$TEMP"' \
  -e '/^Section "HStream WSL environment" SEC_MAIN$/i\!macro Elsewhere\n  SetOutPath "$TEMP"\n!macroend\n' \
  -e '/^[[:space:]]*File "${PROJECT_ROOT}\/third_party\/deepstream\/LICENSE"$/i\  !insertmacro Elsewhere'
# A command that is not its line's first word: NSIS runs each of these as a
# Delete of the licence.
expect_problem "a Delete behind a label" \
  'a line in a section that this test does not know: Tidy: Delete "$OUTDIR\LICENSE"' \
  -e '/^[[:space:]]*File "${PROJECT_ROOT}\/third_party\/deepstream\/LICENSE"$/a\  Tidy: Delete "$OUTDIR\\LICENSE"'
expect_problem "a Delete written in quotes" \
  'a line in a section that this test does not know: "Delete" "$OUTDIR\LICENSE"' \
  -e '/^[[:space:]]*File "${PROJECT_ROOT}\/third_party\/deepstream\/LICENSE"$/a\  "Delete" "$OUTDIR\\LICENSE"'
# A shortcut is a file the model does not know: one in the install directory
# would stay behind.
expect_problem "a shortcut written into the install directory" \
  'a line in a section that this test does not know: CreateShortcut "$INSTDIR\HStream UI.lnk"' \
  -e 's|^\([[:space:]]*CreateShortcut \)"$SMPROGRAMS\\${START_MENU_FOLDER}\\HStream UI.lnk"|\1"$INSTDIR\\HStream UI.lnk"|'
# expect_sound WHAT SED-ARGUMENT...: the script with that edit has no problem.
expect_sound() {
  local what="$1" text
  shift
  text="$(edited "${what}" "$@")"
  problem="$(file_list_problem <(printf '%s\n' "${text}"))"
  [[ -z "${problem}" ]] || fail "${what} is refused, and it is sound: ${problem}"
}
# The uninstall section is known by its name, whatever follows the name.
expect_sound "an uninstall section with an index behind its name" \
  -e 's|^Section "Uninstall".*$|Section "Uninstall" SEC_OF_THIS_CASE|'
# A macro that holds no file command and is inserted nowhere changes nothing,
# and what follows it is read as before.
expect_sound "a macro without a file command" \
  -e '/^Section "HStream WSL environment" SEC_MAIN$/i\!macro Greeting\n  DetailPrint "Welcome"\n!macroend\n'
# An RMDir removes a directory that is empty and no other: with a notice
# deleted after its directory, the directory and the one that holds it stay.
expect_problem "a notice deleted after the directory it is in" \
  'the uninstaller leaves what the installer wrote: leaves $INSTDIR,leaves $INSTDIR\third_party' \
  -e '/^[[:space:]]*Delete "$INSTDIR\\third_party\\DeepStream-samples-MIT.txt"$/d' \
  -e '/^[[:space:]]*RMDir "$INSTDIR\\third_party"$/a\  Delete "$INSTDIR\\third_party\\DeepStream-samples-MIT.txt"'

# compiled_differences COMMANDS LISTING: where the file commands of a script
# (COMMANDS, as file_commands prints them, without the tab and what follows
# it) and those a compiled installer holds (the file LISTING, as
# scripts/nsis_installer_strings.py --files prints them) differ.  It compares
# the lines that name $INSTDIR, the File lines with a bare name and the
# separator, line for line and in order.  Every other line is on neither
# side: the compiler stores the Start menu's paths otherwise than the script
# writes them, and its listing has the plug-ins' commands as well.
under_install_directory() { grep -E '^(uninstaller:$|File [^$]|.*\$INSTDIR)' || true; }
compiled_differences() {
  diff <(under_install_directory <<<"$1") <(under_install_directory <"$2") | grep '^[<>]' | paste -sd, - || true
}
# The comparison's own cases, on a listing of their own.  The listing ends
# with a line that is not compared, as a script's may.  It compares as the
# same as itself and as itself without the lines that are not compared; with
# two compared lines the other way round it does not, and neither without
# the last line that is compared.
own_listing='SetOutPath $INSTDIR
File LICENSE.md
uninstaller:
Delete $SMPROGRAMS\HStream\HStream UI.lnk
Delete $INSTDIR\LICENSE.md
RMDir $INSTDIR
RMDir $LOCALAPPDATA\HStream'
[[ -z "$(compiled_differences "${own_listing}" <(printf '%s\n' "${own_listing}"))" ]] \
  || fail "file commands compare as different from themselves"
[[ -z "$(compiled_differences "${own_listing}" <(grep -v -e SMPROGRAMS -e LOCALAPPDATA <<<"${own_listing}"))" ]] \
  || fail "file commands compare as different without the lines that are not compared"
[[ -n "$(compiled_differences "${own_listing}" <(sed -e '/^Delete \$INSTDIR/{h;d}' -e '/^RMDir \$INSTDIR$/G' <<<"${own_listing}"))" ]] \
  || fail "file commands in another order compare as the same"
[[ -n "$(compiled_differences "${own_listing}" <(grep -v '^RMDir \$INSTDIR$' <<<"${own_listing}"))" ]] \
  || fail "file commands that lack the uninstaller's last compared line compare as the same"

if ! command -v dpkg-deb >/dev/null; then
  echo "make_windows_installer_test: SKIPPING the builds (dpkg-deb unavailable)" >&2
  echo "make_windows_installer_test: PASS"
  exit 0
fi

# Resolved: the helper prints the paths it was given as readlink -f gives them.
scratch_directory \
  || fail "no directory to work in: mktemp -d made no new directory in ${TMPDIR:-/tmp}, or readlink -f did not give it back"
work="${scratch_made}"
trap 'remove_scratch_directory "${work}"' EXIT

# A tree of this test's own, laid out as the repository is, because the
# builder finds everything from where it is.  The two Windows files, the
# builder and the helper are the repository's; what the installer only
# carries (licence texts, the icon's drawing) is a stand-in.
tree="${work}/tree"
mkdir -p "${tree}/scripts" "${tree}/packaging/windows" "${tree}/third_party/deepstream" "${tree}/src/apps/hstream-ui"
cp "${BUILDER}" "${HELPER}" "${tree}/scripts/"
cp "${NSIS_SCRIPT}" "${POWERSHELL_SCRIPT}" "${tree}/packaging/windows/"
for carried in "${carried_texts[@]}"; do
  printf 'stand-in for %s\n' "${carried}" >"${tree}/${carried}"
done
cat >"${tree}/src/apps/hstream-ui/hstream-ui.svg" <<'SVG'
<svg xmlns="http://www.w3.org/2000/svg" width="64" height="64"><rect width="64" height="64" fill="#07111f"/></svg>
SVG
builder="${tree}/scripts/make_windows_installer.sh"

# make_package PATH PACKAGE VERSION ARCHITECTURE TARGET-UBUNTU DEPENDS
make_package() {
  local path="$1" package="$2" version="$3" architecture="$4" target="$5" depends="$6"
  local root
  root="${work}/package/$(basename "${path}")"
  mkdir -p "${root}/DEBIAN"
  {
    printf 'Package: %s\nVersion: %s\nArchitecture: %s\n' "${package}" "${version}" "${architecture}"
    printf 'Maintainer: test <test@example.invalid>\nDescription: make_windows_installer_test fixture\n'
    if [[ -n "${depends}" ]]; then printf 'Depends: %s\n' "${depends}"; fi
    if [[ -n "${target}" ]]; then printf 'X-HStream-Target-Ubuntu: %s\n' "${target}"; fi
  } >"${root}/DEBIAN/control"
  dpkg-deb --build --root-owner-group "${root}" "${path}" >/dev/null 2>"${work}/package.log" \
    || fail "could not build the fixture $(basename "${path}"): $(cat "${work}/package.log")"
}
needs_92="libc6 (>= 2.38), deepstream-9.2 (>= 9.2.0-1), deepstream-9.2 (<< 9.3~), hugin-tools"
needs_91="libc6 (>= 2.38), deepstream-9.1 (>= 9.1.0-1), deepstream-9.1 (<< 9.2~), hugin-tools"
make_package "${work}/hstream-92.deb" hstream 1.2.3 amd64 24.04 "${needs_92}"
make_package "${work}/hstream-91.deb" hstream 1.2.3 amd64 24.04 "${needs_91}"
make_package "${work}/hstream-none.deb" hstream 1.2.3 amd64 24.04 "libc6 (>= 2.38)"
make_package "${work}/hstream-two.deb" hstream 1.2.3 amd64 24.04 \
  "deepstream-9.1 (>= 9.1.0-1), deepstream-9.2 (<< 9.3~)"
make_package "${work}/hstream-other-version.deb" hstream 1.2.4 amd64 24.04 "${needs_92}"
make_package "${work}/hstream-other-ubuntu.deb" hstream 1.2.3 amd64 26.04 "${needs_92}"
make_package "${work}/hstream-other-architecture.deb" hstream 1.2.3 arm64 24.04 "${needs_92}"
make_package "${work}/hstream-no-target.deb" hstream 1.2.3 amd64 "" "${needs_92}"
make_package "${work}/not-hstream.deb" deepstream-9.2 9.2.0-1 amd64 "" ""

# Stand-ins for the tools of the build, first on PATH.  makensis records its
# arguments, one per line, and writes the file it was asked for; the others
# write what the builder then hands on.  osslsigncode must never start.
stand_ins="${work}/stand-ins"
mkdir "${stand_ins}"
cat >"${stand_ins}/makensis" <<'STAND_IN'
#!/usr/bin/env bash
printf '%s\n' "$@" >"${MAKENSIS_RECORD}"
for argument in "$@"; do
  if [[ "${argument}" == -DOUTPUT_FILE=* ]]; then printf 'stand-in installer\n' >"${argument#-DOUTPUT_FILE=}"; fi
done
STAND_IN
printf '#!/bin/sh\nprintf png\n' >"${stand_ins}/rsvg-convert"
cat >"${stand_ins}/icotool" <<'STAND_IN'
#!/usr/bin/env bash
for argument in "$@"; do
  if [[ "${argument}" == --output=* ]]; then printf 'ico\n' >"${argument#--output=}"; fi
done
STAND_IN
printf '#!/bin/sh\necho "PE32 executable (GUI) Intel 80386, for MS Windows"\n' >"${stand_ins}/file"
printf '#!/bin/sh\necho "osslsigncode $*" >>"%s/signed"\nexit 99\n' "${work}" >"${stand_ins}/osslsigncode"
chmod +x "${stand_ins}"/*
# A dpkg-deb that hands over a Depends field without judging it.  Today's
# refuses to read a control file whose versions hold anything but letters,
# digits and . + ~ : -, so no package can show the builder what it does with
# the end of a string and a variable in a version.  This one does.
lenient="${work}/lenient"
mkdir "${lenient}"
cat >"${lenient}/dpkg-deb" <<STAND_IN
#!/usr/bin/env bash
if [[ "\$1" == -f && "\$3" == Depends ]]; then
  printf '%s\n' 'deepstream-9.2 (>= 9.2.0-1"\$WINDIR), deepstream-9.2 (<< 9.3~)'
  exit 0
fi
exec "$(command -v dpkg-deb)" "\$@"
STAND_IN
chmod +x "${lenient}/dpkg-deb"

# build NAME [BUILDER ARGUMENT...]: a build with the stand-in tools into
# ${work}/out/NAME; its output in build_output, its status in build_status and
# what makensis was given in ${work}/out/NAME.makensis.
build() {
  local name="$1"
  shift
  build_status=0
  rm -f "${work}/out/${name}.makensis"
  build_output="$(PATH="${stand_ins}:${PATH}" MAKENSIS_RECORD="${work}/out/${name}.makensis" \
    bash "${builder}" --version v1.2.3 --output-dir "${work}/out/${name}" --repository two-words/repository \
    "$@" 2>&1)" || build_status=$?
  [[ ! -e "${work}/signed" ]] || fail "the build ${name} started: $(cat "${work}/signed")"
}
mkdir "${work}/out"
installer_name=hstream_v1.2.3_windows-wsl-setup.exe

for release in 9.2 9.1; do
  build "for-${release}" --hstream-deb "${work}/hstream-${release/./}.deb"
  expect_equal "${build_status}" 0 "a build given the package that declares DeepStream ${release}: ${build_output}"
  [[ -f "${work}/out/for-${release}/${installer_name}" ]] || fail "the build for ${release} wrote no installer"
  minor="${release#*.}"
  expect_equal "$(grep -- '^-DDEEPSTREAM_' "${work}/out/for-${release}.makensis" | sort | tr '\n' ' ')" \
    "-DDEEPSTREAM_MAX_VERSION=9.$((minor + 1))~ -DDEEPSTREAM_MIN_VERSION=${release}.0-1 -DDEEPSTREAM_PACKAGE=deepstream-${release} -DDEEPSTREAM_RELEASE=${release} " \
    "the symbols NSIS is given for the package that declares DeepStream ${release}"
  [[ "${build_output}" == *"Installer texts name deepstream-${release} >= ${release}.0-1, << 9.$((minor + 1))~, read from ${work}/hstream-${release/./}.deb"* ]] \
    || fail "the build for ${release} does not say which release its texts name: ${build_output}"
done
# The script comes last, after every symbol, as before.
expect_equal "$(tail -n 1 "${work}/out/for-9.2.makensis")" "${tree}/packaging/windows/HStreamWslInstaller.nsi" \
  "the last thing NSIS is given"
expect_equal "$(grep -c -- '^-DVERSION_TAG=v1.2.3$' "${work}/out/for-9.2.makensis")" 1 \
  "the version NSIS is given beside the release"
expect_equal "$(grep -c -- '^-DREPOSITORY=two-words/repository$' "${work}/out/for-9.2.makensis")" 1 \
  "the repository NSIS is given when it is named in two words"

# Each of the four options is taken as two words, as above, or as OPTION=VALUE.
# The Makefile writes the second form, and the release goes through the Makefile.
equals_status=0
equals_output="$(PATH="${stand_ins}:${PATH}" MAKENSIS_RECORD="${work}/out/with-equals.makensis" \
  bash "${builder}" --output-dir="${work}/out/with-equals" --repository=owner/repository --version=v1.2.3 \
  --hstream-deb="${work}/hstream-92.deb" 2>&1)" || equals_status=$?
expect_equal "${equals_status}" 0 "a build given OPTION=VALUE: ${equals_output}"
[[ -f "${work}/out/with-equals/${installer_name}" ]] || fail "the build given OPTION=VALUE wrote no installer"
expect_equal "$(grep -- '^-DDEEPSTREAM_' "${work}/out/with-equals.makensis" | sort)" \
  "$(grep -- '^-DDEEPSTREAM_' "${work}/out/for-9.2.makensis" | sort)" \
  "the symbols NSIS is given when the package is named as --hstream-deb=FILE"
expect_equal "$(grep -c -- '^-DREPOSITORY=owner/repository$' "${work}/out/with-equals.makensis")" 1 \
  "the repository NSIS is given when it is named as --repository=NAME"

# The release builds the installer with a make invocation of its own.  Those
# lines are taken from the release script and run here as they stand, with the
# repository's Makefile, the release script's variables and nothing to sign
# with: what reaches NSIS is what a release's installer is compiled from.
if ! command -v make >/dev/null; then
  echo "make_windows_installer_test: SKIPPING the release's make invocation (make unavailable)" >&2
else
  release_lines="$(awk '/^  make windows-installer \\$/ { inside = 1 } inside { print } inside && !/\\$/ { exit }' \
    "${SCRIPT_DIR}/publish_release.sh")"
  [[ "${release_lines}" == *WINDOWS_INSTALLER_VERSION=* ]] \
    || fail "the release script's make invocation is no longer where this looks: ${release_lines}"
  cp "${SCRIPT_DIR}/../Makefile" "${tree}/Makefile"
  mkdir -p "${work}/release/ubuntu24.04"
  cp "${work}/hstream-92.deb" "${work}/release/ubuntu24.04/hstream_1.2.3_amd64.deb"
  release_status=0
  # shellcheck disable=SC2034,SC2329 # The assignments and make() are used by the release script's lines, through eval.
  release_output="$(
    cd "${tree}"
    # The make those lines call, with the stand-in tools first on its PATH.
    make() {
      PATH="${stand_ins}:${PATH}" MAKENSIS_RECORD="${work}/out/release.makensis" command make "$@"
    }
    # What the release script has set by the time it reaches those lines.
    release_tag=v1.2.3
    package_version=1.2.3
    build_dir="${work}/release"
    repository=owner/repository
    WINDOWS_SIGNING_PKCS12=""
    WINDOWS_SIGNING_PASSWORD_FILE=""
    WINDOWS_SIGNING_CA_FILE=""
    eval "${release_lines}" 2>&1
  )" || release_status=$?
  [[ ! -e "${work}/signed" ]] || fail "the release's make invocation started: $(cat "${work}/signed")"
  expect_equal "${release_status}" 0 "the release's make invocation: ${release_output}"
  [[ -f "${work}/release/windows/${installer_name}" ]] \
    || fail "the release's make invocation wrote no installer: ${release_output}"
  expect_equal "$(grep -- '^-DDEEPSTREAM_' "${work}/out/release.makensis" | sort)" \
    "$(grep -- '^-DDEEPSTREAM_' "${work}/out/for-9.2.makensis" | sort)" \
    "the symbols NSIS is given by the release's make invocation"
  expect_equal "$(grep -c -- '^-DVERSION_TAG=v1.2.3$' "${work}/out/release.makensis")" 1 \
    "the version NSIS is given by the release's make invocation"
  expect_equal "$(grep -c -- '^-DREPOSITORY=owner/repository$' "${work}/out/release.makensis")" 1 \
    "the repository NSIS is given by the release's make invocation"
fi

build without-package
expect_equal "${build_status}" 0 "a build without the package: ${build_output}"
[[ -f "${work}/out/without-package/${installer_name}" ]] || fail "the build without the package wrote no installer"
expect_equal "$(grep -c -- 'DEEPSTREAM' "${work}/out/without-package.makensis" || true)" 0 \
  "the DeepStream symbols NSIS is given without the package"
[[ "${build_output}" == *"No --hstream-deb: the installer's texts name no DeepStream release."* ]] \
  || fail "the build without the package does not say that its texts name no release: ${build_output}"

# expect_refused LABEL EXPECTED-TEXT PACKAGE: no installer, nothing compiled,
# and nothing left in the output directory.
expect_refused() {
  local label="$1" expected="$2" package="$3"
  local name="refused"
  rm -rf "${work}/out/${name}"
  build "${name}" --hstream-deb "${package}"
  [[ "${build_status}" -ne 0 ]] || fail "${label}: the build accepted it: ${build_output}"
  [[ "${build_output}" == *"${expected}"* ]] \
    || fail "${label}: expected the build to say '${expected}', got: ${build_output}"
  [[ ! -e "${work}/out/${name}.makensis" ]] || fail "${label}: NSIS was started"
  if [[ -d "${work}/out/${name}" ]] && [[ -n "$(ls -A "${work}/out/${name}")" ]]; then
    fail "${label}: the refused build left $(ls -A "${work}/out/${name}") behind"
  fi
}
for unstated in none two; do
  expect_refused "a package declaring ${unstated} DeepStream release" \
    "ERROR: ${work}/hstream-${unstated}.deb does not declare which DeepStream release it needs." \
    "${work}/hstream-${unstated}.deb"
done
expect_refused "a package that is not HStream" "ERROR: not an hstream package: ${work}/not-hstream.deb" \
  "${work}/not-hstream.deb"
expect_refused "a package that is not there" "ERROR: Debian artifact not found: ${work}/missing.deb" \
  "${work}/missing.deb"
# The installer downloads hstream_v1.2.3_ubuntu24.04_amd64.deb.  A package of
# another version, release or architecture can declare another DeepStream.
expect_refused "the package of another version" "This one says '1.2.4 amd64 24.04'" \
  "${work}/hstream-other-version.deb"
expect_refused "the package for another Ubuntu release" "This one says '1.2.3 amd64 26.04'" \
  "${work}/hstream-other-ubuntu.deb"
expect_refused "the package for another architecture" "This one says '1.2.3 arm64 24.04'" \
  "${work}/hstream-other-architecture.deb"
expect_refused "a package that names no Ubuntu release" "This one says '1.2.3 amd64 '" \
  "${work}/hstream-no-target.deb"
PATH="${lenient}:${PATH}" expect_refused "a version that would end a compiled text" \
  'declares a DeepStream version this build will not compile into the installer: 9.2.0-1"$WINDIR' \
  "${work}/hstream-92.deb"

# Where NSIS is installed, compile the installer and read its texts back.
if ! command -v makensis >/dev/null || ! command -v rsvg-convert >/dev/null ||
   ! command -v icotool >/dev/null || ! command -v file >/dev/null || ! command -v python3 >/dev/null; then
  echo "make_windows_installer_test: SKIPPING the compiled installer's texts (makensis, rsvg-convert, icotool, file or python3 unavailable)" >&2
else
  # compiled_texts NAME [BUILDER ARGUMENT...]: the texts of a real build, in
  # ${work}/real/NAME.texts.
  compiled_texts() {
    local name="$1"
    shift
    bash "${builder}" --version v1.2.3 --output-dir "${work}/real/${name}" "$@" >"${work}/real/${name}.log" 2>&1 \
      || fail "the compiled build ${name} failed: $(cat "${work}/real/${name}.log")"
    python3 "${SCRIPT_DIR}/nsis_installer_strings.py" "${work}/real/${name}/${installer_name}" 8 \
      >"${work}/real/${name}.texts" || fail "the compiled installer ${name} could not be read"
  }
  mkdir "${work}/real"
  for release in 9.2 9.1; do
    minor="${release#*.}"
    compiled_texts "for-${release}" --hstream-deb "${work}/hstream-${release/./}.deb"
    grep -qxF "Select NVIDIA DeepStream ${release} for AMD64: package deepstream-${release}, version ${release}.0-1 or newer and below 9.$((minor + 1))~. It remains local and is not embedded or uploaded." \
      "${work}/real/for-${release}.texts" \
      || fail "the compiled installer for ${release} does not ask for it: $(grep -i deepstream "${work}/real/for-${release}.texts")"
    grep -qxF "Select the DeepStream ${release} Debian package that HStream v1.2.3 requires." \
      "${work}/real/for-${release}.texts" \
      || fail "the compiled installer for ${release} has another message for an empty selection"
    grep -qxF "\" -DeepStreamRelease \"${release}\"" "${work}/real/for-${release}.texts" \
      || fail "the compiled installer for ${release} does not hand the release to the PowerShell script"
    # No other release anywhere in it.
    if other="$(grep -E '[Dd]eep[Ss]tream[ _-]?[0-9]' "${work}/real/for-${release}.texts" | grep -vF "${release}")"; then
      fail "the compiled installer for ${release} also names: ${other}"
    fi
  done
  # What the compiler stored is compared with what the script says: the
  # commands that name $INSTDIR and the File lines with a bare name, the
  # uninstaller's among them, line for line.  So a line the compiler left out
  # shows, and one the text above did not see, when it is one of those.  A
  # command with another path ($OUTDIR, $TEMP, the Start menu's) is on
  # neither side, and one that is skipped when the installer runs is
  # compiled all the same.
  python3 "${SCRIPT_DIR}/nsis_installer_strings.py" --files "${work}/real/for-9.2/${installer_name}" \
    >"${work}/real/for-9.2.files" || fail "the compiled installer's file commands could not be read"
  differences="$(compiled_differences "$(file_commands "${NSIS_SCRIPT}" | cut -f1)" "${work}/real/for-9.2.files")"
  [[ -z "${differences}" ]] \
    || fail "the compiled installer's file commands are not the script's (< the script's, > the compiled): ${differences}"
  compiled_texts without-package
  if named="$(grep -E '[Dd]eep[Ss]tream[ _-]?[0-9]|DeepStreamRelease' "${work}/real/without-package.texts")"; then
    fail "the installer compiled without the package names a release: ${named}"
  fi
  grep -qxF "Select NVIDIA DeepStream for AMD64 in the release that HStream v1.2.3 requires. The HStream package of that release states which DeepStream release it needs. It remains local and is not embedded or uploaded." \
    "${work}/real/without-package.texts" \
    || fail "the installer compiled without the package does not say where the release is stated: $(grep -i deepstream "${work}/real/without-package.texts")"
  grep -qxF "Select the DeepStream Debian package that HStream v1.2.3 requires." "${work}/real/without-package.texts" \
    || fail "the installer compiled without the package has another message for an empty selection"
  # The builder defines all four symbols or none.  A compilation by hand with
  # the release and not the rest would print a missing one as it stands, so it
  # stops.  One symbol is left out at a time: each has a stop of its own.
  others=(DEEPSTREAM_PACKAGE=deepstream-9.2 DEEPSTREAM_MIN_VERSION=9.2.0-1 DEEPSTREAM_MAX_VERSION=9.3~)
  for missing in "${others[@]}"; do
    partial=(-DDEEPSTREAM_RELEASE=9.2)
    for symbol in "${others[@]}"; do
      if [[ "${symbol}" != "${missing}" ]]; then partial+=("-D${symbol}"); fi
    done
    if compilation="$(makensis -V2 -NOCD "${partial[@]}" "${NSIS_SCRIPT}" 2>&1)"; then
      fail "NSIS compiled the installer without ${missing%%=*}"
    fi
    [[ "${compilation}" == *"DEEPSTREAM_RELEASE needs DEEPSTREAM_PACKAGE, DEEPSTREAM_MIN_VERSION and DEEPSTREAM_MAX_VERSION."* ]] \
      || fail "NSIS without ${missing%%=*} stopped for another reason: ${compilation}"
  done
  echo "make_windows_installer_test: compiled the installer with makensis $(makensis -VERSION) and read its texts back"
fi

echo "make_windows_installer_test: PASS"
