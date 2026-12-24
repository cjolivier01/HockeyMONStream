#!/usr/bin/env bash
set -euo pipefail
# The PATH tools/bazel starts Bazel with, and what else it hands on. Bazelisk is not run here: the
# Bazel it would name in BAZEL_REAL is a stand-in. The python3 the wrapper asks is this host's
# /usr/bin/python3, steered by the two things its answer follows, PYTHONUSERBASE and PYTHONHOME.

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

# Bazel: writes down the PATH, one variable of the caller's and the arguments it was started with.
started=${root}/started
bazel_real=${root}/bazel-real
cat > "${bazel_real}" << 'STUB'
#!/bin/sh
{
  printf 'PATH=%s\n' "${PATH}"
  printf 'CALLERS_VARIABLE=%s\n' "${CALLERS_VARIABLE-unset}"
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

# start CALLERS_PATH [NAME=VALUE ...] [-- ARGUMENT ...]: the wrapper as Bazelisk starts it. The
# test's own PYTHONUSERBASE and PYTHONHOME are not handed on unless the case names one.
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
  env -u PYTHONUSERBASE -u PYTHONHOME "${settings[@]}" PATH="${callers_path}" BAZEL_REAL="${bazel_real}" \
    STARTED="${started}" "${wrapper}" "$@"
}

bazels_path() {
  start "$@" > /dev/null
  sed -n 's/^PATH=//p' "${started}"
}

callers_path="${callers_python}:${root}/callers-own:/usr/local/bin:/usr/bin"

if /usr/bin/python3 -c 'import sysconfig; sysconfig.get_preferred_scheme' 2> /dev/null; then
  # The scripts directory of the user scheme is bin under the user base. What the caller's PATH
  # held is gone.
  users_scripts="$(env -u PYTHONUSERBASE -u PYTHONHOME /usr/bin/python3 -m site --user-base)/bin"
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

  # Nothing is put in the directory's place when the answer cannot be one entry of a PATH: a
  # relative one, like an empty one, would be the directory each action and test is started in,
  # and a colon or a line break would make it two.
  expect_equal "$(bazels_path "${callers_path}" PYTHONUSERBASE=relative/base)" "/usr/bin:/bin" \
    "the PATH when the user base is relative"
  expect_equal "$(bazels_path "${callers_path}" PYTHONUSERBASE=/one:/two)" "/usr/bin:/bin" \
    "the PATH when the user base holds a colon"
  expect_equal "$(bazels_path "${callers_path}" "PYTHONUSERBASE=$(printf '/one\n/two')")" "/usr/bin:/bin" \
    "the PATH when the user base holds a line break"
  # Nor when python3 does not answer: with a home that is not there it cannot start. What it says
  # about that is not passed on.
  start "${callers_path}" PYTHONHOME="${root}/no-python-home" > /dev/null 2> "${root}/said"
  expect_equal "$(sed -n 's/^PATH=//p' "${started}")" "/usr/bin:/bin" "the PATH when python3 does not start"
  [[ ! -s "${root}/said" ]] || fail "the wrapper passed on what a python3 that does not start said: $(cat "${root}/said")"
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
expect_equal "$(sed -n '2,$p' "${started}")" "CALLERS_VARIABLE=kept
argument=[--output_base=/a b]
argument=[build]
argument=[]
argument=[\$HOME]
argument=[--]
argument=[x  y]" "what Bazel is started with"
status=0
start "${callers_path}" BAZEL_STATUS=42 > /dev/null || status=$?
expect_equal "${status}" 42 "the status the wrapper returns"

# Started by hand there is no Bazel to run: it says so and runs nothing.
rm -f "${started}"
status=0
env -u BAZEL_REAL PATH="${callers_path}" STARTED="${started}" "${wrapper}" build > "${root}/output" 2>&1 || status=$?
[[ "${status}" -ne 0 ]] || fail "tools/bazel without BAZEL_REAL succeeded"
grep -q "BAZEL_REAL" "${root}/output" || fail "tools/bazel without BAZEL_REAL does not name it: $(cat "${root}/output")"
[[ ! -e "${started}" ]] || fail "tools/bazel without BAZEL_REAL started something"

echo "PASS"
