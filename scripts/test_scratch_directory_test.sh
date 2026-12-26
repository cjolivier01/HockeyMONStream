#!/usr/bin/env bash
# shellcheck disable=SC2016 # The $ in single quotes are the texts of the tests this reads.
# Three tests make a directory of their own with mktemp -d and remove it when
# they end: deploy_test.sh, make_windows_installer_test.sh and
# packaging/windows/hstream_wsl_test.sh.  They once resolved the name with
# readlink -f before they looked at it.  With uutils coreutils, which Ubuntu
# 26.04 has, readlink -f of an empty name is the current directory with status
# 0.  So where mktemp made nothing, such a test removed the directory it was
# started in: a checkout, when it was started from one.
#
# Each of the three now takes its directory from scratch_directory and removes
# it through remove_scratch_directory, two functions each test has in its own
# text.  This holds three things.
#
# 1. The text.  The directory comes from scratch_directory alone, the test
#    ends with a message of its own where that fails, the one EXIT trap that
#    names the directory's variable is the second function's, and no rm of
#    the test's own names that variable by itself.  A trap set through
#    another function, and an rm of "${VAR}/" or "${VAR:?}", are not seen.
# 2. The two functions, taken out of each test's text.  They are given a
#    mktemp and a readlink that answer wrongly in one way at a time, and
#    directories that are not theirs to remove.  There rm writes down what it
#    is asked for and removes nothing, so a look that is gone shows and costs
#    nothing.
# 3. Each test itself, started from a directory that holds a marker: where
#    mktemp cannot make a directory at all, and where the mktemp or the
#    readlink of the test's own scratch_directory answers wrongly.  The test
#    has to end with its own message and leave the marker and the directories
#    beside it as they were.  This half needs dpkg-deb and dpkg-query: without
#    them none of the three reaches the lines that make its own directory,
#    though deploy_test.sh still makes directories at older places.
#
# Everything here happens in a directory this test makes for it.  Do not start
# one of the three by hand from a checkout to see the same.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
tests=("${SCRIPT_DIR}/deploy_test.sh" "${SCRIPT_DIR}/make_windows_installer_test.sh"
  "${SCRIPT_DIR}/../packaging/windows/hstream_wsl_test.sh")
# The message each test ends with where it has no directory.  Only the test
# prints it: mktemp and readlink have other words.
own_message='FAIL: no directory to work in: '

fail() {
  echo "FAIL: $*" >&2
  exit 1
}

# This test's own directory.  A plain assignment: where mktemp fails, the
# script ends here, before anything is made or removed.  The name is looked
# at first and resolved then, and the resolved name has to be that same
# directory.  Resolved, because TMPDIR may be relative, and because
# deploy_test.sh, which part 3 starts in here, fails in an older case of its
# own where its TMPDIR passes through a symbolic link.
given="$(mktemp -d)"
[[ -n "${given}" && -d "${given}" && ! -L "${given}" ]] || fail "mktemp -d gave no directory: '${given}'"
sandbox="$(readlink -f -- "${given}")" || sandbox=""
if [[ "${sandbox}" != /*/* || ! "${sandbox}" -ef "${given}" ]]; then
  rmdir -- "${given}" || true
  fail "readlink -f did not give back the directory mktemp -d made: '${sandbox}' for '${given}'"
fi
trap 'rm -rf -- "${sandbox}"' EXIT

# listing DIRECTORY: what a directory holds, by names that sort the same way
# every time; nothing for one that is not there.
listing() {
  (cd -- "$1" 2>/dev/null && find . -mindepth 1 | LC_ALL=C sort) || true
}

# ---------------------------------------------------------------------------
# 1. The text.

declare -A functions_of
for test_script in "${tests[@]}"; do
  name="$(basename "${test_script}")"
  [[ -f "${test_script}" ]] || fail "${test_script} is not there"
  functions="$(sed -n '/^scratch_directory() {$/,/^}$/p; /^remove_scratch_directory() {$/,/^}$/p' "${test_script}")"
  [[ "$(grep -c '^}$' <<<"${functions}")" == 2 ]] || fail "${name} no longer has the two functions this reads"
  functions_of["${name}"]="${functions}"

  # No name is resolved before it has been looked at.
  if grep -qE '\$\([[:space:]]*readlink[^)]*\$\([[:space:]]*mktemp' "${test_script}"; then
    fail "${name} resolves what mktemp printed before it has looked at it"
  fi
  # scratch_directory is called in one place, and the test ends there with its
  # own message where the call fails.
  called="$(grep -nE '^[[:space:]]*scratch_directory([[:space:]]|$)' "${test_script}" | grep -v '() {$' || true)"
  [[ "$(grep -c . <<<"${called}")" == 1 ]] || fail "${name} calls scratch_directory in other than one place: ${called:-nowhere}"
  [[ "${called#*:}" =~ ^[[:space:]]*scratch_directory\ \\$ ]] \
    || fail "${name} calls scratch_directory in another form than this reads: ${called#*:}"
  after_call="$(sed -n "$((${called%%:*} + 1))p" "${test_script}")"
  [[ "${after_call}" =~ ^[[:space:]]*\|\|\ fail\ \"no\ directory\ to\ work\ in:\  ]] \
    || fail "${name} does not end with its own message where scratch_directory fails: ${after_call}"
  # The directory it works in is the one scratch_directory named.
  directory_variable="$(sed -n 's/^ *\([a-z_]*\)="${scratch_made}"$/\1/p' "${test_script}")"
  [[ -n "${directory_variable}" && "${directory_variable}" != *$'\n'* ]] \
    || fail "${name} no longer takes one directory from scratch_made: '${directory_variable}'"
  # Of the EXIT traps that name that variable, scratch_made or the second
  # function, there is one, and it is the second function's.  A trap set
  # through another function is not seen.
  traps="$(grep -E '^[[:space:]]*trap[[:space:]].*EXIT' "${test_script}" \
    | grep -E "remove_scratch_directory|scratch_made|\\\$\\{?${directory_variable}([^[:alnum:]_]|\$)" | sed 's/^ *//' || true)"
  [[ "${traps}" == "trap 'remove_scratch_directory \"\${${directory_variable}}\"' EXIT" ]] \
    || fail "${name} has other EXIT traps for \${${directory_variable}} than the one through remove_scratch_directory: ${traps:-none}"
  # No rm names the variable by itself, braced or not and quoted or not.  An
  # rm of something inside it is the test's own business, so "${VAR}/" is not
  # seen, and neither is "${VAR:?}".
  own_rm="$(grep -nE "(^|[^[:alnum:]_])rm[[:space:]]+([^;|&]*[[:space:]])?[\"']?\\\$\\{?(${directory_variable}|scratch_made)\\}?[\"']?([[:space:];|&')]|\$)" \
    "${test_script}" || true)"
  [[ -z "${own_rm}" ]] || fail "${name} removes \${${directory_variable}} with an rm of its own: ${own_rm}"
done

# ---------------------------------------------------------------------------
# 2. The two functions.

for test_script in "${tests[@]}"; do
  name="$(basename "${test_script}")"
  area="${sandbox}/functions/${name}"
  mkdir -p "${area}/start" "${area}/tmp/tmp.decoy00000" "${area}/elsewhere/target" "${area}/sibling"
  echo "not this test's to remove" >"${area}/start/marker"
  echo "not this test's to remove" >"${area}/sibling/kept"
  echo "not this test's to remove" >"${area}/tmp/tmp.decoy00000/kept"
  ln -s "${area}/tmp" "${area}/linked-tmp"
  asked="${area}/asked-to-remove"
  : >"${asked}"
  (
    cd "${area}/start"
    mkdir -- -x relative-tmp tmp.d
    eval "${functions_of[${name}]}"

    # rm writes down what it is asked for.  mktemp and readlink answer as the
    # two variables say: real is the command of this host.
    rm() { printf '%s\n' "$*" >>"${asked}"; }
    # shellcheck disable=SC2329 # scratch_directory calls it.
    mktemp() {
      case "${mktemp_gives}" in
        real) command mktemp "$@" ;;
        fails) return 1 ;;
        nothing) return 0 ;;
        makes-one-and-fails)
          command mktemp "$@"
          return 1
          ;;
        *) printf '%s\n' "${mktemp_gives}" ;;
      esac
    }
    # shellcheck disable=SC2329 # scratch_directory calls it.
    readlink() {
      case "${readlink_gives}" in
        real) command readlink "$@" ;;
        # uutils coreutils 0.10.0: an empty name is the current directory.
        uutils) if [[ -z "${*: -1}" ]]; then pwd; else command readlink "$@"; fi ;;
        fails) return 1 ;;
        right-and-fails)
          command readlink "$@"
          return 1
          ;;
        as-given) printf '%s\n' "${*: -1}" ;;
        two-lines)
          command readlink "$@"
          echo second
          ;;
        *) printf '%s\n' "${readlink_gives}" ;;
      esac
    }

    # refused WHAT [leaves-what-mktemp-made]: with that mktemp and readlink,
    # scratch_directory fails, names nothing, asks rm for nothing, and leaves
    # in TMPDIR what was there.
    refused() {
      local before
      before="$(listing "${TMPDIR}")"
      unset scratch_made
      if scratch_directory 2>/dev/null; then
        fail "${name}: scratch_directory took '${scratch_made:-}' where $1"
      fi
      [[ -z "${scratch_made:-}" ]] || fail "${name}: scratch_directory named '${scratch_made}' and failed, where $1"
      [[ ! -s "${asked}" ]] || fail "${name}: scratch_directory asked rm for '$(cat "${asked}")' where $1"
      [[ "${2:-}" == leaves-what-mktemp-made || "$(listing "${TMPDIR}")" == "${before}" ]] \
        || fail "${name}: scratch_directory changed what ${TMPDIR} holds where $1: $(listing "${TMPDIR}" | paste -sd' ' -)"
    }

    # What mktemp can give that is not a new directory of its own in TMPDIR.
    export TMPDIR="${area}/tmp"
    readlink_gives=uutils
    mktemp_gives=fails refused "mktemp fails"
    mktemp_gives=nothing refused "mktemp prints nothing and succeeds"
    mktemp_gives=makes-one-and-fails refused "mktemp makes a directory, names it and fails" leaves-what-mktemp-made
    mktemp_gives="${PWD}" refused "mktemp names the current directory"
    mktemp_gives=. refused "mktemp names ."
    mktemp_gives=/ refused "mktemp names /"
    mktemp_gives="${area}/sibling" refused "mktemp names a directory beside the current one"
    mktemp_gives="${TMPDIR}/tmp.decoy00000" refused "mktemp names a directory in TMPDIR that holds a file"
    mkdir "${TMPDIR}/scratch.named-otherwise"
    mktemp_gives="${TMPDIR}/scratch.named-otherwise" refused "mktemp names a new directory that is not named tmp.*"
    mkdir "${area}/elsewhere/tmp.outside000"
    mktemp_gives="${area}/elsewhere/tmp.outside000" refused "mktemp names a new directory outside TMPDIR"
    : >"${TMPDIR}/tmp.afile00000"
    mktemp_gives="${TMPDIR}/tmp.afile00000" refused "mktemp names a file"
    ln -s "${area}/elsewhere/target" "${TMPDIR}/tmp.alink00000"
    mktemp_gives="${TMPDIR}/tmp.alink00000" refused "mktemp names a link to an empty directory elsewhere"
    mktemp_gives="${TMPDIR}/tmp.notthere00" refused "mktemp names a directory that is not there"
    TMPDIR=tmp.d mktemp_gives=tmp.d refused "mktemp names TMPDIR itself, written without a directory"

    # What readlink can give that is not the same directory by an absolute
    # name.  What mktemp made is gone afterwards.
    mktemp_gives=real
    readlink_gives=fails refused "readlink fails"
    readlink_gives=right-and-fails refused "readlink names the directory and fails"
    readlink_gives=two-lines refused "readlink prints two lines"
    readlink_gives=/ refused "readlink names /"
    readlink_gives="${PWD}" refused "readlink names the current directory"
    readlink_gives="${area}/sibling" refused "readlink names a directory beside the current one"
    readlink_gives="${TMPDIR}/tmp.decoy00000" refused "readlink names another directory in TMPDIR"
    TMPDIR=relative-tmp readlink_gives=as-given refused "readlink gives a relative name back as it is"
    TMPDIR=-x readlink_gives="${area}/sibling" refused "readlink names another directory, with a TMPDIR named -x"

    # Where both answer truly: a new, empty directory in TMPDIR by its
    # resolved name, however TMPDIR is written.
    mktemp_gives=real
    readlink_gives=real
    for tmpdir in "${area}/tmp" "${area}/linked-tmp" "${area}/tmp//" "${area}/tmp/." relative-tmp ./relative-tmp -x; do
      unset scratch_made
      TMPDIR="${tmpdir}" scratch_directory || fail "${name}: scratch_directory failed with TMPDIR=${tmpdir}"
      [[ "${scratch_made}" == "$(cd -- "${tmpdir}" && pwd -P)"/tmp.?* && -d "${scratch_made}" && ! -L "${scratch_made}" ]] \
        || fail "${name}: with TMPDIR=${tmpdir} scratch_directory named '${scratch_made}', not a directory in it by its resolved name"
      [[ -z "$(listing "${scratch_made}")" ]] || fail "${name}: the directory scratch_directory made is not empty"
      command rmdir -- "${scratch_made}"
    done
    [[ ! -s "${asked}" ]] || fail "${name}: scratch_directory asked rm for: $(cat "${asked}")"

    # remove_scratch_directory, with a directory made in this run.
    export TMPDIR="${area}/tmp"
    unset scratch_made
    mkdir "${TMPDIR}/tmp.another000"
    remove_scratch_directory "${TMPDIR}/tmp.another000"
    [[ ! -s "${asked}" ]] || fail "${name}: remove_scratch_directory removes a directory where none was made in this run: $(cat "${asked}")"
    scratch_directory || fail "${name}: scratch_directory failed in a directory that exists"
    made="${scratch_made}"
    mkdir "${made}/inside" "${made}/tmp.inside0000"
    # Not what is not that directory, whatever it is named like and wherever it lies.
    for spared in "" / . "${PWD}" "${area}" "${sandbox}" "${TMPDIR}" "${made}/inside" "${made}/tmp.inside0000" \
      "${TMPDIR}/tmp.another000" "${TMPDIR}/tmp.decoy00000" "${TMPDIR}/tmp.afile00000" "${TMPDIR}/tmp.alink00000" \
      "${TMPDIR}/tmp.notthere00" "${area}/elsewhere/tmp.outside000" tmp.d; do
      remove_scratch_directory "${spared}"
      [[ ! -s "${asked}" ]] \
        || fail "${name}: remove_scratch_directory '${spared}' asked rm for: $(cat "${asked}")"
    done
    # Not from inside it, however the directory is written: that would remove
    # the current directory or one that holds it.
    for written in "${made}" "${TMPDIR}//${made##*/}" "${TMPDIR}/./${made##*/}" "${TMPDIR}/../tmp/${made##*/}" \
      "${area}/linked-tmp/${made##*/}"; do
      for inside in "${made}" "${made}/inside"; do
        (cd "${inside}" && remove_scratch_directory "${written}")
        [[ ! -s "${asked}" ]] \
          || fail "${name}: remove_scratch_directory '${written}', called in ${inside}, asked rm for: $(cat "${asked}")"
      done
    done
    # Not where the current directory cannot be told: one that was removed.
    mkdir "${made}/gone"
    (cd "${made}/gone" && command rmdir "${made}/gone" && remove_scratch_directory "${made}" 2>/dev/null)
    [[ ! -s "${asked}" ]] \
      || fail "${name}: remove_scratch_directory, called in a directory that is gone, asked rm for: $(cat "${asked}")"
    # From anywhere else it removes that directory, by its resolved name,
    # however it was written and whatever TMPDIR is by then.
    for written in "${made}" "${TMPDIR}//${made##*/}" "${TMPDIR}/./${made##*/}" "${area}/linked-tmp/${made##*/}" \
      "../tmp/${made##*/}"; do
      : >"${asked}"
      TMPDIR="${area}/no-such-directory" remove_scratch_directory "${written}"
      [[ "$(cat "${asked}")" == "-rf -- ${made}" ]] \
        || fail "${name}: remove_scratch_directory '${written}' asked rm for '$(cat "${asked}")', not for the directory made"
    done
    : >"${asked}"
    # Not once a file or a link stands where the directory was made.
    command rmdir "${made}/inside" "${made}/tmp.inside0000" "${made}"
    : >"${made}"
    remove_scratch_directory "${made}"
    [[ ! -s "${asked}" ]] || fail "${name}: remove_scratch_directory removes a file that stands where the directory was: $(cat "${asked}")"
    command rm -f -- "${made}"
    ln -s "${area}/elsewhere/target" "${made}"
    remove_scratch_directory "${made}"
    [[ ! -s "${asked}" ]] || fail "${name}: remove_scratch_directory removes a link that stands where the directory was: $(cat "${asked}")"
  )
  [[ -f "${area}/start/marker" && -f "${area}/sibling/kept" && -f "${area}/tmp/tmp.decoy00000/kept" ]] \
    || fail "${name}: a file that was not its to remove went while its two functions were asked"
done

# ---------------------------------------------------------------------------
# 3. Each test itself.

# Without dpkg-deb and dpkg-query none of the three reaches the lines that
# make its own directory: two end before them and deploy_test.sh passes that
# part by.  It still makes directories at older places, so "they make no
# directory" in the line below is short for that.
if ! command -v dpkg-deb >/dev/null || ! command -v dpkg-query >/dev/null; then
  echo "test_scratch_directory_test: SKIPPING the three tests' own runs: without dpkg-deb and dpkg-query they make no directory" >&2
  echo "test_scratch_directory_test: PASS (the text and the two functions)"
  exit 0
fi

real_readlink="$(type -P readlink)"
mkdir "${sandbox}/uutils"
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
chmod +x "${sandbox}/uutils/readlink"
(cd "${sandbox}" && [[ "$(PATH="${sandbox}/uutils:${PATH}" readlink -f "")" == "${sandbox}" ]]) \
  || fail "the stand-in readlink does not answer an empty name with the current directory"

# Started through this, a test has a mktemp and a readlink that answer as
# HOSTILE_MKTEMP and HOSTILE_READLINK say when its scratch_directory calls
# them, and are the commands of this host everywhere else in the test.
cat >"${sandbox}/hostile.sh" <<'HOSTILE'
mktemp() {
  if [[ "${FUNCNAME[1]:-}" == scratch_directory ]]; then
    case "${HOSTILE_MKTEMP:-real}" in
      real) ;;
      fails)
        echo "mktemp: this stand-in makes no directory" >&2
        return 1
        ;;
      *)
        printf '%s\n' "${HOSTILE_MKTEMP}"
        return 0
        ;;
    esac
  fi
  command mktemp "$@"
}
readlink() {
  if [[ "${FUNCNAME[1]:-}" == scratch_directory ]]; then
    case "${HOSTILE_READLINK:-real}" in
      real) ;;
      uutils)
        if [[ -z "${*: -1}" ]]; then
          pwd
          return 0
        fi
        ;;
      *)
        printf '%s\n' "${HOSTILE_READLINK}"
        return 0
        ;;
    esac
  fi
  command readlink "$@"
}
export -f mktemp readlink
exec bash "$1"
HOSTILE

# start TEST_SCRIPT WHAT [NAME=VALUE...]: the test started in a new directory
# that holds a marker, beside a directory and a TMPDIR that hold files of
# their own.  It has to fail, and all three have to be as they were.
start() {
  local test_script="$1" what="$2" name
  shift 2
  name="$(basename "${test_script}")"
  runs=$((runs + 1))
  run="${sandbox}/runs/${runs}"
  mkdir -p "${run}/start" "${run}/sibling" "${run}/tmp/tmp.decoy00000"
  echo "not this test's to remove" >"${run}/start/marker"
  echo "not this test's to remove" >"${run}/sibling/kept"
  echo "not this test's to remove" >"${run}/tmp/tmp.decoy00000/kept"
  local status=0 settings=()
  for setting in "$@"; do
    settings+=("${setting//@RUN@/${run}}")
  done
  (
    cd "${run}/start"
    # HSTREAM_TEST_PWSH: hstream_wsl_test.sh makes its directory only where it
    # was given a PowerShell.  It ends before it would start this one.
    env TMPDIR="${run}/tmp" HSTREAM_TEST_PWSH="$(type -P true)" "${settings[@]}" bash "${sandbox}/hostile.sh" "${test_script}"
  ) >"${run}/output" 2>&1 || status=$?
  [[ -f "${run}/start/marker" ]] \
    || fail "${name} removed the directory it was started in, where ${what}: $(tail -n 3 "${run}/output")"
  [[ "$(listing "${run}/start")" == ./marker ]] \
    || fail "${name} left files in the directory it was started in, where ${what}: $(listing "${run}/start" | paste -sd' ' -)"
  [[ "$(listing "${run}/sibling")" == ./kept ]] \
    || fail "${name} changed the directory beside the one it was started in, where ${what}: $(listing "${run}/sibling" | paste -sd' ' -)"
  [[ "$(listing "${run}/tmp")" == $'./tmp.decoy00000\n./tmp.decoy00000/kept' ]] \
    || fail "${name} did not leave TMPDIR as it was, where ${what}: $(listing "${run}/tmp" | paste -sd' ' -)"
  [[ "${status}" -ne 0 ]] || fail "${name} passed where ${what}"
}
# own_message_printed NAME WHAT: the run that start made ended with the test's
# own message, not with mktemp's words or with none.
own_message_printed() {
  grep -qF -- "${own_message}" "${run}/output" \
    || fail "$1 did not end with its own message where $2: $(tail -n 3 "${run}/output")"
}

runs=0
for test_script in "${tests[@]}"; do
  name="$(basename "${test_script}")"
  # Where mktemp cannot make a directory at all, under a readlink that
  # answers an empty name as uutils does.  A test that makes another
  # directory first ends there, with mktemp's words.
  start "${test_script}" "TMPDIR does not exist" TMPDIR="@RUN@/no-such-directory" PATH="${sandbox}/uutils:${PATH}"
  # Where the test's own scratch_directory is answered wrongly.
  what="its own mktemp fails"
  start "${test_script}" "${what}" HOSTILE_MKTEMP=fails HOSTILE_READLINK=uutils
  own_message_printed "${name}" "${what}"
  what="its own mktemp names a directory it did not make"
  start "${test_script}" "${what}" HOSTILE_MKTEMP="@RUN@/tmp/tmp.decoy00000"
  own_message_printed "${name}" "${what}"
  what="its own mktemp names the directory beside the one it was started in"
  start "${test_script}" "${what}" HOSTILE_MKTEMP="@RUN@/sibling"
  own_message_printed "${name}" "${what}"
  what="its own readlink names another directory"
  start "${test_script}" "${what}" HOSTILE_READLINK="@RUN@/tmp/tmp.decoy00000"
  own_message_printed "${name}" "${what}"
done

echo "test_scratch_directory_test: PASS"
