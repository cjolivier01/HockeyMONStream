# GStreamer Plugins

Custom and third-party GStreamer plugin wrappers integrated in this workspace.

The batch Program monitor uses the statically registered `hmprogramwatchplayout`
bin between its private encoders and RTP payloaders. Link `video_sink` and
`video_src` for H.264 byte-stream access units. To include Opus, link both
`audio_sink` and `audio_src` before starting playback. The bin maps both
tracks onto the same presentation timeline. The archive runs on source time.

Docs
- Build: `bazelisk build //docs:site`
- Open: `../../bazel-bin/docs/site_html/html/index.html`

