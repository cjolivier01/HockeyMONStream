# Detection precision

Program Controls → Detection selects the detector model and then FP32, FP16,
BF16 or INT8 for it. Changes apply on the next run; Save Preset stores them in
the game configuration and includes them in exported jobs. FP32 remains the default.
“Use saved detector configuration” cancels an unsaved precision choice and keeps
custom/inherited configurations and engines intact. Reset Controls selects FP32.
Selecting a bundled precision replaces a conflicting engine override as well as
its inference config, including an inherited override.

| Precision | Preparation |
| --- | --- |
| FP32 | Built and cached by nvinfer when needed |
| FP16 | Built and cached by nvinfer when needed; no calibration |
| BF16 | Built, inspected and cached automatically when needed; no calibration |
| INT8 | Offline calibration/quantization and engine build; accuracy evaluation required |

## Detection model

Qt and the browser share `DetectorOptions` to classify saved/inherited controls.
The canonical structural FP32 selection lives at
`pipeline.primary-gie.config-file` in the synchronized baseline. Browser model
and precision edits are saved controls and unsaved Play drafts. Read-only native
metadata distinguishes bundled recipes from custom engines; ordinary HTTP
polling never starts native processing. CPU resolver, Qt and Chromium checks
cover these control transitions. GPU inference and preparation still require
paired hardware validation.

`hstream_ui.detector_models` in `configs/baseline.yaml` lists the models the
Detection tab offers. Each entry names a `config_prefix`: the bare prefix is the
FP32 inference config and the selected precision appends `_fp16`, `_bf16` or
`_int8`, so a model contributes four `configs/config_infer_*.yaml` files. The
first entry is the default and the one Reset Controls restores.

| Model | Network | Inference size | Classes | Prefix |
| --- | --- | --- | --- | --- |
| Hockey roles (default) | YOLOv8-m | 1984x736 | 3 (person/goalie/official) | `config_infer_yolov8m_hockey_roles` |
| Hockey roles, distilled | YOLOv8-s | 1984x736 | 3 (person/goalie/official) | `config_infer_yolov8s_hockey_roles` |
| Basic | YOLOv8-m | 1984x736 | 1 (person) | `config_infer_yolov8_hockey` |
| Distilled | YOLOv8-s | 1408x544 | 1 (person) | `config_infer_yolov8s_hockey` |

The distilled model is a YOLOv8-m to YOLOv8-s knowledge distillation trained at
1408x544, exported by `scripts/export_hm_yolov8_onnx.py`. It is roughly a
quarter of the default's detector cost, at some accuracy.

The basic and older distilled models emit only person. Both hockey-roles models
use three classes and role-aware tracking controls. Revalidate
tracking and the oversized-player thresholds on any game switched between them
rather than assuming the tuning carries over.

The distilled hockey-roles S model is currently available through the native
HStream backend only. HockeyMON does not yet have its matching detector
profile, so its detector menu omits that option rather than accepting a model
it cannot run.

Model selection is per game: it is stored as `pipeline.primary-gie.config-file`
in the game's `config.yaml`, the same key the precision choice uses. A prepared
INT8 engine is recorded with the model it was built from
(`hstream_ui.detector_int8.model`) and is only reused for that model; selecting
a different one falls back to that model's own engine path.

The low-memory GPU profile treats every catalogued model as bundled, so all of
them get the batch-one and 64 MiB workspace sizing on small GPUs. A detector
config outside the catalog is still treated as the user's own and keeps whatever
sizing it declares.

`./run.sh --models-fp16|--models-int8|--models-bf16` act on the default family
unless given `--models-detector=<config_prefix>`. Without it they override a
game's saved model choice as well as its precision. Build the distilled model's
BF16 engine with:

```sh
./run.sh --game-id=GAME --models-bf16-build --models-detector=config_infer_yolov8s_hockey
```

FP16/BF16 permit mixed execution with higher precision where required. The
engine's name is not evidence of its internal precision. The BF16 startup builder and offline builder
check that detailed engine inspection contains the requested tensor type and
writes `<engine>.layers.json` for inspection. It preserves FP32 network input and
output for the current `NvDsInferParseYolo` parser.

## Select the correct SDK

`src/apps/int8-calib-builder` builds against one coherent SDK selected by
`HSTREAM_TENSORRT_SDK_ROOT` (an SDK directory containing `include/` and `lib/` or
`lib64/`; a distribution `/usr` layout is also supported). The default is `/usr`,
or the Jetson sysroot for `--config=jetson`. Both detector and player builders use
`bazel/tensorrt_sdk_common.bzl` to select headers matching DeepStream's TensorRT
runtime and parser. Native builds check the full runtime version, including the
build number; cross-builds check the library release without executing target code.
If the selected SDK is not on the system loader path, include its library directory in `LD_LIBRARY_PATH`
when invoking the builder; the SDK selection alone configures build dependencies.

With native Linux x86_64 TensorRT 10.16.1 build 11, missing or incompatible system
headers trigger the same SHA256-pinned NVIDIA header download as the player
builder. `make perf` needs no SDK override on this installation, even with
TensorRT 11 system headers. Only headers are extracted into Bazel's external
repository; runtime libraries and system packages remain untouched. The first
fetch requires network access and `dpkg-deb`. Other runtime releases and Jetson
sysroots require matching installed headers. An explicit
`HSTREAM_TENSORRT_SDK_ROOT` never falls back to downloaded headers.

The YOLO custom inference plugin and its lifetime regression also use this SDK,
so they compile and link against the same TensorRT runtime as DeepStream.

Use the SDK corresponding to **DeepStream's loaded inference runtime**. A newer
system TensorRT installation or Python package is not necessarily compatible.
For example, this development host's DeepStream 9.1 links TensorRT 10.16.1 even
though the default development files are TensorRT 11. Check with:

```sh
readelf -d /opt/nvidia/deepstream/deepstream/lib/libnvds_infer.so | rg nvinfer
export HSTREAM_TENSORRT_SDK_ROOT=/path/to/matching/TensorRT-SDK
bazelisk build --config=opt //src/apps/int8-calib-builder:int8-calib-builder
```

BF16 preparation runs inside native pipeline startup for desktop, CLI and browser
jobs, including installed packages. Its SDK uses the same DeepStream-matched
selection as the player-model runtime. A missing, empty, incompatible or
wrong-precision BF16 engine is rebuilt from the selected inference recipe's
ONNX. Only that recipe's declared asset is fetched, and only when preparation is
needed. A valid cached engine works without its source ONNX or network access.
Cache preparation is serialized across runners; Stop cancels download, lock
waiting and TensorRT build progress. A failed build keeps the previous engine;
only a deserialized engine with inspected BF16 tensors and FP32 parser boundaries
is published. Runtime configs remove nvinfer's FP32 rebuild path afterward.
Automatic builds record the canonical source, declared digest, ONNX/external
weight hashes and engine hash in `<engine>.source.yaml`. Changed source paths or
bytes trigger preparation; offline hits retain the recorded source identity.
An interrupted publication retains a pending record and is rebuilt. Existing
externally prepared engines without this record retain engine-only validation.

Recording INT8 preparation still uses the source-checkout tool described below.
Build engines on the target GPU/runtime; do not copy desktop engines to Jetson.

The recording preparation helper and wrapper build commands compare the
builder's `--runtime-info` with `hstream-cli --tensorrt-runtime-info` **before
building**. The CLI resolves `getInferLibVersion` through DeepStream's
`libnvds_infer.so` dependency handle, rather than opening the system's
unversioned `libnvinfer.so`. The full TensorRT version and CUDA GPU UUID must
match. This catches a coherent TensorRT 11 builder paired with TensorRT 10
playback, in addition to the builder's SDK/header check. The CLI also prints
the library path to stderr. Inspect both executables with `ldd` when diagnosing
loader overrides.

## Engine names and GPU selection

Generated engine names include a sanitized CUDA GPU model and precision, for
example `detector_NVIDIA_GeForce_RTX_5090_int8.engine`. CUDA device properties
honor `CUDA_VISIBLE_DEVICES`; `gpu0` alone cannot distinguish different GPUs.
FP32/FP16 cache builds tag the staged ONNX name, so DeepStream's derived engine
name also contains the GPU model. Separate cache directories prevent one GPU
from overwriting another GPU's engine or runtime configuration.

Bundled inference paths contain `{gpu}` plus the precision suffix. The native
runner resolves the token using the effective inference GPU, preserving engines
for other GPUs and precisions. UI presets retain that token for ordinary bundled
choices. Recording preparation saves an explicit, immutable engine path and
provenance for that particular build. Explicit custom paths remain explicit;
prepared INT8 engines retain their explicit preparation requirement. BF16
recipes rebuild incompatible caches using their own source model and precision. Resolve a template for CUDA GPU 0 with:

```sh
bazel-bin/src/apps/hstream-cli/hstream-cli --resolve-engine-path '/path/detector_{gpu}_bf16.engine'
```

## Prepare INT8 from a recording

Complete stitching calibration, stop playback, then open **Program Controls →
Detection → Prepare INT8 from recording**. Opening the dialog first saves the current preset and uses its Detection model. Choose 16–256 samples (default 64).
The required `hstream_ui.int8_preparation.samples` and `play_when_ready` baseline keys seed the dialog (64 and true); missing or invalid values fail startup. The browser contract reads the same defaults and native sample bounds.
The preparer samples stitched panoramas at evenly spaced interior timestamps
across the complete synchronized recording. This currently decodes/stitches the
recording once; it does not seek directly to the selected times. Detection,
tracking, audio and production outputs are disabled for this pass.

Only selected images cross to host memory, after GPU conversion to the exact
detector input dimensions (at most four megapixels). Source ROI alignment,
default NVIDIA resize filtering, truncation and symmetric black padding match
the bundled nvinfer preprocessing. The optional CPU ONNX Runtime quantizer
consumes these prepared PNGs without a second resize. Ordinary playback does
not acquire a video readback path.

Build the native tools with the SDK selected above, and install the optional
offline Python environment:

```sh
bazelisk build --config=opt //src/apps/hstream-cli:hstream-cli \
  //src/apps/hstream-ui:hstream-ui //src/apps/hstream-assets:hstream-assets \
  //src/apps/int8-calib-builder:int8-calib-builder
python3 -m venv /path/to/precision-tools
/path/to/precision-tools/bin/pip install onnx onnxruntime numpy opencv-python-headless
HSTREAM_INT8_PYTHON=/path/to/precision-tools/bin/python bazel-bin/src/apps/hstream-ui/hstream-ui
```

`HSTREAM_INT8_PREPARER` and `HSTREAM_INT8_BUILDER` optionally override source
tool paths. Automatic preparation currently supports the bundled self-contained
FP32 NCHW detector and CUDA GPU 0; unsupported inputs fail before publication.
Installed native packages do not include Python or the quantizer; they can
play previously prepared engines.

The dialog selects and saves INT8 only after capture, quantization, engine
inspection and source/geometry verification succeed. **Play from the beginning
when ready** starts Program playback at zero using the new engine. Cancellation
stops preparation children and preserves the prior detector selection. Failed
or partial capture cannot publish an engine. This is an offline preparation
pass; it does not rebuild the inference element during live playback.

Bundles live under `${HSTREAM_TENSORRT_CACHE_DIR}/recording-int8` (or the normal
per-user TensorRT cache). Each immutable bundle retains PNGs, exact paired source
timestamps, recording file bindings, stitching generation, model/config/image
hashes, GPU/runtime identity, quantized ONNX, engine and layer inspection. Game
YAML stores the engine/manifest in `hstream_ui.detector_int8` and selects the
engine through the normal `pipeline.primary-gie` overrides; exported jobs use
that same path. Keep the selected bundle available until its preset is changed.

For unattended preparation, which prints `HSTREAM_INT8_READY` and does not edit
the game configuration:

```sh
/path/to/precision-tools/bin/python scripts/prepare_recording_int8.py \
  --cli bazel-bin/src/apps/hstream-cli/hstream-cli \
  --builder bazel-bin/src/apps/int8-calib-builder/int8-calib-builder \
  --assets bazel-bin/src/apps/hstream-assets/hstream-assets \
  --app-config configs/ds_hockey_app_config.yaml \
  --detector-config configs/config_infer_yolov8_hockey_int8.yaml \
  --game-id GAME --samples 64
```

Evaluate accuracy on separate frames/games before choosing INT8 for production.

## BF16

Selecting BF16 in Detection prepares the selected model automatically before
video starts, using TensorRT 9/10 on Ampere and later GPUs. Default CrowdHuman,
Distilled and Hockey Roles use distinct source assets and caches. An unsaved
model/precision choice applies to the next Play; the saved preset never overrides
that explicit choice. The initial build can take several minutes.

Both automatic and offline conversion require BF16 convolution tactics, while
allowing other operations to retain higher precision and keeping parser I/O in
FP32. Merely enabling BF16 can produce an entirely FP32 engine on Orin. Engine
inspection still rejects a result without BF16 tensors. Hardware regression:
set `HSTREAM_BF16_TEST_ONNX` to the selected FP32 ONNX and run
`//src/apps/int8-calib-builder:bf16_engine_test` on its target GPU/runtime.

For explicit offline preparation, the existing builder remains available:

```sh
MODEL="$HOME/.hstream/models/hm_crowdhuman_yolov8_m_1984_736_epoch90-4b701af53e11cd79.onnx"
bazel-bin/src/apps/int8-calib-builder/int8-calib-builder \
  --precision=bf16 --onnx="$MODEL" \
  --engine="${MODEL}_b2_gpu0_{gpu}_bf16.engine" --batch-size=2 --min-batch-size=1
```

The source wrapper also supports `./run.sh --game-id=GAME --models-bf16-build`.
The wrapper explicitly downloads declared source assets. Ordinary startup
downloads the source only when its selected BF16 cache needs preparation. Wrapper precision flags replace saved UI engine
selections; later explicit `--options` retain their usual precedence.
Keep `HSTREAM_TENSORRT_SDK_ROOT` set when the wrapper rebuilds the tool.

TensorRT 11 removes the weakly typed precision flags. It requires an already
typed BF16 ONNX with FP32 input/output boundaries and `--explicit-precision`.
Automatic FP32-ONNX-to-BF16 conversion and this offline tool do not support
TensorRT 11; a compatible, already prepared typed BF16 engine can still load.
Neither path silently substitutes FP32 or FP16.

## INT8 with explicit Q/DQ

Use representative **stitched** frames covering lighting, camera angles and
player sizes. Keep evaluation frames/games separate. The normal detector sees
the stitched panorama; raw camera frames or repeated images are insufficient to
establish production accuracy. A bounded offline extraction from stitched video
avoids adding video readback to the running pipeline.

Create an image list with one filename per line (relative paths resolve against
the list's directory), then prepare the quantized model:

```sh
python3 -m venv /path/to/precision-tools
/path/to/precision-tools/bin/pip install onnx onnxruntime numpy opencv-python-headless
/path/to/precision-tools/bin/python scripts/quantize_detector_onnx.py \
  --onnx="$MODEL" --image-list=/path/to/stitched-images.txt \
  --output=/path/to/detector-int8-qdq.onnx
bazel-bin/src/apps/int8-calib-builder/int8-calib-builder \
  --precision=int8 --explicit-precision --onnx=/path/to/detector-int8-qdq.onnx \
  --engine="${MODEL}_b2_gpu0_{gpu}_int8.engine" --batch-size=2 --min-batch-size=1
```

The manual image-list quantizer uses RGB, centered black padding, bilinear resize, NCHW FP32 and
normalization matching the bundled inference config. It quantizes Conv/MatMul
weights and activations symmetrically to INT8 with per-channel weights and keeps
biases floating point because TensorRT cannot consume ORT's INT32 bias DQ nodes.
It supports dynamic or batch-one FP32 input with fixed spatial dimensions. A
custom model with different preprocessing needs a matching calibration path.
The source model and an existing destination remain intact on failed conversion.
Use `--preprocessed` with the native sampler's detector-sized images to preserve
the runtime's exact GPU resize/padding instead of the manual bilinear path.

The builder validates Q/DQ presence and FP32 I/O, builds the dynamic batch
profile, deserializes and inspects the result, and publishes the engine via a
temporary file. A legacy calibration table is not required to load this engine.
The same explicit-model path also compiles with TensorRT 11; use that SDK only
when it matches the intended deployment runtime.

TensorRT 8–10 legacy image calibration remains available through
`--precision=int8 --image-list=... --calib-table=...` or the existing
`--models-int8-calibrate` wrapper. It is not universally supported: the legacy
path failed in TensorRT's compiler on this RTX 5090/10.16.1 combination, while
explicit Q/DQ succeeded. The wrapper's default raw-camera sampling is a
convenience for experiments, not a qualified production calibration set.

## Loading and validation

The BF16/INT8 inference YAMLs declare `hstream-prebuilt-precision`.
`TensorRtModelCache` requires a nonempty engine and gives DeepStream an
engine-only runtime config, removing ONNX/calibration/custom-builder fallback
inputs. Source ONNX assets are on-demand; runtime acquires detector assets only
after resolving game/user/CLI configuration layers. Missing or incompatible
engines therefore fail rather than silently rebuilding a different precision. Existing custom configurations without this
marker retain their behavior; legacy `_bf16.engine` names also receive this
protection. No inference precision is changed live or during calibration-only
playback.

Validate prepared engines with the intended runtime, layer inspection and
`scripts/compare_detection_accuracy.py`. Include an FP32-vs-FP32 control, report
class-aware precision/recall/F1, and inspect small-player misses and track
fragmentation. `scripts/benchmark_model_precision.py` measures throughput, but
its engine filename checks alone do not establish layer precision. Keep FP32
as the default until representative held-out results justify a change.

`make benchmark-detection GAME_ID=<game>` measures the default hockey model and
its distilled variant, or any catalogued model named with `--models`, at each
precision on stitched frames, preparing a missing INT8 engine from the
recording first; see [Detection benchmark](detection-benchmark.md). It measures
throughput and GPU load only, not accuracy.

### Detector startup check

Before playback, the NVIDIA CLI runs the installed DeepStream RGB-to-planar
preprocessing kernel on two known pixels on each GPU used by native primary
inference. A CUDA error, a zero tensor or incorrect channel values stops the run
and reports the GPU and DeepStream version. An unsupported PTX error indicates
that the driver cannot load the SDK's kernel for that GPU. Use a compatible
driver or DeepStream build and start a new run.

The check uses private device memory and a separate CUDA stream. It submits no
video buffers, advances no source clocks and does not run again on seek.
Externally supplied input tensors and inference-server graphs bypass it.
