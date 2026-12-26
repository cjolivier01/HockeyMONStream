#!/usr/bin/env bash
# Three tests make a directory of their own with mktemp -d and remove it when
# they end: deploy_test.sh, make_windows_installer_test.sh and
# packaging/windows/hstream_wsl_test.sh.  They once resolved the name with
# readlink -f before they looked at it.  With uutils coreutils, which Ubuntu
# 26.04 has, readlink -f of an empty name is the current directory with status
# 0.  So where mktemp made nothing, such a test removed the directory it was
# started in: a checkout, when it was started from one.
#
# This starts each of the three where mktemp cannot make a directory (a TMPDIR
# that does not exist), from a directory that holds a marker, with a readlink
# first on PATH that answers an empty name as uutils does, so that the case
# means the same with GNU coreutils.  The test has to fail with a message, and
# the marker has to be there afterwards.
#
# It then takes the two functions each test makes and removes its directory
# with, out of the test's own text, and asks them for what must never be
# removed.  There rm is a stand-in that writes down what it was asked for and
# removes nothing, so that a guard that is gone shows and costs nothing.
#
# Everything here happens in a directory this test makes for it.  Do not start
# one of the three by hand from a checkout to see the same.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
tests=("${SCRIPT_DIR}/deploy_test.sh" "${SCRIPT_DIR}/make_windows_installer_test.sh"
  "${SCRIPT_DIR}/../packaging/windows/hstream_wsl_test.sh")

fail() {
  echo "FAIL: $*" >&2
  exit 1
}

# This test's own directory.  A plain assignment: where mktemp fails, the
# script ends here, before anything is made or removed.
sandbox="$(mktemp -d)"
[[ "${sandbox}" == /*/* && -d "${sandbox}" && ! -L "${sandbox}" ]] || fail "mktemp -d gave no directory: '${sandbox}'"
trap 'rm -rf -- "${sandbox}"' EXIT

real_readlink="$(command -v readlink)"
mkdir "${sandbox}/uutils" "${sandbox}/recording" "${sandbox}/tmp" "${sandbox}/elsewhere"
cat >"${sandbox}/uutils/readlink" <<STAND_IN
#!/bin/sh
# readlink as uutils coreutils 0.10.0 answers an empty name: the current
# directory, status 0.  Anything else goes to the readlink of this host.
for name in "\$@"; do :; done
if [ "\$#" -gt 0 ] && [ -z "\${name}" ]; then
  pwd
  exit 0
fi
exec "${real_readlink}" "\$@"
STAND_IN
cat >"${sandbox}/recording/rm" <<STAND_IN
#!/bin/sh
# Writes down what it was asked to remove, and removes nothing.
printf '%s\n' "\$*" >>"${sandbox}/asked-to-remove"
STAND_IN
chmod +x "${sandbox}/uutils/readlink" "${sandbox}/recording/rm"
(cd "${sandbox}" && [[ "$(PATH="${sandbox}/uutils:${PATH}" readlink -f "")" == "${sandbox}" ]]) \
  || fail "the stand-in readlink does not answer an empty name with the current directory"

for test_script in "${tests[@]}"; do
  name="$(basename "${test_script}")"
  [[ -f "${test_script}" ]] || fail "${test_script} is not there"

  # 1. The test itself, where mktemp cannot make a directory.
  started="${sandbox}/started-in/${name}"
  mkdir -p "${started}"
  echo "not this test's to remove" >"${started}/marker"
  status=0
  (
    cd "${started}"
    # HSTREAM_TEST_PWSH: hstream_wsl_test.sh makes its directory only where it
    # was given a PowerShell.  It fails before it would start this one.
    PATH="${sandbox}/uutils:${PATH}" TMPDIR="${sandbox}/no-such-directory" HSTREAM_TEST_PWSH="$(type -P true)" \
      bash "${test_script}"
  ) >"${sandbox}/${name}.out" 2>&1 || status=$?
  [[ -f "${started}/marker" ]] \
    || fail "${name} removed the directory it was started in, where mktemp could not make one: $(tail -n 3 "${sandbox}/${name}.out")"
  [[ "$(find "${started}" -mindepth 1)" == "${started}/marker" ]] \
    || fail "${name} left files in the directory it was started in: $(find "${started}" -mindepth 1 | paste -sd' ' -)"
  [[ "${status}" -ne 0 ]] || fail "${name} passed where mktemp could not make a directory"
  grep -q -e 'no directory to work in' -e 'mktemp' "${sandbox}/${name}.out" \
    || fail "${name} failed without saying that it had no directory: $(tail -n 3 "${sandbox}/${name}.out")"

  # 2. Its two functions, taken from its text.
  functions="$(sed -n '/^scratch_directory() {$/,/^}$/p; /^remove_scratch_directory() {$/,/^}$/p' "${test_script}")"
  [[ "$(grep -c '^}$' <<<"${functions}")" == 2 ]] || fail "${name} no longer has the two functions this reads"
  # shellcheck disable=SC2016 # The texts looked for are the test's own.
  grep -qF 'readlink -f "$(mktemp' "${test_script}" && fail "${name} resolves a name before it has looked at it"
  # The directory is removed through the second function alone: by the trap,
  # and nowhere by an rm of its own.
  # shellcheck disable=SC2016
  directory_variable="$(sed -n 's/^ *\([a-z_]*\)="$(scratch_directory)" \\$/\1/p' "${test_script}")"
  [[ -n "${directory_variable}" && "${directory_variable}" != *$'\n'* ]] \
    || fail "${name} no longer takes one directory from scratch_directory: '${directory_variable}'"
  grep -qxF "  trap 'remove_scratch_directory \"\${${directory_variable}}\"' EXIT" "${test_script}" \
    || grep -qxF "trap 'remove_scratch_directory \"\${${directory_variable}}\"' EXIT" "${test_script}" \
    || fail "${name} does not remove \${${directory_variable}} through remove_scratch_directory when it ends"
  grep -qE "rm -r[f ]*(-- )?\"?\\\$\{${directory_variable}\}\"?\$" "${test_script}" \
    && fail "${name} removes \${${directory_variable}} with an rm of its own"
  : >"${sandbox}/asked-to-remove"
  (
    eval "${functions}"
    cd "${started}"
    # Where mktemp cannot make a directory, and where it says it did and
    # prints nothing: no name comes back, with the readlink of uutils or not.
    for readlink_path in "${sandbox}/uutils:${PATH}" "${PATH}"; do
      if made="$(PATH="${readlink_path}" TMPDIR="${sandbox}/no-such-directory" scratch_directory 2>/dev/null)"; then
        fail "${name}: scratch_directory succeeded where mktemp could not make a directory"
      fi
      [[ -z "${made}" ]] || fail "${name}: scratch_directory printed '${made}' where mktemp could not make a directory"
      # shellcheck disable=SC2329 # scratch_directory calls it.
      mktemp() { :; }
      if made="$(PATH="${readlink_path}" scratch_directory)"; then
        fail "${name}: scratch_directory succeeded with a mktemp that printed nothing"
      fi
      [[ -z "${made}" ]] || fail "${name}: scratch_directory printed '${made}' with a mktemp that printed nothing"
      unset -f mktemp
    done

    # Where it can: a directory in TMPDIR, by its resolved name.
    export TMPDIR="${sandbox}/tmp"
    made="$(scratch_directory)" || fail "${name}: scratch_directory failed in a directory that exists"
    [[ -d "${made}" && "${made}" == "$("${real_readlink}" -f "${TMPDIR}")"/tmp.?* ]] \
      || fail "${name}: scratch_directory gave '${made}', not a directory mktemp made in ${TMPDIR}"

    # What remove_scratch_directory leaves alone.  rm writes down what it is
    # asked for from here on.
    PATH="${sandbox}/recording:${PATH}"
    mkdir -p "${sandbox}/elsewhere/tmp.named-like-one" "${TMPDIR}/not-named-like-one" "${made}/tmp.inside"
    ln -sfn "${made}" "${TMPDIR}/tmp.link"
    for spared in "" / . "${PWD}" "${started}" "${sandbox}" "${TMPDIR}" "${made}/" "${made}/tmp.inside" \
      "${sandbox}/elsewhere/tmp.named-like-one" "${TMPDIR}/not-named-like-one" "${TMPDIR}/tmp.link" \
      "${TMPDIR}/tmp.not-there" "tmp.relative"; do
      remove_scratch_directory "${spared}"
      [[ ! -s "${sandbox}/asked-to-remove" ]] \
        || fail "${name}: remove_scratch_directory '${spared}' asked rm for: $(cat "${sandbox}/asked-to-remove")"
    done
    # Not from inside it either: that is the current directory.
    (cd "${made}/tmp.inside" && remove_scratch_directory "${made}")
    [[ ! -s "${sandbox}/asked-to-remove" ]] \
      || fail "${name}: remove_scratch_directory removes the directory it is called in: $(cat "${sandbox}/asked-to-remove")"
    # Not what lies in another directory than TMPDIR names by then.
    TMPDIR="${sandbox}/elsewhere" remove_scratch_directory "${made}"
    [[ ! -s "${sandbox}/asked-to-remove" ]] \
      || fail "${name}: remove_scratch_directory removes a directory outside TMPDIR: $(cat "${sandbox}/asked-to-remove")"
    # And what scratch_directory made, it does remove: that one name, nothing more.
    remove_scratch_directory "${made}"
    [[ "$(cat "${sandbox}/asked-to-remove")" == "-rf -- ${made}" ]] \
      || fail "${name}: remove_scratch_directory '${made}' asked rm for: $(cat "${sandbox}/asked-to-remove")"
  )
  [[ -f "${started}/marker" ]] || fail "${name}: the marker went while its two functions were asked"
done

echo "test_scratch_directory_test: PASS"
