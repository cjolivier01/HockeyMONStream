#!/usr/bin/env bash
# shellcheck disable=SC2016 # The $ and ${} in single quotes are PowerShell's and NSIS's own.
# The Windows/WSL installer asks for a DeepStream package before it has
# downloaded the HStream package that states which one.  So its build is told:
# make_windows_installer.sh --hstream-deb reads the release from the package
# the installer will download, and the installer's texts name it.  This holds
# that reading, the texts, and that neither Windows file names a release.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
NSIS_SCRIPT="${SCRIPT_DIR}/../packaging/windows/HStreamWslInstaller.nsi"
POWERSHELL_SCRIPT="${SCRIPT_DIR}/../packaging/windows/hstream-wsl.ps1"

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

# Nothing here may sign.  The builder signs whenever these name a certificate,
# and a release host's account can carry the release's own.
unset WINDOWS_SIGNING_PKCS12 WINDOWS_SIGNING_PASSWORD_FILE WINDOWS_SIGNING_CA_FILE \
  WINDOWS_SIGNING_TIMESTAMP_URL

# Neither file may name a DeepStream release, in a text or in a check: the
# release an installation needs is the one its HStream package declares.
for windows_file in "${NSIS_SCRIPT}" "${POWERSHELL_SCRIPT}"; do
  if named="$(grep -nE '[Dd]eep[Ss]tream[ _-]?[0-9]' "${windows_file}")"; then
    fail "$(basename "${windows_file}") names a DeepStream release: ${named}"
  fi
done
# The installed DeepStream is looked up under the name the helper reads out of
# the installed HStream, and a wrong selection is refused by the helper before
# Ubuntu is prepared.
grep -qF 'bash $Helper --print-deepstream-requirement)' "${POWERSHELL_SCRIPT}" \
  || fail "the PowerShell script does not ask the helper which DeepStream the installed HStream requires"
grep -qF 'Get-WslPackageState -Name $DistroName -Package $deepStreamPackage' "${POWERSHELL_SCRIPT}" \
  || fail "the PowerShell script does not check the DeepStream package the helper named"
check_line="$(grep -nF '"--check-artifacts", "--deepstream-deb=$deepstreamLinux", "--hstream-deb=$hstreamLinux"' \
  "${POWERSHELL_SCRIPT}" | cut -d: -f1)"
[[ -n "${check_line}" ]] || fail "the PowerShell script does not ask the helper to check the selected artifacts"
# Counted in Install-HStream only: the function is defined above it.
prepare_line="$(grep -nE '^    Initialize-HStreamDistro$' "${POWERSHELL_SCRIPT}" | cut -d: -f1)"
[[ -n "${prepare_line}" && "${check_line}" -lt "${prepare_line}" ]] \
  || fail "the selected DeepStream package is checked on line ${check_line}, after Ubuntu is prepared on line ${prepare_line:-?}"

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

if ! command -v dpkg-deb >/dev/null; then
  echo "make_windows_installer_test: SKIPPING the builds (dpkg-deb unavailable)" >&2
  echo "make_windows_installer_test: PASS"
  exit 0
fi

work="$(mktemp -d)"
trap 'rm -rf "${work}"' EXIT

# A tree of this test's own, laid out as the repository is, because the
# builder finds everything from where it is.  The two Windows files, the
# builder and the helper are the repository's; what the installer only
# carries (licence texts, the icon's drawing) is a stand-in.
tree="${work}/tree"
mkdir -p "${tree}/scripts" "${tree}/packaging/windows" "${tree}/third_party" "${tree}/src/apps/hstream-ui"
cp "${SCRIPT_DIR}/make_windows_installer.sh" "${SCRIPT_DIR}/install_deb.sh" "${tree}/scripts/"
cp "${NSIS_SCRIPT}" "${POWERSHELL_SCRIPT}" "${tree}/packaging/windows/"
for carried in LICENSE.md LICENSING.md third_party/DeepStream-Yolo-LICENSE.txt \
  third_party/DeepStream-samples-MIT.txt; do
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
    bash "${builder}" --version v1.2.3 --output-dir "${work}/out/${name}" "$@" 2>&1)" || build_status=$?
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
