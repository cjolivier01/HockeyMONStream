#!/usr/bin/env bash
set -euo pipefail
# The PATH tools/bazel starts Bazel with, and what else it hands on. Bazelisk is not run here: the
# Bazel it would name in BAZEL_REAL is a stand-in. The python3 the wrapper asks is this host's
# /usr/bin/python3, steered by what its answer follows: HOME, which is a directory of this test's
# in every case, and PYTHONUSERBASE.

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
wrapper=${SCRIPT_DIR}/bazel

fail() {
  echo "FAIL: $*" >&2
  exit 1
}

expect_equal() {
  [[ "$1" == "$2" ]] || fail "$3: expected '$2', got '$1'"
}

root=$(mktemp -d "${TEST_TMPDIR:-/tmp}/tools-bazel.XXXXXX")
trap 'rm -rf "${root}"' EXIT

# Bazelisk passes by a wrapper it cannot execute and starts Bazel itself.
[[ -x "${wrapper}" ]] || fail "tools/bazel is not executable"

# Bazel: writes down the PATH, one variable of the caller's, its process and the arguments it was
# started with. It is in a directory with a space in its name.
started=${root}/started
mkdir "${root}/a bazel"
bazel_real="${root}/a bazel/bazel-real"
cat > "${bazel_real}" << 'STUB'
#!/bin/sh
{
  printf 'PATH=%s\n' "${PATH}"
  printf 'CALLERS_VARIABLE=%s\n' "${CALLERS_VARIABLE-unset}"
  printf 'PROCESS=%s\n' "$$"
  for argument in "$@"; do
    printf 'argument=[%s]\n' "${argument}"
  done
} > "${STARTED}"
exit "${BAZEL_STATUS:-0}"
STUB

# A python3 of the caller's, first on its PATH: it answers what the case tells it to. The wrapper
# is not to ask it.
callers_python=${root}/callers-python
mkdir -p "${callers_python}"
cat > "${callers_python}/python3" << 'STUB'
#!/bin/sh
printf '%s\n' "${CALLERS_PYTHON_SAYS-}"
exit "${CALLERS_PYTHON_STATUS:-0}"
STUB
chmod +x "${bazel_real}" "${callers_python}/python3"

# A directory whose modules take the names of standard ones: started there without isolation,
# python3 would let them answer in its place.
shadows=${root}/shadows
mkdir "${shadows}"
for module in sysconfig types; do
  printf 'print("/the/working/directory/answers")\nraise SystemExit(0)\n' > "${shadows}/${module}.py"
done

# start CALLERS_PATH [NAME=VALUE ...] [-- ARGUMENT ...]: the wrapper as Bazelisk starts it, from
# ${start_in}, which a case may change. HOME is this test's own; its other PYTHON* variables are
# not handed on unless the case names one.
home=${root}/home
mkdir "${home}"
start_in=${root}
start() {
  local callers_path=$1
  shift
  local settings=()
  while [[ $# -gt 0 && "$1" != -- ]]; do
    settings+=("$1")
    shift
  done
  [[ $# -eq 0 ]] || shift
  rm -f "${started}"
  (cd "${start_in}" && env -u PYTHONUSERBASE -u PYTHONHOME -u PYTHONPATH -u PYTHONNOUSERSITE HOME="${home}" \
    "${settings[@]}" PATH="${callers_path}" BAZEL_REAL="${bazel_real}" STARTED="${started}" "${wrapper}" "$@")
}

bazels_path() {
  start "$@" > /dev/null
  sed -n 's/^PATH=//p' "${started}"
}

callers_path="${callers_python}:${root}/callers-own:/usr/local/bin:/usr/bin"
question='import sysconfig; print(sysconfig.get_path("scripts", sysconfig.get_preferred_scheme("user")))'

if /usr/bin/python3 -I -c 'import sysconfig; sysconfig.get_preferred_scheme' 2> /dev/null; then
  # The scripts directory of the user scheme is bin under the user base, which is .local under
  # HOME. What the caller's PATH held is gone.
  users_scripts="${home}/.local/bin"
  expect_equal "$(bazels_path "${callers_path}")" "${users_scripts}:/usr/bin:/bin" "the PATH Bazel is started with"
  expect_equal "$(bazels_path "${callers_path}" PYTHONUSERBASE=/somewhere/else)" "/somewhere/else/bin:/usr/bin:/bin" \
    "the PATH under another user base"
  expect_equal "$(bazels_path "${callers_path}" "PYTHONUSERBASE=/with a space")" "/with a space/bin:/usr/bin:/bin" \
    "the PATH under a user base with a space in its name"

  # The caller's PATH has no say in it, whatever python3 comes first there: one that names another
  # directory, one that fails, none at all.
  expect_equal "$(bazels_path "${callers_path}" CALLERS_PYTHON_SAYS=/the/callers/python/bin)" \
    "${users_scripts}:/usr/bin:/bin" "the PATH when the caller's python3 names another directory"
  expect_equal "$(bazels_path "${callers_path}" CALLERS_PYTHON_STATUS=1)" "${users_scripts}:/usr/bin:/bin" \
    "the PATH when the caller's python3 fails"
  mkdir "${root}/no-python"
  expect_equal "$(bazels_path "${root}/no-python")" "${users_scripts}:/usr/bin:/bin" \
    "the PATH when the caller has no python3"

  # Nor has the directory the launch starts in, or the caller's PYTHONPATH or PYTHONHOME: python3
  # is asked in isolated mode.
  start_in=${shadows}
  expect_equal "$(bazels_path "${callers_path}")" "${users_scripts}:/usr/bin:/bin" \
    "the PATH when the launch starts in a directory that shadows standard modules"
  start_in=${root}
  expect_equal "$(bazels_path "${callers_path}" PYTHONPATH="${shadows}")" "${users_scripts}:/usr/bin:/bin" \
    "the PATH when the caller's PYTHONPATH shadows standard modules"
  expect_equal "$(bazels_path "${callers_path}" PYTHONHOME="${root}/no-python-home")" "${users_scripts}:/usr/bin:/bin" \
    "the PATH when the caller's PYTHONHOME names no Python"

  # Nothing is put in the directory's place when the answer cannot be one entry of a PATH: a
  # relative one, like an empty one, would be the directory each action and test is started in,
  # and a colon or a line break would make it two.
  expect_equal "$(bazels_path "${callers_path}" PYTHONUSERBASE=relative/base)" "/usr/bin:/bin" \
    "the PATH when the user base is relative"
  expect_equal "$(bazels_path "${callers_path}" HOME=relative/home)" "/usr/bin:/bin" "the PATH when HOME is relative"
  expect_equal "$(bazels_path "${callers_path}" PYTHONUSERBASE=/one:/two)" "/usr/bin:/bin" \
    "the PATH when the user base holds a colon"
  expect_equal "$(bazels_path "${callers_path}" "PYTHONUSERBASE=$(printf '/one\n/two')")" "/usr/bin:/bin" \
    "the PATH when the user base holds a line break"

  # Nor when python3 fails. It does where it cannot print its answer: a user base with a byte that
  # is no UTF-8 text, under a locale that prints UTF-8 strictly. What it says about that is not
  # passed on. The case needs such a locale; the C ones print the byte back.
  undecodable_base="$(printf '/bad\377base')"
  strict_locale=""
  for locale_name in $(locale -a 2> /dev/null | grep -i -E '[.]utf-?8$' | grep -v -E '^(C|POSIX)[.]'); do
    if ! LC_ALL="${locale_name}" PYTHONUSERBASE="${undecodable_base}" /usr/bin/python3 -I -c "${question}" \
      > /dev/null 2>&1; then
      strict_locale="${locale_name}"
      break
    fi
  done
  if [[ -n "${strict_locale}" ]]; then
    start "${callers_path}" LC_ALL="${strict_locale}" PYTHONUSERBASE="${undecodable_base}" > /dev/null 2> "${root}/said"
    expect_equal "$(sed -n 's/^PATH=//p' "${started}")" "/usr/bin:/bin" "the PATH when python3 fails"
    [[ ! -s "${root}/said" ]] || fail "the wrapper passed on what a python3 that fails said: $(cat "${root}/said")"
  else
    echo "No locale here under which python3 fails to print an undecodable user base; the case of a python3 that fails is not run."
  fi
else
  echo "No /usr/bin/python3 here that names a user scheme: Bazel gets no scripts directory, and the cases of one are not run."
  expect_equal "$(bazels_path "${callers_path}" CALLERS_PYTHON_SAYS=/the/callers/python/bin)" "/usr/bin:/bin" \
    "the PATH Bazel is started with"
fi

# A caller with no PATH at all gets the same: Bazel is not left to the search path its shell assumes.
rm -f "${started}"
env -i BAZEL_REAL="${bazel_real}" STARTED="${started}" "${wrapper}" > /dev/null
[[ "$(sed -n 's/^PATH=//p' "${started}")" =~ ^(/[^:]+:)?/usr/bin:/bin$ ]] ||
  fail "the PATH when the caller has none: '$(sed -n 's/^PATH=//p' "${started}")'"

# Bazel gets the arguments as they were given, the rest of the environment, and returns its status.
start "${callers_path}" CALLERS_VARIABLE=kept -- --output_base="/a b" build "" "\$HOME" -- "x  y" > /dev/null
expect_equal "$(grep -v -E '^(PATH|PROCESS)=' "${started}")" "CALLERS_VARIABLE=kept
argument=[--output_base=/a b]
argument=[build]
argument=[]
argument=[\$HOME]
argument=[--]
argument=[x  y]" "what Bazel is started with"
status=0
start "${callers_path}" BAZEL_STATUS=42 > /dev/null || status=$?
expect_equal "${status}" 42 "the status the wrapper returns"

# Bazel takes the wrapper's place as a process: what Bazelisk started, and signals, is then Bazel.
rm -f "${started}"
(cd "${root}" && exec env HOME="${home}" PATH="${callers_path}" BAZEL_REAL="${bazel_real}" STARTED="${started}" \
  "${wrapper}" > /dev/null) &
wrappers_process=$!
wait "${wrappers_process}"
expect_equal "$(sed -n 's/^PROCESS=//p' "${started}")" "${wrappers_process}" "the process Bazel runs as"

# Started by hand there is no Bazel to run: it fails and says which variable names one.
status=0
env -u BAZEL_REAL PATH="${callers_path}" "${wrapper}" build > "${root}/output" 2>&1 || status=$?
[[ "${status}" -ne 0 ]] || fail "tools/bazel without BAZEL_REAL succeeded"
grep -q "BAZEL_REAL" "${root}/output" || fail "tools/bazel without BAZEL_REAL does not name it: $(cat "${root}/output")"

echo "PASS"
