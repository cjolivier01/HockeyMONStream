#!/usr/bin/env bash
set -euo pipefail
driver=$1
converter=$2
stitcher=$3
export GST_REGISTRY="$TEST_TMPDIR/registry.bin"
# Both factories exist in the process. Passing the other valid plugin must fail
# before the absent reference game is opened.
check_wrong_provider() {
  local claimed=$1 optional=$2 name=$3 status=0
  "$driver" --gst-plugin-load="$converter,$stitcher" \
    "$claimed" "$TEST_TMPDIR/no-game" seek "$optional" > "$TEST_TMPDIR/log" 2>&1 || status=$?
  if [[ $status != 1 ]] || ! grep -Fq "does not provide the active $name factory" "$TEST_TMPDIR/log"; then
    cat "$TEST_TMPDIR/log" >&2
    exit 1
  fi
}
check_wrong_provider "$stitcher" "$stitcher" dsxvideoconvert
check_wrong_provider "$converter" "$converter" hmstitcher
