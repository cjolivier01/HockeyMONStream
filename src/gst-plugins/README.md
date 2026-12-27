# GStreamer Plugins

Custom and third-party GStreamer plugin wrappers integrated in this workspace.

The batch Program monitor uses the statically registered `hmprogramwatchplayout`
bin between its private encoders and RTP payloaders. Link `video_sink` and
`video_src` for H.264 byte-stream access units. To include Opus, link both
`audio_sink` and `audio_src` before starting playback. The bin maps both
tracks onto the same presentation timeline. The archive runs on source time.

The statically registered `hmscoreboardobserve` sink accepts in-process
`application/x-hstream-scoreboard-frame` buffers. Use `AttachBoardFrame` to
describe the device image, its corners and orientation, and the producer's GPU
stream. Use a created stream or the explicit legacy stream so a queue can pass
the same stream to the consumer thread. The buffer owns the image and stream
lifetime and its PTS is game time.
Create the sink with `Observer::Create(settings)`, or register the factory and
supply the native `scoreboard-readings` property at construction. When recording
is enabled, each publication posts an `hstream-scoreboard-reading` message.
The play cropper and AMD Program graph submit their borrowed images directly on
the processing thread. Both read the latest observation for the score graphic.

Docs
- Build: `bazelisk build //docs:site`
- Open: `../../bazel-bin/docs/site_html/html/index.html`

