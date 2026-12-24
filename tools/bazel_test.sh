#!/usr/bin/env bash
set -euo pipefail
# The PATH tools/bazel starts Bazel with, and what else it hands on. Bazelisk is not run here: the
# Bazel it would name in BAZEL_REAL and the python3 the wrapper asks are stand-ins.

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

# Bazelisk passes by a wrapper it cannot execute and starts Bazel on the caller's PATH.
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

# python3: answers what the case tells it to, whatever it is asked.
pythons=${root}/pythons
mkdir -p "${pythons}"
cat > "${pythons}/python3" << 'STUB'
#!/bin/sh
printf '%s\n' "${PYTHON_SAYS-}"
exit "${PYTHON_STATUS:-0}"
STUB
chmod +x "${bazel_real}" "${pythons}/python3"

# start CALLERS_PATH [NAME=VALUE ...] [-- ARGUMENT ...]: the wrapper as Bazelisk starts it.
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
  env "${settings[@]}" PATH="${callers_path}" BAZEL_REAL="${bazel_real}" STARTED="${started}" "${wrapper}" "$@"
}

bazels_path() {
  start "$@" > /dev/null
  sed -n 's/^PATH=//p' "${started}"
}

# What the caller's PATH held is gone, the stand-in python3's own directory included.
callers_path="${pythons}:${root}/callers-own:/usr/local/bin:/usr/bin"
expect_equal "$(bazels_path "${callers_path}" PYTHON_SAYS=/home/someone/.local/bin)" \
  "/home/someone/.local/bin:/usr/bin:/bin" "the PATH Bazel is started with"

# Nothing is put in the directory's place when Python names none: an empty entry, like a relative
# one, would be the directory each action and test is started in.
expect_equal "$(bazels_path "${callers_path}" PYTHON_SAYS=)" "/usr/bin:/bin" "the PATH when python3 names no directory"
expect_equal "$(bazels_path "${callers_path}" PYTHON_SAYS=.local/bin)" "/usr/bin:/bin" \
  "the PATH when python3 names a relative directory"
expect_equal "$(bazels_path "${callers_path}" PYTHON_SAYS=/home/someone/.local/bin PYTHON_STATUS=1)" "/usr/bin:/bin" \
  "the PATH when python3 fails"
mkdir "${root}/no-python"
expect_equal "$(bazels_path "${root}/no-python")" "/usr/bin:/bin" "the PATH when the caller has no python3"
# A caller with no PATH at all gets the same: Bazel is not left to the search path its shell assumes.
rm -f "${started}"
env -i BAZEL_REAL="${bazel_real}" STARTED="${started}" "${wrapper}" > /dev/null
[[ "$(sed -n 's/^PATH=//p' "${started}")" =~ ^(/[^:]+:)?/usr/bin:/bin$ ]] ||
  fail "the PATH when the caller has none: '$(sed -n 's/^PATH=//p' "${started}")'"

# The stand-in answers anything. This host's python3 is asked the wrapper's own question: the
# scripts directory of the user scheme, which on Linux is bin under the user base.
if python3 -c 'import sysconfig; sysconfig.get_preferred_scheme' 2> /dev/null; then
  expect_equal "$(bazels_path "${PATH}")" "$(python3 -m site --user-base)/bin:/usr/bin:/bin" \
    "the PATH with this host's python3"
else
  echo "No python3 here that names a user scheme; its case is not run."
fi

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
