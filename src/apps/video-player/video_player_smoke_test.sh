#!/usr/bin/env bash
set -euo pipefail

player=${1:?video-player path is required}
media=${HSTREAM_VIDEO_PLAYER_TEST_MEDIA:?Set HSTREAM_VIDEO_PLAYER_TEST_MEDIA to a 4K Program MP4}
scratch=${TEST_TMPDIR:-/tmp}

[[ -x $player ]] || { echo "video-player is not executable: $player" >&2; exit 2; }
[[ -r $media ]] || { echo "Test media is not readable: $media" >&2; exit 2; }

unset GDK_BACKEND
for mode in headless gui; do
  log="$scratch/video-player-$mode.log"
  args=(--input "$media" --time-limit 4)
  if [[ $mode == headless ]]; then
    args+=(--headless)
  fi
  echo "Running $mode 4K playback smoke test"
  timeout --signal=TERM --kill-after=5s 35s "$player" "${args[@]}" >"$log" 2>&1 || {
    rc=$?
    tail -100 "$log" >&2
    echo "$mode playback failed with exit code $rc" >&2
    exit "$rc"
  }
  if grep -E 'Segmentation fault|received signal SIGSEGV|GStreamer error:' "$log"; then
    echo "$mode playback reported a fatal error" >&2
    exit 1
  fi
  if ! grep -q 'Playback started:' "$log"; then
    tail -100 "$log" >&2
    echo "$mode playback never reached PLAYING" >&2
    exit 1
  fi
done

echo "4K playback passed in headless and embedded GUI modes"
