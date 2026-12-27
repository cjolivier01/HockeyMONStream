Stitched archives keep the pipeline's stitched canvas at its configured size.
The archive branch scales the image on the GPU (on the Jetson, on VIC), only
when required by the selected encoder. In the NVIDIA application its
`nvvideoconvert` does that just before batch demux and encoding; in the
streaming AMD runner the branch's bridge does it after the demux. Output
dimensions are even, preserve the canvas aspect ratio to rounding precision,
and never increase the image size.
Tracking, preview, and the `max-output-width` stitching setting retain their
existing behavior.

On the Jetson VIC, the board's hardware converter, converts and resizes every
archive this limit applies to: the stitched archive and the 4K and mobile
Program copies, 8-bit and Main10 alike. This conversion and resize remain in
NVMM and require no CPU frame readback. x86-64 and ARM64/SBSA use CUDA.

VIC does it there for two reasons. CUDA conversion does not support packed
10-bit RGB/BGR surface-array input. And on Jetson Linux 39.2.2 the SDK's
`NvBufSurfTransform` on the GPU faulted the GPU every time it was asked for the
baseline's `algo2` filter with a change of both size and format in one request
(RGBA 5792x3258 to I420 3840x2160, the 4K copy of a 5792x3258 Program): by a
program that makes only that SDK call, by master and by v0.1.17. It did so
too for `cubic` from 4096x2304 to 3840x2160. The kernel logs `sm machine check
err` and an MMU fault, `invalid pde`, `virt write`, and the process's later
CUDA calls fail. The same `algo2` request on VIC did not fault, nor did the
GPU with bilinear or the default filter, nor with `algo2` and the change of
size alone. `algo2` with a change of format alone was not tried.

So `video_out.program_4k_interpolation` and
`video_out.program_mobile.interpolation` have their VIC meanings on the Jetson:
`algo2` is VIC's 10-tap filter there, and GPU super-sampling on x86-64. The
10-tap filter is not an average of the footprint: reducing 5792x3258 to
3840x2160 it lets through about half the aliasing bilinear does, and it
overshoots a hard edge by a few levels.

VIC reduces by at most 16 to 1 on each axis, from a source of at most 16384 on
a side (measured with VIC alone: 6400x3200 to 400x200 is converted, 398 wide or
198 high refused; a source 16385 on a side refused). Past either, the SDK
refuses every frame, and in the application that is no error on the bus but a
run that makes no frame. So on the Jetson such an archive fails the launch by
name: before the graph is built where the Program's size is known (a mobile
ceiling of 320x180 from a 5792x3258 Program), otherwise at the first CAPS of
the archive's converter, as an error on the bus. x86-64 and ARM64/SBSA have no
such check.

On the Jetson the hardware encoder of every file archive, the Program master's
and the stitched archive's too, imports the converter's frames
(`output-io-mode=dmabuf-import`). x86-64 and ARM64/SBSA keep `mmap`, which the
sink bin asks for wherever a sink's configuration names no mode: YAML has no
key for one, a key-file has (`output-io-mode`).
On Jetson Linux 39.2.2 a frame handed to `nvv4l2h265enc` in `mmap` mode came
out of the stream spread over the height that encoder codes, the next multiple
of 32 rows, and cut at its own: a 3840x2160 archive, coded as 3840x2176,
showed the picture's first 2,144 rows over its 2,160, one row repeated every
136, and its last 16 rows nowhere; a 5792x3258 one, coded as 3264 rows, lost
its last 6; Main10 did the same. So did `nvv4l2h264enc`, which codes a
multiple of 16 rows, at 1920x1080 (coded as 1088 rows, it lost its last 8),
and not at 2160. An imported frame, and one handed over in the element's
default mode, came out row for row. The rows the stream crops then repeat the
picture's last row in HEVC; in H.264 at 1920x1080 they are one flat level.
`gst-launch-1.0` shows it with the SDK's elements and GStreamer's and nothing
else in the process: a picture whose rows all differ, through `nvvideoconvert`
into `nvv4l2h265enc output-io-mode=2`, and the same with `output-io-mode=5`.
On x86-64 (RTX 4090) the same pictures, HEVC at 3840x2160 and H.264 at
1920x1080, came out row for row in `mmap` mode, in the default mode and asked
to import. ARM64/SBSA was neither built nor run for this: its entry in the
table is x86-64's.

Only the sink bin's file branch names a mode. Its RTSP and WebRTC branches,
the browser preview's target, the Highlights export, the experiment task's
qualification pipelines, `video-player`'s recording, `dual-record` and
`simple-pipeline` name none, so their hardware encoders run in the element's
default mode.

The limit is queried for the selected codec and GPU at startup:

- Discrete NVIDIA GPUs and ARM64/SBSA use `NvEncGetEncodeCaps` for minimum/maximum width
  and height and the maximum macroblocks per frame. The pinned NVENC 11.1 header
  is used only for the API declarations; `libcuda.so.1` and
  `libnvidia-encode.so.1` come from the installed NVIDIA driver.
- Jetson uses the encoder device's `VIDIOC_ENUM_FRAMESIZES` query for H.264 or
  H.265. It uses `libv4l2` so the query follows the same NVIDIA device wrapper as
  the GStreamer encoder.

For example, the RTX 5090 tested here reports maximum dimensions of 8192x8192
for HEVC and 4096x4096 for H.264. The Jetson Orin tested here reports 7680x7680
for HEVC and 4096x4096 for H.264. These are queried values, not hardcoded
defaults. The `nvv4l2h264enc` / `nvv4l2h265enc` pad templates report unbounded
dimensions and therefore cannot establish the hardware limit.

The opt-in streaming AMD runner asks the selected VA HEVC encoder instead: the
width and height ranges its sink pad offers for linear P010 DMA-BUF input
(`VaStitchedArchiveBranch::OutputSize`). It prints the panorama and the fitted
size as `HSTREAM_AMD_PANORAMA` before it starts. On the Radeon 780M and the
RX 9060 XT tested here that is 8192x2160 for a 12,348x3,258 panorama. Its
archive branch converts and resizes on VA and HIP, not CUDA. See
[AMD status and tests](amd-gpu.md).

A failed capability query produces a startup error. In the NVIDIA application
a canvas with an aspect ratio that cannot fit both the minimum and maximum
dimensions without upscaling produces a stream error; the streaming AMD runner
refuses it at startup. Software encoding retains its existing behavior.

References:

- [NVIDIA Video Codec SDK programming guide](https://docs.nvidia.com/video-technologies/video-codec-sdk/11.1/nvenc-video-encoder-api-prog-guide/index.html)
- [NVENC capability definitions](https://github.com/FFmpeg/nv-codec-headers/blob/n11.1.5.3/include/ffnvcodec/nvEncodeAPI.h)
- [V4L2 frame-size enumeration](https://docs.kernel.org/userspace-api/media/v4l/vidioc-enum-framesizes.html)

Validation tools:

```
bazelisk run --config=opt //src/apps/apps-common:encoder_dimensions_test
bazelisk run --config=opt //src/apps/apps-common:archive_converter_compute_test
bazelisk run --config=opt //src/apps/apps-common:archive_encoder_io_mode_test
bazelisk run --config=opt //src/apps/apps-common:encoder_dimensions_gpu_test
bazelisk run --config=opt //src/apps/apps-common:encoder_dimensions_gpu_test -- h264
bazelisk run --config=opt //src/apps/apps-common:encoder_dimensions_gpu_test -- main10
bazelisk run --config=opt //src/apps/apps-common:program_4k_archive_gpu_test
bazelisk run --config=opt //src/apps/apps-common:program_h264_archive_gpu_test
```

`archive_converter_compute_test` needs no GPU: it holds which converter an
archive gets on each platform, the table of the encoders' io mode
(`archive_encoder_io_mode`) and this build's constant, that the limit's
installer sets the converter for both bit depths, VIC's bounds on each side of
each, and the error the Jetson's build puts on the bus at the CAPS. It does
not hold that the sink bin asks an encoder for that mode.
`archive_encoder_io_mode_test` does, with no encoder and no pipeline started:
one stand-in, registered under the converter's and the two hardware encoders'
factory names, keeps the io mode it is given, and the test builds the Program
master's branch from the factory for HEVC and for H.264, with a sink that
names no mode, one that names `mmap` and one that names the import. The
derived copies and the stitched archive get their mode from the same
statement; they are not built there, because the factory asks the encoder's
device for their sizes before it has built them, which needs the hardware.
What the mode does to a picture is held only by the two manual Program archive
tests below, which also read `output-io-mode` from every real encoder the
factory built.

The manual GPU test requires three nonempty encoded frames from 10000x3000
RGBA input (BGR10A2 for Main10), and verifies both the encoder's fitted NVMM
input and a sibling branch's unchanged NVMM canvas.
It uses `ffmpeg` to decode one test frame to 32x32 RGB and checks its expected
color: unsupported NVIDIA transforms can emit nonempty encoded buffers containing
blank pixels. This bounded CPU decode exists only in the manual test.
The two Program archive tests, manual too, build the master, the 4K copy and
the mobile copy from a red picture whose last 16 rows are blue, as HEVC and as
H.264. Besides that 32x32 sample they decode each archive's last 32 rows and
hold them to the band: an archive spread over its coded height shows 8 rows of
it at 1080 rows and none at 2160. The HEVC one also builds the stitched
archive's own sub-bin from the factory, as Main and as Main10: its converter,
the brand mark, the batch demux and the encoder, fed a batch of one from the
application's mux (`hstreamlosslessmux`; the batch demux passes no frame from
the SDK's first `nvstreammux`) with a blue 1920x1080 picture whose last 16
rows are green. It holds that archive to the band, to the mark's pixels in the
stream and to its encoder's io mode. It is the only test that runs that
sub-bin without the application, a stitcher and a recording.
These tests read their archives back with the `ffmpeg` on `PATH`, which has to
decode HEVC and H.264 in software and to crop and scale. The Jetson's own
`ffmpeg` (Jetson Linux 39.2.2) has hardware decoders only and, called as the
tests call it, decodes none of these archives: put one with software decoders
ahead of it on `PATH` there. A test that gets nothing back says so and fails.
On Jetson, add `--config=jetson` to these commands. For headless SSH checks,
unset a forwarded `DISPLAY` so NVIDIA EGL uses the local device.

Desktop output selection is independent: **Archive File** records full-size
Program output, **Encode 4K Program** records only the bounded Program output
when selected alone, and **Archive Stitched** records the stitched canvas in
both Program and Stitching Calibration modes. The two Program outputs are
disabled in Stitching Calibration. Each selected output is finalized to its
own MP4 when the run completes. Stop retains the interrupted working MKV.
A successful 4K-only run publishes requested DriveGPT telemetry independently
to the game directory; its coordinates still describe the full-size Program.

Stitcher/cropper output caps and fitted encoder caps explicitly declare square
pixels. Without that constraint, converter negotiation can invent an anamorphic
pixel aspect ratio even when the encoded frame dimensions are correct. GPU
previews draw the video texture with blending disabled before drawing overlays;
packed 10-bit conversion can leave low alpha in RGBA video, which must not make
the video transparent on subsequent frames.
