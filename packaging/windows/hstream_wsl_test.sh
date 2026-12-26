#!/usr/bin/env bash
# shellcheck disable=SC2016 # The $ in single quotes are PowerShell's own.
# hstream-wsl.ps1 runs on Windows, under Windows PowerShell 5.1, and no build
# host has either.  This holds the part of it that follows the DeepStream
# release of the HStream package, in two ways.
#
# Where PowerShell 7 is found (HSTREAM_TEST_PWSH names one, else the pwsh on
# PATH), Install-HStream and Get-WslDeepStreamPackage run from the script's own
# text against a stand-in wsl that runs the real Debian helper: the package
# asked of dpkg-query is the one the helper names, an installation that leaves
# that package absent or removed fails, a selection the helper refuses stops at
# the check and before Ubuntu is prepared, and an empty selection is answered
# with what to select.  hstream_wsl_test_harness.ps1 says what such a run is
# and is not.
#
# Everywhere, PowerShell or not, the statements those cases rest on have to
# stand in the script as they were run.  A host without PowerShell has nothing
# else to go by, and says so: it prints SKIPPING and the test still passes.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
POWERSHELL_SCRIPT="${SCRIPT_DIR}/hstream-wsl.ps1"
HELPER="${SCRIPT_DIR}/../../scripts/install_deb.sh"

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

# ---------------------------------------------------------------------------
# The script's statements.

script_text="$(<"${POWERSHELL_SCRIPT}")"

# expect_statement LABEL TEXT: TEXT, whole lines, stands in the script once.
expect_statement() {
  local label="$1" text="$2"
  local remainder
  [[ $'\n'"${script_text}"$'\n' == *$'\n'"${text}"$'\n'* ]] \
    || fail "${label}: the script no longer holds
${text}"
  remainder="${script_text#*"${text}"}"
  [[ "${remainder}" != *"${text}"* ]] || fail "${label}: the script holds it more than once"
}

check_statements() {
  # The installed DeepStream is asked for under the name the helper reads out
  # of the installed HStream, and anything but an installed package ends the
  # installation.  The name is assigned in one place, from that call.
  expect_statement "the DeepStream package checked after installing" \
    '    $deepStreamPackage = Get-WslDeepStreamPackage -Name $DistroName -Helper $helperLinux
    $deepStreamState = Get-WslPackageState -Name $DistroName -Package $deepStreamPackage
    if ($deepStreamState.Status -ne "install ok installed") {
        throw "Unexpected installed DeepStream package state: $deepStreamPackage $($deepStreamState.Status) $($deepStreamState.Version)"
    }'
  expect_equal "$(grep -cE '^[[:space:]]*\$deepStreamPackage[[:space:]]*=' "${POWERSHELL_SCRIPT}")" 1 \
    "the places the checked package's name is assigned"
  expect_statement "the question asked of the helper" \
    '    $output = @(& $WslExecutable --distribution $Name --user root -- `
        bash $Helper --print-deepstream-requirement)
    $code = $LASTEXITCODE
    if ($code -ne 0) {
        throw "Unable to read which DeepStream package the HStream installed inside $Name requires (exit $code)."
    }
    foreach ($line in $output) {
        $normalized = ($line -replace [char]0, "").Trim()
        if ($normalized -cmatch '"'"'^(deepstream-[0-9]+(\.[0-9]+)*) \S+ \S+$'"'"') {
            return $Matches[1]
        }
    }
    throw "The HStream installed inside $Name does not name the DeepStream package it requires."'

  # The release the installer was built for words one message and decides
  # nothing: these are all the lines that read it.
  expect_equal "$(grep -F '$DeepStreamRelease' "${POWERSHELL_SCRIPT}" | sed 's/^ *//')" \
    '[string]$DeepStreamRelease = ""
if ($DeepStreamRelease -and $DeepStreamRelease -notmatch '"'"'^[0-9]+(\.[0-9]+)*$'"'"') {
if ($DeepStreamRelease) {
throw "Select the local DeepStream $DeepStreamRelease Debian package that HStream $VersionTag requires."' \
    "the lines that read the release the installer was built for"
  # It arrives as the script's last parameter, and anything but a release
  # number ends the installation.
  expect_statement "the parameter the release arrives in" \
    '    [string]$DeepStreamRelease = ""
)'
  expect_statement "the test of the release the installer was built for" \
    '    if ($DeepStreamRelease -and $DeepStreamRelease -notmatch '"'"'^[0-9]+(\.[0-9]+)*$'"'"') {
        throw "DeepStreamRelease must be a DeepStream release number (digits and dots)."
    }'

  # The helper judges the selection, the one the user made and the HStream
  # package just downloaded, its refusal ends the installation, and Ubuntu is
  # prepared only after it: one statement after the other, as here.
  expect_statement "the check of the selection, and what follows it" \
    '    $helperLinux = Get-WslPath $helperWindows
    $hstreamLinux = Get-WslPath $hstreamDeb
    $deepstreamLinux = Get-WslPath (Resolve-Path -LiteralPath $DeepStreamDeb).Path
    Write-Stage "Checking the selected DeepStream package against HStream $VersionTag"
    Invoke-Checked -FilePath $WslExecutable -ArgumentList @(
        "--distribution", $DistroName, "--user", "root", "--", "bash", $helperLinux,
        "--check-artifacts", "--deepstream-deb=$deepstreamLinux", "--hstream-deb=$hstreamLinux"
    ) | Out-Null

    Initialize-HStreamDistro

    Write-Stage "Installing DeepStream and HStream inside $DistroName"'
  # Called from that one place, however a call is written: every line outside
  # the comments that names the function, less the line that defines it.
  expect_equal "$(grep -vE '^[[:space:]]*#' "${POWERSHELL_SCRIPT}" | grep -F 'Initialize-HStreamDistro' \
    | grep -cvxF 'function Initialize-HStreamDistro {')" 1 "the places Ubuntu is prepared"

  # An empty selection is tested for before Test-Path is asked: Windows
  # PowerShell 5.1 does not bind an empty path.
  expect_statement "the test for an empty selection" \
    '    if ([string]::IsNullOrWhiteSpace($DeepStreamDeb) -or
        -not (Test-Path -LiteralPath $DeepStreamDeb -PathType Leaf)) {
        if ($DeepStreamRelease) {
            throw "Select the local DeepStream $DeepStreamRelease Debian package that HStream $VersionTag requires."
        }
        throw "Select the local DeepStream Debian package that HStream $VersionTag requires. The HStream package of that release states which DeepStream release it needs."
    }
    Ensure-WslPlatform'
}

# ---------------------------------------------------------------------------
# The script's functions, run.

pwsh="${HSTREAM_TEST_PWSH:-$(command -v pwsh || true)}"
if [[ -z "${pwsh}" ]]; then
  check_statements
  echo "hstream_wsl_test: SKIPPING the PowerShell cases: no pwsh on PATH and HSTREAM_TEST_PWSH is not set. The script's statements were compared; nothing of it ran." >&2
  echo "hstream_wsl_test: PASS (statements only)"
  exit 0
fi
[[ -x "${pwsh}" ]] || fail "HSTREAM_TEST_PWSH names no program: ${pwsh}"
if ! command -v dpkg-deb >/dev/null || ! command -v dpkg-query >/dev/null; then
  check_statements
  echo "hstream_wsl_test: SKIPPING the PowerShell cases: dpkg is unavailable, and the stand-in wsl runs the Debian helper. The script's statements were compared; nothing of it ran." >&2
  echo "hstream_wsl_test: PASS (statements only)"
  exit 0
fi

# Resolved: the helper prints the paths it was given as readlink -f gives them.
scratch_directory \
  || fail "no directory to work in: mktemp -d made no new directory in ${TMPDIR:-/tmp}, or readlink -f did not give it back"
work="${scratch_made}"
trap 'remove_scratch_directory "${work}"' EXIT
architecture="$(dpkg --print-architecture)"
# The Ubuntu release the helper takes this host for, or nothing where it would
# refuse the host itself.  The cases that install need its host test to pass.
host_release="$(
  # shellcheck disable=SC1091
  source /etc/os-release 2>/dev/null || exit 0
  if [[ "${ID:-}" == ubuntu && ( "${VERSION_ID:-}" == 24.04 || "${VERSION_ID:-}" == 26.04 ) ]]; then
    printf '%s' "${VERSION_ID}"
  fi
)"

# make_package PATH PACKAGE VERSION DEPENDS: for this host, as the installer's
# packages are for the Ubuntu 24.04 distribution it creates.
make_package() {
  local path="$1" package="$2" version="$3" depends="$4"
  local root
  root="${work}/package/$(basename "${path}")"
  mkdir -p "${root}/DEBIAN"
  {
    printf 'Package: %s\nVersion: %s\nArchitecture: %s\n' "${package}" "${version}" "${architecture}"
    printf 'Maintainer: test <test@example.invalid>\nDescription: hstream_wsl_test fixture\n'
    if [[ -n "${depends}" ]]; then printf 'Depends: %s\n' "${depends}"; fi
    if [[ "${package}" == hstream ]]; then printf 'X-HStream-Target-Ubuntu: %s\n' "${host_release:-24.04}"; fi
  } >"${root}/DEBIAN/control"
  dpkg-deb --build --root-owner-group "${root}" "${path}" >/dev/null
}
for release in 9.1 9.2 10.3; do
  minor="${release#*.}"
  make_package "${work}/hstream-needs-${release}.deb" hstream 1.2.3 \
    "libc6 (>= 2.38), deepstream-${release} (>= ${release}.0-1), deepstream-${release} (<< ${release%%.*}.$((minor + 1))~), hugin-tools"
  make_package "${work}/deepstream-${release}.deb" "deepstream-${release}" "${release}.0-1" ""
done

# PowerShell gets a home and a temporary directory of its own and no telemetry:
# its pipes and sockets, and the temporary directories dpkg-deb makes for the
# helper under it, stay in this test's directory.  What still goes elsewhere
# is the line PowerShell sends the system log when it starts.  The two memory
# settings bound what it reserves, not what it uses: left alone it reserves a
# quarter of a terabyte of address space, and a test of an edited script is
# run under an address-space limit.
powershell() {
  env -i PATH=/usr/bin:/bin HOME="${work}/home" TMPDIR="${work}/tmp" TERM=dumb LANG=C.UTF-8 \
    POWERSHELL_TELEMETRY_OPTOUT=1 POWERSHELL_UPDATECHECK=Off DOTNET_CLI_TELEMETRY_OPTOUT=1 \
    DOTNET_GCRegionRange=0x40000000 MALLOC_ARENA_MAX=2 \
    "${pwsh}" -NoLogo -NoProfile -NonInteractive "$@"
}
mkdir "${work}/home" "${work}/tmp"
powershell_version="$(powershell -Command '$PSVersionTable.PSVersion.ToString()' 2>&1)" \
  || fail "${pwsh} does not start: ${powershell_version}"

# run_case NAME RELEASE-PACKAGE [HARNESS ARGUMENT...]: one run of the harness in
# a scenario of its own.  Its RESULT line is in case_result, everything it
# printed in ${work}/NAME.output, the calls it made in ${work}/NAME/trace.
# Three settings, each for the next case only: case_installed is the dpkg
# database the distribution starts with (empty: nothing installed),
# case_helper the helper the installer carries (the repository's), and
# case_deepstream what an installation leaves of DeepStream (installed).
case_installed=""
case_helper="${HELPER}"
case_deepstream=""
run_case() {
  local name="$1" package="$2"
  shift 2
  local scenario="${work}/${name}"
  rm -rf "${scenario}"
  mkdir -p "${scenario}/admin/info" "${scenario}/admin/updates"
  printf '%s' "${case_installed}" >"${scenario}/admin/status"
  if [[ -n "${case_deepstream}" ]]; then
    printf '%s\n' "${case_deepstream}" >"${scenario}/deepstream-after-installation"
  fi
  : >"${scenario}/distro-registered"
  : >"${scenario}/trace"
  powershell -File "${SCRIPT_DIR}/hstream_wsl_test_harness.ps1" \
    -Script "${POWERSHELL_SCRIPT}" -Helper "${case_helper}" -Scenario "${scenario}" \
    -Wsl "${SCRIPT_DIR}/hstream_wsl_test_wsl.sh" -ReleasePackage "${package}" "$@" \
    >"${work}/${name}.output" 2>&1 || fail "${name}: PowerShell ended with status $?: $(cat "${work}/${name}.output")"
  case_result="$(grep '^RESULT: ' "${work}/${name}.output" | tail -n 1 || true)"
  [[ -n "${case_result}" ]] || fail "${name}: the harness printed no result: $(cat "${work}/${name}.output")"
  case_installed=""
  case_helper="${HELPER}"
  case_deepstream=""
}
# trace_line NAME TEXT: the number of the first line of the case's trace that
# holds TEXT, or nothing.
trace_line() {
  grep -nF -- "$2" "${work}/$1/trace" | head -n 1 | cut -d: -f1 || true
}
# expect_order NAME TEXT...: each TEXT is in the trace, in this order.
expect_order() {
  local name="$1" previous=0 line text
  shift
  for text in "$@"; do
    line="$(trace_line "${name}" "${text}")"
    [[ -n "${line}" ]] || fail "${name}: no '${text}' in what ran: $(cat "${work}/${name}/trace")"
    [[ "${line}" -gt "${previous}" ]] || fail "${name}: '${text}' ran too early: $(cat "${work}/${name}/trace")"
    previous="${line}"
  done
}
expect_absent() {
  local name="$1" text
  shift
  for text in "$@"; do
    [[ -z "$(trace_line "${name}" "${text}")" ]] \
      || fail "${name}: '${text}' ran: $(cat "${work}/${name}/trace")"
  done
}

# A selection the helper refuses ends the installation at the check, before
# Ubuntu is prepared and before anything is installed.  The helper refuses it
# before it looks at this host, so this case runs wherever PowerShell does.
run_case refused "${work}/hstream-needs-9.2.deb" -Selected "${work}/deepstream-9.1.deb" -Release 9.2
[[ "${case_result}" == "RESULT: threw: "*"exited with code 1" ]] \
  || fail "a 9.1 selection for an HStream that needs 9.2 ended: ${case_result}"
grep -qF "needs deepstream-9.2, but this is deepstream-9.1" "${work}/refused.output" \
  || fail "the helper's refusal was not shown: $(cat "${work}/refused.output")"
expect_order refused \
  "stage: Checking the selected DeepStream package against HStream v1.2.3" \
  "install-hstream-deb --check-artifacts --deepstream-deb=${work}/deepstream-9.1.deb --hstream-deb="
expect_absent refused "Initialize-HStreamDistro" "stage: Installing DeepStream and HStream" "dpkg-query"

# An empty selection, and one that names no file, are answered with what to
# select, before WSL is touched.  The release is named when the installer was
# built with one.
for selected in "" "${work}/not-there.deb"; do
  run_case unselected "${work}/hstream-needs-9.2.deb" -Selected "${selected}"
  expect_equal "${case_result}" \
    "RESULT: threw: Select the local DeepStream Debian package that HStream v1.2.3 requires. The HStream package of that release states which DeepStream release it needs." \
    "the answer to the selection '${selected}' of an installer built without a release"
  [[ ! -s "${work}/unselected/trace" ]] || fail "the selection '${selected}' started: $(cat "${work}/unselected/trace")"
  run_case unselected "${work}/hstream-needs-9.2.deb" -Selected "${selected}" -Release 9.2
  expect_equal "${case_result}" \
    "RESULT: threw: Select the local DeepStream 9.2 Debian package that HStream v1.2.3 requires." \
    "the answer to the selection '${selected}' of an installer built for 9.2"
done
run_case bad-release "${work}/hstream-needs-9.2.deb" -Selected "${work}/deepstream-9.2.deb" -Release '9.2"; x'
expect_equal "${case_result}" "RESULT: threw: DeepStreamRelease must be a DeepStream release number (digits and dots)." \
  "the answer to a release that is not a number"

# The helper's answer for the installed HStream, by itself: a helper that fails
# is not read as an answer, and an answer of another shape names no package.
# installed_hstream DEPENDS: a dpkg database holding an installed HStream.
installed_hstream() {
  printf 'Package: hstream\nStatus: install ok installed\nArchitecture: %s\nVersion: 1.2.3\nDepends: %s\n' \
    "${architecture}" "$1"
  printf 'Maintainer: test <test@example.invalid>\nDescription: fixture\n\n'
}
while IFS='|' read -r name depends expected; do
  case_installed="$(installed_hstream "${depends}")"$'\n\n'
  run_case "${name}" "${work}/hstream-needs-9.2.deb" -Call Get-WslDeepStreamPackage
  expect_equal "${case_result}" "RESULT: ${expected}" "what is made of the helper's answer (${name})"
done <<'CASES'
asked-9.2|libc6 (>= 2.38), deepstream-9.2 (>= 9.2.0-1), deepstream-9.2 (<< 9.3~)|returned: deepstream-9.2
asked-10.3|deepstream-10.3 (>= 10.3.0-1), deepstream-10.3 (<< 10.4~)|returned: deepstream-10.3
asked-none|libc6 (>= 2.38)|threw: Unable to read which DeepStream package the HStream installed inside HStream requires (exit 1).
asked-two|deepstream-9.1 (>= 9.1.0-1), deepstream-9.2 (<< 9.3~)|threw: Unable to read which DeepStream package the HStream installed inside HStream requires (exit 1).
CASES
grep -qF "does not declare which DeepStream release it needs" "${work}/asked-none.output" \
  || fail "the helper's refusal was not shown: $(cat "${work}/asked-none.output")"
run_case asked-not-installed "${work}/hstream-needs-9.2.deb" -Call Get-WslDeepStreamPackage
expect_equal "${case_result}" \
  "RESULT: threw: Unable to read which DeepStream package the HStream installed inside HStream requires (exit 1)." \
  "what is made of the helper's answer where HStream is not installed"
printf '#!/bin/bash\necho "DeepStream, whichever"\n' >"${work}/helper-with-another-answer.sh"
case_installed="$(installed_hstream "libc6 (>= 2.38)")"$'\n\n'
case_helper="${work}/helper-with-another-answer.sh"
run_case asked-other "${work}/hstream-needs-9.2.deb" -Call Get-WslDeepStreamPackage
expect_equal "${case_result}" \
  "RESULT: threw: The HStream installed inside HStream does not name the DeepStream package it requires." \
  "what is made of a helper that says something else"

if [[ -z "${host_release}" ]]; then
  check_statements
  echo "hstream_wsl_test: SKIPPING the installations: the helper's host test passes on Ubuntu 24.04 and 26.04 only." >&2
  echo "hstream_wsl_test: PASS (PowerShell ${powershell_version}; no installation)"
  exit 0
fi

# An installation runs the check, prepares Ubuntu, installs, and then asks
# dpkg-query for the DeepStream package the helper names for the installed
# HStream: the release that package declares, whatever release the installer
# was built for, and with no release when it was built without one.
#   NAME                   package declares   installer built for
while read -r name declared built_for; do
  arguments=(-Selected "${work}/deepstream-${declared}.deb")
  if [[ "${built_for}" != none ]]; then arguments+=(-Release "${built_for}"); fi
  run_case "${name}" "${work}/hstream-needs-${declared}.deb" "${arguments[@]}"
  expect_equal "${case_result}" "RESULT: completed" \
    "an installation of an HStream that needs ${declared} by an installer built for ${built_for}: $(cat "${work}/${name}.output")"
  expect_order "${name}" \
    "stage: Checking the selected DeepStream package against HStream v1.2.3" \
    "install-hstream-deb --check-artifacts --deepstream-deb=${work}/deepstream-${declared}.deb --hstream-deb=" \
    "Initialize-HStreamDistro" \
    "stage: Installing DeepStream and HStream inside HStream" \
    "install-hstream-deb --deepstream-deb=${work}/deepstream-${declared}.deb --hstream-deb=" \
    "stage: Validating installed packages and launchers" \
    "dpkg-query --status hstream" \
    "install-hstream-deb --print-deepstream-requirement" \
    "dpkg-query --status deepstream-${declared}" \
    "Set-HStreamVideoImportDirectory" \
    "wsl --terminate HStream" \
    "stage: HStream v1.2.3 is installed."
  # That package, whole, and no other.
  expect_equal "$(grep -F 'dpkg-query --status deepstream' "${work}/${name}/trace")" \
    "wsl --distribution HStream --user root -- dpkg-query --status deepstream-${declared}" \
    "what dpkg-query is asked about DeepStream (${name})"
done <<'CASES'
needs-9.2-built-for-9.2   9.2   9.2
needs-9.2-built-without   9.2   none
needs-9.2-built-for-9.1   9.2   9.1
needs-9.1-built-for-9.1   9.1   9.1
needs-10.3-built-without  10.3  none
CASES

# An installation that does not leave that package installed fails, and never
# says that HStream is installed: dpkg has no record of the package, or keeps
# it as removed with its configuration left behind.
#   NAME | what became of DeepStream | how the script ends
while IFS='|' read -r name outcome expected; do
  case_deepstream="${outcome}"
  run_case "${name}" "${work}/hstream-needs-9.2.deb" -Selected "${work}/deepstream-9.2.deb" -Release 9.2
  expect_equal "${case_result}" "RESULT: threw: ${expected}" \
    "an installation that leaves DeepStream ${outcome}: $(cat "${work}/${name}.output")"
  expect_order "${name}" \
    "stage: Installing DeepStream and HStream inside HStream" \
    "stage: Validating installed packages and launchers" \
    "install-hstream-deb --print-deepstream-requirement" \
    "dpkg-query --status deepstream-9.2"
  expect_absent "${name}" "stage: HStream v1.2.3 is installed." "Set-HStreamVideoImportDirectory" "wsl --terminate"
done <<'CASES'
left-absent|absent|Unable to query package deepstream-9.2 inside HStream (exit 1).
left-removed|removed|Unexpected installed DeepStream package state: deepstream-9.2 deinstall ok config-files 9.2.0-1
CASES

check_statements
echo "hstream_wsl_test: PASS (PowerShell ${powershell_version})"
