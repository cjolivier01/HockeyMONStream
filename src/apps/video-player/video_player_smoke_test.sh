#!/usr/bin/env bash
set -euo pipefail

player=$(realpath "${1:?video-player path is required}")
media=${HSTREAM_VIDEO_PLAYER_TEST_MEDIA:?Set HSTREAM_VIDEO_PLAYER_TEST_MEDIA to a 4K Program MP4}
scratch=${TEST_TMPDIR:-/tmp}

[[ -x $player ]] || { echo "video-player is not executable: $player" >&2; exit 2; }
[[ -r $media ]] || { echo "Test media is not readable: $media" >&2; exit 2; }

unset GDK_BACKEND

check_log() {
  local label=$1 log=$2
  if grep -E 'Segmentation fault|received signal SIGSEGV|GStreamer error:' "$log"; then
    echo "$label reported a fatal error" >&2
    exit 1
  fi
  if ! grep -q 'Playback started:' "$log"; then
    tail -100 "$log" >&2
    echo "$label never reached PLAYING" >&2
    exit 1
  fi
}

run_playback() {
  local label=$1 input=$2 mode=$3
  local log="$scratch/video-player-$label.log"
  local args=(--input "$input" --time-limit 6)
  if [[ $mode == headless ]]; then
    args+=(--headless)
  fi
  echo "Running $label"
  timeout --signal=TERM --kill-after=5s 35s "$player" "${args[@]}" >"$log" 2>&1 || {
    rc=$?
    tail -100 "$log" >&2
    echo "$label failed with exit code $rc" >&2
    exit "$rc"
  }
  check_log "$label" "$log"
}

for mode in headless gui; do
  run_playback "4k-$mode" "$media" "$mode"
done

video_only="$scratch/video-only.mp4"
ffmpeg -hide_banner -loglevel error -y -i "$media" -t 6 -map 0:v:0 -c:v copy -an \
  -movflags +faststart "$video_only"
for mode in headless gui; do
  run_playback "video-only-$mode" "$video_only" "$mode"
done

relative_log="$scratch/video-player-relative.log"
(
  cd "$scratch"
  timeout --signal=TERM --kill-after=5s 35s "$player" --headless --input video-only.mp4 --time-limit 2 \
    >"$relative_log" 2>&1
) || {
  rc=$?
  tail -100 "$relative_log" >&2
  echo "Relative-path playback failed with exit code $rc" >&2
  exit "$rc"
}
check_log "Relative-path playback" "$relative_log"

natural_log="$scratch/video-player-natural-eos.log"
timeout --signal=TERM --kill-after=5s 30s "$player" --headless --input "$video_only" \
  >"$natural_log" 2>&1 || {
  rc=$?
  tail -100 "$natural_log" >&2
  echo "Natural video-only EOS failed with exit code $rc" >&2
  exit "$rc"
}
check_log "Natural video-only EOS" "$natural_log"

playlist_log="$scratch/video-player-natural-playlist.log"
timeout --signal=TERM --kill-after=5s 45s "$player" --headless \
  --input "$video_only" --input "$video_only" >"$playlist_log" 2>&1 || {
  rc=$?
  tail -100 "$playlist_log" >&2
  echo "Natural video-only playlist failed with exit code $rc" >&2
  exit "$rc"
}
check_log "Natural video-only playlist" "$playlist_log"
[[ $(grep -c 'Playback started:' "$playlist_log") -eq 2 ]] || {
  tail -100 "$playlist_log" >&2
  echo "The silent playlist did not start both items" >&2
  exit 1
}

natural_recording="$scratch/natural-silent-recording.mp4"
natural_recording_log="$scratch/video-player-natural-silent-recording.log"
rm -f "$natural_recording"
timeout --signal=TERM --kill-after=5s 35s "$player" --headless \
  --input "$video_only" --record-out "$natural_recording" >"$natural_recording_log" 2>&1 || {
  rc=$?
  tail -100 "$natural_recording_log" >&2
  echo "Natural silent recording failed with exit code $rc" >&2
  exit "$rc"
}
check_log "Natural silent recording" "$natural_recording_log"
ffprobe -v error -select_streams v:0 -show_entries stream=codec_name,width,height \
  -show_entries format=duration -of default=noprint_wrappers=1 "$natural_recording" \
  >"$scratch/natural-silent-recording-probe.txt" || {
  tail -100 "$natural_recording_log" >&2
  echo "Natural silent recording did not produce a readable MP4" >&2
  exit 1
}
grep -q 'codec_name=h264' "$scratch/natural-silent-recording-probe.txt"
grep -q 'width=3840' "$scratch/natural-silent-recording-probe.txt"
grep -q 'height=2160' "$scratch/natural-silent-recording-probe.txt"

recording="$scratch/gui-recording.mp4"
recording_log="$scratch/video-player-gui-recording.log"
rm -f "$recording"
timeout --signal=TERM --kill-after=5s 35s "$player" \
  --input "$video_only" --record-out "$recording" --time-limit 3 >"$recording_log" 2>&1 || {
  rc=$?
  tail -100 "$recording_log" >&2
  echo "Timed GUI recording failed with exit code $rc" >&2
  exit "$rc"
}
check_log "Timed GUI recording" "$recording_log"
ffprobe -v error -select_streams v:0 -show_entries stream=codec_name,width,height \
  -show_entries format=duration -of default=noprint_wrappers=1 "$recording" >"$scratch/gui-recording-probe.txt" || {
  tail -100 "$recording_log" >&2
  echo "Timed GUI recording did not produce a readable MP4" >&2
  exit 1
}
grep -q 'codec_name=h264' "$scratch/gui-recording-probe.txt"
grep -q 'width=3840' "$scratch/gui-recording-probe.txt"
grep -q 'height=2160' "$scratch/gui-recording-probe.txt"
cat "$scratch/gui-recording-probe.txt"

echo "4K, video-only, natural-EOS, relative-path, and timed-GUI-recording checks passed"
