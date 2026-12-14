# Hardware decode benchmark

```sh
make benchmark-decode GAME_ID=caha-golden-bears
make benchmark-decode GAME_ID=caha-golden-bears GPU_TYPE=amd BENCHMARK_ARGS='--frames=600'
```

The target builds the optimized local `hstream-cli`. Both benchmark targets prefer NVIDIA on a mixed machine and select AMD on an AMD-only machine. Set `GPU_TYPE=amd` or `GPU_TYPE=nvidia` to choose explicitly. AMD needs the same ROCm and VA runtime as Program playback. `make perf-rocm` prepares it.

With an existing build, run `hstream-cli --benchmark-decode GAME_ID [--frames=N]`. The native game root follows the usual preferences and `HM_GAME_DIR` override. No saved calibration is required. The command reads the saved Left, Center and Right camera roles and ordered playlists or uses stitching's camera discovery, including `cam1`, `cam2` and further camera directories. A scoreboard-only recording and a published panorama are excluded from automatic selection.

Each camera starts at the beginning and runs concurrently. It decodes its own chapters in order until video EOS or the optional per-camera frame limit. The benchmark uses the NVIDIA URI hardware decoder or the AMD Program MP4 parser and device-bound VA decoder. Each feeds its native GPU surfaces directly to an unpaced GStreamer fakesink. No camera pairing, spatial conversion, stitching, inference, display or encoding is needed.

**Simultaneous decode FPS** is the lowest per-camera FPS from the concurrent run. Cameras running at 59 and 60 FPS report 59 FPS. Each camera’s rate divides its frames by wall time from the shared start through its own completion, including decoder startup, file I/O, chapter transitions and shutdown. Each camera drains its full selection even when the playlists have different lengths. The total line gives the frame count and elapsed time for the whole run. Compare the same game and frame limit across machines. The separate [stitching benchmark](stitching-benchmark.md) measures aligned panorama throughput.
