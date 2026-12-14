# Hardware decode benchmark

```sh
make benchmark-decode GAME_ID=caha-golden-bears
make benchmark-decode GAME_ID=caha-golden-bears GPU_TYPE=amd BENCHMARK_ARGS='--frames=600'
```

The target builds the optimized local `hstream-cli`. Both benchmark targets prefer NVIDIA on a mixed machine and select AMD on an AMD-only machine. Set `GPU_TYPE=amd` or `GPU_TYPE=nvidia` to choose explicitly. AMD needs the same ROCm and VA runtime as Program playback. `make perf-rocm` prepares it.

With an existing build, run `hstream-cli --benchmark-decode GAME_ID [--frames=N]`. The native game root follows the usual preferences and `HM_GAME_DIR` override. No saved calibration is required. The command reads the saved Left, Center and Right camera roles and ordered playlists or uses stitching's camera discovery, including `cam1`, `cam2` and further camera directories. A scoreboard-only recording and a published panorama are excluded from automatic selection.

Each camera starts at the beginning and runs concurrently. It decodes its own chapters in order until video EOS or the optional per-camera frame limit. The benchmark uses the NVIDIA URI hardware decoder or the AMD Program MP4 parser and device-bound VA decoder. Each feeds its native GPU surfaces directly to an unpaced GStreamer fakesink. No camera pairing, spatial conversion, stitching, inference, display or encoding is needed.

Each camera reports decoded frames, elapsed wall time and FPS. The total divides all frames by wall time through the last camera's completion. This includes decoder startup, file I/O, chapter transitions and shutdown. Compare the same game and frame limit across machines. The separate [stitching benchmark](stitching-benchmark.md) measures aligned panorama throughput.
