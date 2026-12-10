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

wait_for_log_pattern() {
  local pid=$1 log=$2 pattern=$3 attempts=${4:-60}
  for ((attempt = 0; attempt < attempts; ++attempt)); do
    if grep -q "$pattern" "$log"; then
      return 0
    fi
    if ! kill -0 "$pid" 2>/dev/null; then
      return 1
    fi
    sleep 0.5
  done
  return 1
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

natural_gui_recording="$scratch/natural-gui-recording.mp4"
natural_gui_log="$scratch/video-player-natural-gui-recording.log"
rm -f "$natural_gui_recording"
timeout --signal=TERM --kill-after=5s 35s "$player" \
  --input "$video_only" --record-out "$natural_gui_recording" --time-limit 10 \
  >"$natural_gui_log" 2>&1 || {
  rc=$?
  tail -100 "$natural_gui_log" >&2
  echo "Natural GUI recording failed with exit code $rc" >&2
  exit "$rc"
}
check_log "Natural GUI recording" "$natural_gui_log"
expected_frames=$(ffprobe -v error -count_frames -select_streams v:0 \
  -show_entries stream=nb_read_frames -of default=noprint_wrappers=1 "$video_only")
actual_frames=$(ffprobe -v error -count_frames -select_streams v:0 \
  -show_entries stream=nb_read_frames -of default=noprint_wrappers=1 "$natural_gui_recording")
[[ $actual_frames == "$expected_frames" ]] || {
  echo "GUI recording frame count mismatch: source=$expected_frames output=$actual_frames" >&2
  exit 1
}
echo "Natural GUI recording preserved $actual_frames frames"

command -v xdotool >/dev/null
command -v xwininfo >/dev/null
command -v pgrep >/dev/null
paused_recording="$scratch/paused-gui-recording.mp4"
paused_log="$scratch/video-player-paused-gui-recording.log"
rm -f "$paused_recording"
timeout --signal=TERM --kill-after=5s 40s "$player" \
  --input "$video_only" --record-out "$paused_recording" --time-limit 30 >"$paused_log" 2>&1 &
paused_pid=$!
trap 'kill "$paused_pid" 2>/dev/null || true' EXIT
paused_player_pid=
for attempt in {1..20}; do
  paused_player_pid=$(pgrep -P "$paused_pid" -x video-player 2>/dev/null || true)
  [[ -n $paused_player_pid ]] && break
  sleep 0.1
done
[[ -n $paused_player_pid ]] || {
  echo "Could not resolve the paused player child process" >&2
  exit 1
}
window=
for attempt in {1..60}; do
  for candidate in $(xdotool search --all --pid "$paused_player_pid" --class '^video-player$' 2>/dev/null || true); do
    width=$(xwininfo -id "$candidate" 2>/dev/null | awk '/Width:/ {print $2}')
    if [[ ${width:-0} -gt 100 ]]; then
      window=$candidate
    fi
  done
  [[ -n $window ]] && break
  kill -0 "$paused_pid" 2>/dev/null || break
  sleep 0.5
done
[[ -n $window ]] || {
  tail -100 "$paused_log" >&2
  echo "Could not find the paused-recording window" >&2
  exit 1
}
wait_for_log_pattern "$paused_pid" "$paused_log" 'Playback started:' || {
  tail -100 "$paused_log" >&2
  echo "The recording did not reach PLAYING before pause" >&2
  exit 1
}
xdotool windowfocus "$window"
xdotool key --clearmodifiers space
wait_for_log_pattern "$paused_pid" "$paused_log" 'Playback paused:' 20 || {
  tail -100 "$paused_log" >&2
  echo "The recording did not pause before close" >&2
  exit 1
}
xdotool key --clearmodifiers ctrl+q
wait "$paused_pid" || {
  rc=$?
  tail -100 "$paused_log" >&2
  echo "Paused GUI recording failed with exit code $rc" >&2
  exit "$rc"
}
trap - EXIT
ffprobe -v error -select_streams v:0 -show_entries stream=codec_name,width,height \
  -show_entries format=duration -of default=noprint_wrappers=1 "$paused_recording" \
  >"$scratch/paused-recording-probe.txt" || {
  tail -100 "$paused_log" >&2
  echo "Paused GUI recording did not produce a readable MP4" >&2
  exit 1
}
grep -q 'codec_name=h264' "$scratch/paused-recording-probe.txt"

paused_timer_recording="$scratch/paused-timer-recording.mp4"
paused_timer_log="$scratch/video-player-paused-timer-recording.log"
rm -f "$paused_timer_recording"
timeout --signal=TERM --kill-after=5s 35s "$player" \
  --input "$video_only" --record-out "$paused_timer_recording" --time-limit 8 >"$paused_timer_log" 2>&1 &
paused_timer_pid=$!
trap 'kill "$paused_timer_pid" 2>/dev/null || true' EXIT
paused_timer_player_pid=
for attempt in {1..20}; do
  paused_timer_player_pid=$(pgrep -P "$paused_timer_pid" -x video-player 2>/dev/null || true)
  [[ -n $paused_timer_player_pid ]] && break
  sleep 0.1
done
[[ -n $paused_timer_player_pid ]] || {
  echo "Could not resolve the paused-timer player child process" >&2
  exit 1
}
window=
for attempt in {1..60}; do
  for candidate in $(xdotool search --all --pid "$paused_timer_player_pid" --class '^video-player$' 2>/dev/null || true); do
    width=$(xwininfo -id "$candidate" 2>/dev/null | awk '/Width:/ {print $2}')
    if [[ ${width:-0} -gt 100 ]]; then
      window=$candidate
    fi
  done
  [[ -n $window ]] && break
  kill -0 "$paused_timer_pid" 2>/dev/null || break
  sleep 0.5
done
[[ -n $window ]] || {
  tail -100 "$paused_timer_log" >&2
  echo "Could not find the paused-timer recording window" >&2
  exit 1
}
wait_for_log_pattern "$paused_timer_pid" "$paused_timer_log" 'Playback started:' || {
  tail -100 "$paused_timer_log" >&2
  echo "The timed recording did not reach PLAYING before pause" >&2
  exit 1
}
xdotool windowfocus "$window"
xdotool key --clearmodifiers space
wait_for_log_pattern "$paused_timer_pid" "$paused_timer_log" 'Playback paused:' 20 || {
  tail -100 "$paused_timer_log" >&2
  echo "The recording did not pause before its timer expired" >&2
  exit 1
}
wait "$paused_timer_pid" || {
  rc=$?
  tail -100 "$paused_timer_log" >&2
  echo "Paused-timer recording failed with exit code $rc" >&2
  exit "$rc"
}
trap - EXIT
ffprobe -v error -select_streams v:0 -show_entries stream=codec_name,width,height \
  -show_entries format=duration -of default=noprint_wrappers=1 "$paused_timer_recording" \
  >"$scratch/paused-timer-recording-probe.txt" || {
  tail -100 "$paused_timer_log" >&2
  echo "Paused-timer recording did not produce a readable MP4" >&2
  exit 1
}
grep -q 'codec_name=h264' "$scratch/paused-timer-recording-probe.txt"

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

echo "4K, silent EOS, complete-frame, paused-close, relative-path, and timed-GUI-recording checks passed"
