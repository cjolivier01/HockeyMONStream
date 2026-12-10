# Standalone video player

`//src/apps/video-player:video-player` is a GTK3 media player for local files and
network URIs supported by DeepStream's `nvurisrcbin`. It is an NVIDIA-only target.
The GUI uses an X11 GTK window, including under a Wayland desktop session, and
initializes X11 threading before GStreamer or GTK.

## Playback

Open one or more files, pass several paths or URIs on the command line, enter a
network URL, or drop files onto the window. The playlist supports previous/next,
row activation, removal, clearing, repeat-one, repeat-all, and shuffled order.
The previous control restarts media already past three seconds before moving to
the preceding item.

The player provides pause/resume, stop, a seek timeline, ten-second skip buttons,
0.25x through 4x forward playback rates, volume and mute, fullscreen, and a media
information dialog with the negotiated audio/video caps. Fullscreen also responds
to a double-click on the video. Wheel and trackpad scrolling do not change the
seek, speed, repeat, or volume controls.

Video remains in NVIDIA NVMM memory through decode and the initial conversion.
DeepStream 9.1's `nveglglessink` crashes in its render thread with the host
GStreamer version, and `nv3dsink` cannot reliably adopt the GTK drawing area:
its overlay calls either dereference an absent internal window or leave a
separate renderer with a black embedded area. On x86_64 the GUI therefore makes
one required display-only transfer of pinned NV12 planes and presents them
through `xvimagesink`, which uses XVideo for scaling. This avoids the much slower
full BGRx CPU conversion. ARM/Jetson keeps its GPU-resident `nv3dsink` path.
Ordinary playback has no encoder branch.

Overlay setup waits for the `PLAYING` state notification. Render rectangles use
native X11 pixels, including the GTK scale factor on HiDPI displays, and GTK owns
input events. A bounded metadata discoverer supplies duration; decoded buffer
presentation timestamps supply position. Runtime element/pad time queries are
intentionally absent because `nvurisrcbin` can block them on the GTK thread.

The current feature scope covers everyday playback. Subtitle selection,
multiple audio-track selection, effects, transcoding profiles, and VLC's broader
codec/filter options remain outside this target.

## Keyboard controls

| Key | Action |
| --- | --- |
| Space | Play or pause |
| S | Stop and return to the start |
| Left / Right | Seek backward / forward five seconds |
| Shift+Left / Shift+Right | Seek backward / forward thirty seconds |
| Up / Down | Raise / lower volume outside the playlist; navigate rows when the playlist has focus |
| N / P | Next / previous playlist item |
| Delete | Remove the selected playlist item |
| Ctrl+Delete | Clear the playlist |
| Enter | Activate the selected playlist row |
| M | Mute or unmute |
| F or F11 | Toggle fullscreen |
| R | Cycle repeat off, one, and all |
| `+` / `-` | Raise / lower playback speed |
| I or Ctrl+I | Media information |
| Ctrl+O | Open media files |
| Ctrl+L | Open a path or network URL |
| Ctrl+Q | Quit |

## Headless playback and recording

```bash
bazel-bin/src/apps/video-player/video-player \
  --headless --input /path/to/video.mp4 --time-limit 10

bazel-bin/src/apps/video-player/video-player \
  --input /path/to/video.mp4 --record-out /tmp/recording.mp4 --time-limit 10
```

`--time-limit` uses wall-clock seconds and also closes the GUI for display
regressions. Unsynchronized headless playback can process more media time than
that limit. Recording accepts exactly one input for the process lifetime;
playlist additions, removal, clearing, reactivation, repeat, shuffle, and
navigation are disabled after recording starts. It writes a video-only H.264
MP4 branch at 8 Mbit/s. Seeking and playback-rate changes are disabled
while recording; Close finalizes the file, and Stop does not seek a finalized
muxer back to zero. Headless and GUI recording stops inject EOS into the encode
branch and wait for `qtmux` to write the trailer, with a bounded failure path.
Display QoS and lateness drops are disabled while recording so they cannot
reach the shared decoder. Closing a paused recording resumes the pipeline to
drain EOS, and another pause is rejected while finalization is pending.
Ordinary timed playback closes without waiting for EOS.

## Tests

```bash
bazelisk test --config=debug //src/apps/video-player:video_player_utils_test
bazelisk test --config=debug //src/apps/video-player:video_player_gtk_test

HSTREAM_VIDEO_PLAYER_TEST_MEDIA="$HOME/Videos/<game>/<game>-program_4k_output-with-audio-1.mp4" \
  bazelisk test --config=debug --test_output=errors \
  //src/apps/video-player:video_player_4k_smoke_test
```

The manual smoke target requires an NVIDIA GPU, DeepStream, and a real X11
display. It exercises headless and embedded GUI playback against the exact kind
of 4K Program file that exposed the original segmentation fault, video-only
media and its natural EOS across a two-item playlist, a relative input path,
a no-time-limit silent recording, a natural GUI recording with an exact frame
count check, paused-close and paused-timer recordings, and a timed GUI
recording. Recorded files are read back with `ffprobe`. The paused-close checks
use `xdotool` and `xwininfo` to drive the real window.
