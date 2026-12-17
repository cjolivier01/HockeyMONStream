# Primary detector comparison on pinned hockey frames

The AMD `hminfer` element accepts a single packed RGBA or RGB10A2 panorama
on the detector's HIP device. It runs MIGraphX and attaches SDK object records
and the pre-tracker snapshot to the frame. In full-frame mode the configured
interval counts from startup and resets on flush-stop. Skipped frames carry an
empty snapshot. Desktop telemetry capture uses the shared ROCm graph.
The NVIDIA reference uses the production primary GIE bin.

Place `hminfer` before a tee whose sibling demux reads panorama metadata. The
detector updates the shared batch in place. The demux copies object and user
metadata while traversing their source lists, and a lock held by the detector
alone cannot serialize those reads. The retained-reference fixture checks
that inference preserves the input buffer's identity.

## Inputs and reproduction

Use the first left chapter from the [reference run](reference-run.md).
Its SHA-256 is `43867615c8fccf65f63c09aa5e0e63c0bef01deb57f40e60b1f5107771e2d3a5`.
The 32 stills sample 60 through 122 seconds inclusive, two seconds apart.
Each still is a 3840×2160 image from one camera. This exercises the
detector in isolation. Stitched-panorama quality and player tracking need
separate comparisons.

From the repo root, with `chapter` pointing to that file and `frames` to an
empty directory, reproduce the pinned PNGs:

```sh
set -eu
repo=$PWD
for mark in $(seq 60 2 122); do
  name=$(printf 'camera-left-%03ds.png' "$mark")
  ffmpeg -nostdin -loglevel error -threads 3 -ss "$mark" -i "$chapter" \
    -map 0:v:0 -frames:v 1 -vf scale=3840:2160:flags=bilinear \
    -pix_fmt rgb24 -threads 2 "$frames/$name"
done
(cd "$frames" && sha256sum -c "$repo/scripts/reference_detector_frames.sha256")
```

Use the same inference YAML for the standard-profile comparison. The shipped default is the
three-class `configs/config_infer_yolov8m_hockey_roles.yaml` at FP32.
The earlier comparisons below used the person-only CrowdHuman model.
Both models take 1984×736 RGB and use a 0.25 confidence threshold.
On NVIDIA, build
`//src/apps/apps-common:tiled_inference_fixture` and
`//src/libs/nvdsinfer_custom_impl_Yolo:nvdsinfer_custom_impl_Yolo`.
Set `parser_so` to the built parser's absolute path. On the NVIDIA host,
create a fresh directory for each mode and write a private DeepStream YAML
with a copy of the ONNX beside it. DeepStream serializes the rebuilt engine
alongside the ONNX. The fixture requires that output path to be vacant. Expose the DeepStream
plugins and libraries as for the NVIDIA CLI.

```bash
mode=0  # 0 for full frame, 1 for two tiles
reference=roles-shipped
native_flags=()
case "$reference" in
  roles-shipped|roles-strict)
    inference_yaml=configs/config_infer_yolov8m_hockey_roles.yaml
    if [[ "$reference" == roles-shipped ]]; then native_flags+=(--native-fp32-defaults); fi ;;
  roles-low)
    inference_yaml=configs/config_infer_yolov8m_hockey_roles_fp16.yaml
    native_flags+=(--low-memory-reference) ;;
  crowdhuman-fp16) inference_yaml=configs/config_infer_yolov8_hockey_fp16.yaml ;;
  crowdhuman-fp32) inference_yaml=configs/config_infer_yolov8_hockey.yaml ;;
  *) exit 2 ;;
esac
run_dir=$(mktemp -d)
native_yaml="$run_dir/infer.yaml"
native_report="$run_dir/native.tsv"
python3 - "$native_yaml" "$parser_so" "$mode" "$inference_yaml" "$reference" <<'PYCONFIG'
import hashlib, os, shutil, sys
from pathlib import Path
import yaml

path, parser, mode = Path(sys.argv[1]), Path(sys.argv[2]), int(sys.argv[3])
config = yaml.safe_load(Path(sys.argv[4]).read_text())
prop = config["property"]
for key in ("onnx-file", "labelfile-path"):
    source = Path(os.path.expandvars(prop[key])).resolve(strict=True)
    local = path.resolve().parent / source.name
    shutil.copyfile(source, local)
    pin = next(a["sha256"] for a in config["pretrained-assets"] if a["property"] == key)
    if hashlib.sha256(local.read_bytes()).hexdigest() != pin:
        raise ValueError(f"Unexpected {key} contents")
    prop[key] = str(local)
prop["custom-lib-path"] = str(parser.resolve(strict=True))
if sys.argv[5] != "roles-shipped":
    prop["batch-size"] = 2 if mode else 1
if sys.argv[5] == "roles-low":
    prop["workspace-size"] = 64
precision = {0: "fp32", 2: "fp16"}[prop["network-mode"]]
prop["model-engine-file"] = f"{prop['onnx-file']}_b{prop['batch-size']}_gpu{prop['gpu-id']}_{precision}.engine"
path.write_text(yaml.safe_dump({"property": prop, "class-attrs-all": config["class-attrs-all"]}))
PYCONFIG
(
  unset NVIDIA_TF32_OVERRIDE
  case "$reference" in roles-strict|crowdhuman-fp32) export NVIDIA_TF32_OVERRIDE=0 ;; esac
  "$native_bin/tiled_inference_fixture" "$native_yaml" "$frames" "$mode" \
    0.2 0.5 1 "$native_report" "${native_flags[@]}"
)
```

On AMD, build `//src/gst-plugins/gst-hminfer:panorama_infer_fixture` with
`--config=opt --config=rocm` and use the same MIGraphX runtime as the CLI.
Copy the native TSV to the comparing host and keep the same mode and native flags. Each
fixture sorts the corpus by filename, hashes the bytes it decodes, and
uploads each still to the GPU once. For the `roles-low` reference, run the
AMD fixture and comparator first with the baseline's
`config_infer_yolov8m_hockey_roles.yaml` and then with the explicit
`config_infer_yolov8m_hockey_roles_fp16.yaml`. Keep the same NVIDIA report
and use a separate AMD report for each run.

```bash
"$amd_bin/panorama_infer_fixture" "$inference_yaml" \
  "$frames" "$amd_report" "$mode" 0.2 0.5 1073741824
python3 scripts/compare_panorama_detections.py "$native_report" "$amd_report" \
  "$inference_yaml" --mode "$mode" "${native_flags[@]}"
```

The comparator checks the actual model and label SHA-256 against the pins
in the inference YAML, then checks the backend, precision selection, inference
interval, parser confidence, NMS threshold and top-k. It requires the
selected full-frame or two-tile mode on both sides. The two-tile reference
uses 0.2 overlap and 0.5 merge IoU. Both reports must account for every
pinned frame digest and object. The comparator exits unsuccessfully when
the [detector acceptance limits](gpu-backend-parity-design.md#equivalence-and-validation)
are missed. Confidence and geometry come directly from SDK metadata before tracking.

## December 16 shipped hockey-roles qualification

The standard-profile FP32 hockey-roles detector passed the 32-frame gate in full-frame
and two-tile inference on the RX 9060 XT and Radeon 780M. The reference
was the RTX 5090 production primary GIE on DeepStream 9.2 and TensorRT
10.16.1. Each run built its own engine with the shipped batch size of two
and the native FP32 math settings. The engine profile accepted one through
two images, with an optimum of two. Full-frame inference submitted one
image and tiled inference submitted two. The AMD comparisons used native
MIGraphX 2.12 on the RX 9060 XT and 2.19 on the 780M.
With the automatic memory profile on NVIDIA GPUs of 8 GiB or less, the CLI
selects the FP16 roles YAML and a 64 MiB workspace. Its batch size is one
full frame and two when tiling is enabled. See the [low-memory profile
comparison](#low-memory-hockey-roles-profile).

The ONNX SHA-256 was
`094091b5e6568e394447e3df2693ddcdf22da43d1367897eb1d836dd798058eb`.
The label file SHA-256 was `0d7db9d98bb41e4381ed751405073fe88e492098b0ec5b9d24d7223970c7c051`.
Each backend took RGB/255 with FP32 input shape `[batch, 3, 736, 1984]`
and produced decoded FP32 rows of shape `[batch, 29946, 6]`. Each row
contains the two box corners, confidence and class ID. The configured
threshold was 0.25, the NMS IoU was 0.45 and top-k was 300.
The input check hashed each submitted FP32 image at the inference boundary.
All 32 full-frame inputs matched NVIDIA byte for byte on both AMD GPUs.
In tiled mode both AMD GPUs submitted the same two images for every frame
as NVIDIA, with the two batch slots in the opposite order.

| Mode | NVIDIA boxes | AMD GPU | Within tolerance / matched | Missing / extra |
| --- | ---: | --- | ---: | ---: |
| Full frame | 1,438 | RX 9060 XT | 1,436 / 1,437 (99.93%) | 1 / 1 |
| Full frame | 1,438 | Radeon 780M | 1,436 / 1,437 (99.93%) | 1 / 1 |
| Two tiles | 1,435 | RX 9060 XT | 1,433 / 1,435 (99.86%) | 0 / 0 |
| Two tiles | 1,435 | Radeon 780M | 1,433 / 1,435 (99.86%) | 0 / 0 |

At 98 seconds both AMD GPUs reported an extra full-frame box at confidence
0.25026. At 104 seconds both missed a reference box at 0.25020. Both scores
fall inside 0.25 ± 0.05. No comparison had an empty-frame mismatch.
The reference produced 1,431 person detections in each mode and seven
official detections full frame or four tiled. Neither mode produced a goalie
detection. Goalie accuracy and stitched-game tracking need separate data.

A second reference used the existing explicit FP32 fixture with TF32 disabled
and an engine batch size of one for full frame and two for tiles. Both AMD GPUs
matched every reference box within tolerance, 1,438 full frame and 1,435
tiled. Rebuilding the two shipped-setting engines independently reproduced
the table's counts on both AMD GPUs. The following hashes identify the first
set of reference engines.

| TensorRT reference | Full-frame engine SHA-256 | Two-tile engine SHA-256 |
| --- | --- | --- |
| Shipped FP32 | `b6b39d82dfb3c957c7ecd891346f03a8bd5e5d102281b411debb00f31077a16e` | `3bdab23ce60952435578b39f76804efd9c2dd404588c0ec70746a4a39193b177` |
| Explicit FP32, TF32 disabled | `ee3c3b87a2d4798c06b0d25cd8f07fc4f074b751da4add3c1f02085fdc3cc127` | `04c889c325abf9a7e43b9d23c43eed1d71d894c9bfe18050a2236ca0291a79ff` |

### Goalie detections during game play

The second corpus uses chapter three of the same recording. Before running any
detector, we selected both cameras at 60 through 510 seconds from chapter start,
every 30 seconds. All 32 frames were scored. The right camera shows the net. At
90 seconds the full-frame box encloses a yellow-jersey goalie in pads by the
post. At 330 seconds it encloses a dark-jersey goalie at the same net. The
150-second full-frame box includes overlapping skaters and is harder to
interpret. These are unannotated frames. The counts measure agreement with
the RTX 5090 on class, box geometry and confidence. Ground-truth precision
and recall remain unmeasured.

The shipped FP32 settings above produced the following counts on **each** AMD
GPU. Both the all-class and goalie-only comparisons passed on the Radeon 780M
and RX 9060 XT. Every unmatched box was class 0 with confidence between 0.250
and 0.253. All nine full-frame and all eight tiled goalie pairs met both the
0.95 IoU and 0.02 absolute confidence limits. Across both GPUs and modes,
the lowest goalie IoU was 0.99496 and the largest confidence difference was
0.00386. The modes share eight goalie frames and the 150-second frame
accounts for the ninth full-frame box.

| Mode | RTX 5090 person / goalie / official | All classes within tolerance / matched | Missing / extra | Goalie boxes within tolerance / matched |
| --- | ---: | ---: | ---: | ---: |
| Full frame | 1,234 / 9 / 22 | 1,263 / 1,264 | 1 / 2 | 9 / 9 |
| Two tiles | 1,252 / 8 / 23 | 1,281 / 1,282 | 1 / 2 | 8 / 8 |

The reference engine SHA-256 was `1d59d21dcd2cd83439602e2d078a904bf8bdb2b525345dc5fb4382af7119fdba`
full frame and `dc22bef6e348134ce0a22817d593052a196b63410cdb8d574d684476c30daf44` tiled.
The chapter hashes are in [the recording manifest](../scripts/reference_run_inputs.sha256).
Set `game` to that recording and `frames` to an empty directory. FFmpeg 8.0.1
produced the [pinned RGB PNGs](../scripts/reference_detector_chapter_three_frames.sha256).

```bash
set -eu
repo=$PWD
manifest="$repo/scripts/reference_detector_chapter_three_frames.sha256"
for side in left right; do
  case "$side" in left) chapter=GX030107.MP4 ;; right) chapter=GX030106.MP4 ;; esac
  (cd "$game" && awk -v file="$chapter" '$2 == file' "$repo/scripts/reference_run_inputs.sha256" | sha256sum -c -)
  for mark in $(seq 60 30 510); do
    name=$(printf 'camera-%s-%03ds.png' "$side" "$mark")
    ffmpeg -nostdin -loglevel error -threads 3 -ss "$mark" -i "$game/$chapter" \
      -map 0:v:0 -frames:v 1 -vf scale=3840:2160:flags=bilinear \
      -pix_fmt rgb24 -threads 2 "$frames/$name"
  done
done
(cd "$frames" && sha256sum -c "$manifest")
```

Run the `roles-shipped` fixtures above on this directory. For each mode pass
`--frame-manifest "$manifest"` to the comparator along with `--native-fp32-defaults`.
Repeat with `--class-id 1` to apply the same gate to goalie boxes across all
32 frames.

## Low-memory hockey-roles profile

With the stock configuration, NVIDIA's automatic profile selects
`config_infer_yolov8m_hockey_roles_fp16.yaml` on a GPU with at most 8 GiB.
The ROCm CLI reads the configured inference YAML on both cards. Its memory
profile controls preview limits. With 8,144 MiB reported by HIP on the RX
9060 XT and 14,671 MiB on the 780M, the baseline yields roles FP32 on both.
A recorded RX 9060 XT Program run under the automatic profile retained that
FP32 file in its effective configuration.

Two independent TensorRT builds on the RTX 5090 used the low-memory settings
with DeepStream 9.2, TensorRT 10.16.1 and driver 610.57.04. The repeat
captured the submitted FP32 tensors. All 32 full-frame images and all 64
individual tiles matched on both AMD GPUs,
with the tile slots reversed. Both the stock AMD precision and the explicit
FP16 control missed the 99% box gate in both modes.

The first and repeat columns give pairs meeting both tolerances over all matched
pairs. The adjacent columns count missing/extra boxes and how many of those
fell outside the confidence band.

| Mode | AMD GPU | AMD precision | First build | Missing/extra, outside | Repeat build | Missing/extra, outside |
| --- | --- | --- | ---: | ---: | ---: | ---: |
| Full frame | Both | FP32 | 1,401/1,434 (97.70%) | 5/4, 3 | 1,398/1,435 (97.42%) | 4/3, 2 |
| Full frame | RX 9060 XT | FP16 | 1,403/1,432 (97.97%) | 7/0, 1 | 1,401/1,432 (97.84%) | 7/0, 0 |
| Full frame | 780M | FP16 | 1,417/1,436 (98.68%) | 3/5, 1 | 1,418/1,437 (98.68%) | 2/4, 0 |
| Two tiles | Both | FP32 | 1,406/1,434 (98.05%) | 2/1, 0 | 1,406/1,434 (98.05%) | 2/1, 0 |
| Two tiles | RX 9060 XT | FP16 | 1,410/1,427 (98.81%) | 9/1, 0 | 1,410/1,427 (98.81%) | 9/1, 0 |
| Two tiles | 780M | FP16 | 1,420/1,436 (98.89%) | 0/1, 0 | 1,420/1,436 (98.89%) | 0/1, 0 |

The first reference detected 1,432 people in each mode, with seven officials
full frame and four with tiles. Neither mode produced a goalie. Most outlying
matched pairs missed the geometry tolerance: against stock AMD full frame,
30 of 33 outliers missed IoU 0.95, seven missed the confidence tolerance and
four missed both. The three out-of-band unmatched full-frame boxes were
people at 64, 68 and 108 seconds. The tiled comparisons had no out-of-band
unmatched boxes in the first build.

Applying the same gate between the two RTX 5090 builds isolates variation in
the reference itself. Full frame, 1,432 of 1,438 matched boxes met the joint
tolerance. One box was missing, one was extra and one fell outside the
threshold band, so the full-frame comparison failed. With tiles, all 1,436
matched boxes met tolerance and neither build emitted an unmatched box. The
RX 9060 XT and 780M still missed the tiled gate against both reference builds.

| RTX 5090 engine | Full-frame SHA-256 | Two-tile SHA-256 |
| --- | --- | --- |
| First build | `d9495d41bf93980330c0ce5baf527b97395da7ff8ffe354bef7fd95fbc1026ff` | `b562ee3cc0267a136bac334e9356cd14dad206630bc5770e908337fec651d489` |
| Repeat build | `adf5f2a9180ecbbbbd40a5187edd0b723d56a13a0f81e10fda01c486c13d0e32` | `cf970a1d8db109c0c19a74495a9de1b4e838305b269ef2458d3030471243adca` |

A separate RTX 4090 full-frame build used the same low-memory detector
settings. Both default AMD runs had 1,401/1,435 matched pairs within tolerance.
The reference emitted three unmatched person boxes above the allowed band,
at 60, 68 and 108 seconds. Their confidences were 0.3943, 0.4148 and 0.3469.
The greatest overlap with any AMD box in the same frame was 0.46, 0.44
and 0.44 respectively, below the 0.5 required to form a pair.

The installed CLI on the 8 GiB RTX 3060 Ti selected low memory and the
FP16 roles YAML, then its preprocessing check stopped startup on DeepStream
9.2 and driver 580.196.11. The original fixture built and loaded
fresh engines in both modes on this host, then submitted zero-filled tensors. All 32 full-frame tensors and both
tiles of every frame had the digest of a zero-filled FP32 image. Loading
the packaged inference library's PTX directly returned
`CUDA_ERROR_UNSUPPORTED_PTX_VERSION` (222). In an isolated one-frame
diagnostic, recompiling the SDK's unmodified conversion kernel for
`sm_86` restored the expected input digest. The stock 3060 Ti results
cannot serve as a numerical reference. The reporting fixture now runs the
CLI’s preprocessing check before it builds a reference engine. [Reference host limits](reference-run.md#limits)

## December 2 comparison

TensorRT FP16 on an RTX 5090 and MIGraphX FP16 on an RX 9060 XT produced the
following results on the same 32 SHA-256-verified inputs. Each matched pair
must meet both the 0.95 IoU and 0.02 confidence limits to count as within
tolerance. The required proportion is 99%.

| Mode | NVIDIA boxes | Matched | Within tolerance | Missing / extra | Unmatched outside the threshold band |
| --- | ---: | ---: | ---: | ---: | ---: |
| Full frame | 1,582 | 1,574 | 1,540 (97.84%) | 8 / 2 | 1 |
| Two tiles | 1,566 | 1,557 | 1,500 (96.34%) | 9 / 2 | 1 |

Both modes missed the matched-box limit and produced unmatched boxes outside
the allowed confidence band. The comparison returned exit status 1 in both
cases. The shared pipeline's primary detector therefore remains a qualification
target. The production AMD path retains its existing preprocessing and geometry.

## December 3 comparison by stage

Two runs of the NVIDIA fixture with the same serialized TensorRT engines
produced identical metadata on all 32 frames. Replaying the captured input
bindings through those engines also reproduced every raw network output byte.
The SHA-256 of the full-frame engine was
`3f5fc38d9dc075e10ce0fb87928eec4436136086f3dad4383f565f7542b9ba56`
and the two-tile engine was
`0067a2b85e3a1f54a600c40ba8ed46dc3705322102f9bb0d395c7627c97631b3`.
Independently rebuilt NVIDIA engines matched all reference objects and kept
1,573/1,582 full-frame and 1,566/1,566 tiled boxes within tolerance.

- **Input.** Every full-frame AMD tensor already matched its NVIDIA counterpart
  byte for byte. After matching the two tile slots by source rectangle, only
  column 1,354 differed in the tiled inputs. The native GPU RGB transform leaves
  an incomplete pair of destination rows or columns unwritten, as verified
  with a prefilled destination. That edge was black in the native fixture.
  Filling it with the same black as the padding matched all 32 tiled tensors.
  Sampling and projection still use the nominal resize dimensions.
- **Inference.** With identical full-frame inputs, 14,230 output rows reached
  the configured 0.25 confidence cutoff on at least one backend. Before NMS,
  82 reached it only on TensorRT and 30 only on MIGraphX. With the
  frozen two-tile TensorRT engine and the AMD parser, changing only the
  input edge brought the result from 1,527/1,563 within tolerance (three
  missing, one extra) to 1,566/1,566 (none missing or extra).
- **Output.** Passing the frozen NVIDIA raw outputs through the AMD parser,
  NMS and projection reproduced all 1,582 full-frame boxes exactly. All
  1,566 tiled boxes matched with identical confidence and minimum IoU 0.9999925.

Ordinary MIGraphX FP16 runs with the corrected padding still missed the
99% matched-box limit on both AMD GPUs. Neither mode had empty-frame mismatches.

| AMD GPU | Mode | Within tolerance / matched | Missing / extra | Unmatched outside the threshold band |
| --- | --- | ---: | ---: | ---: |
| RX 9060 XT | Full frame | 1,535 / 1,572 (97.65%) | 10 / 2 | 3 |
| RX 9060 XT | Two tiles | 1,521 / 1,559 (97.56%) | 7 / 2 | 0 |
| Radeon 780M | Full frame | 1,545 / 1,577 (97.97%) | 5 / 3 | 2 |
| Radeon 780M | Two tiles | 1,540 / 1,564 (98.47%) | 2 / 2 | 0 |

## December 3 FP32 qualification

The explicit FP32 configuration passed the same 32-frame comparison using a
fresh RTX 5090 TensorRT engine for each batch size. The fixture requires
`NVIDIA_TF32_OVERRIDE=0` before process startup and records
`tensorrt-fp32-no-tf32` in the report. The comparator rejects an ordinary
TensorRT FP32 report as an explicit FP32 reference. On AMD the existing
FP32 configuration runs the pinned ONNX directly in MIGraphX.

| AMD GPU | Full frame within tolerance / matched | Two tiles within tolerance / matched | Missing / extra in either mode |
| --- | ---: | ---: | ---: |
| RX 9060 XT | 1,585 / 1,585 | 1,563 / 1,563 | 0 / 0 |
| Radeon 780M | 1,585 / 1,585 | 1,563 / 1,563 | 0 / 0 |

Both independent builds with TF32 disabled passed on both cards. The final
full-frame TensorRT engine SHA-256 was
`c7cf31f350b6ac4f32d3639d428d46ec79decacb89b064c07ab2df766e0bd744`.
The two-tile SHA-256 was
`4787d57664d1c7c922399f7d2bb524851998ebcb9773e8fbce3fd2e7c70f5bbc`.
An ordinary RTX 5090 FP32 engine built with its default TF32 setting gave
1,580/1,582 full-frame matches within tolerance on the 780M. One NVIDIA
detection at confidence 0.450025 was missing, outside the 0.25 ± 0.05 band.
The tiled control passed with 1,560/1,563 and zero missing or extra.
These results apply to the explicit FP32 detector on the pinned stills.
The CrowdHuman FP16 comparison and the AMD Program graph retain their separate
qualification gates.

### Engine latency and memory

The measurements use one warm engine per mode, device-resident bindings, two
warm-up submissions and 32 timed submissions from the pinned input corpus.
CUDA and HIP events bracket inference on the model stream. Memory is the
median decrease in free device memory from runtime initialization to the
synchronized inference, including model, binding and retained runtime allocations. On the 780M
the driver accounts for shared system memory. Image decoding, packing,
output readback, parsing and tracking are outside the measured interval.

| GPU | Precision | Full frame, ms / MiB | Two tiles, ms / MiB |
| --- | --- | ---: | ---: |
| RTX 5090 | FP16 | 1.7 / 280 | 11.5 / 262 |
| RTX 5090 | FP32, TF32 disabled | 19.7 / 542 | 41.8 / 440 |
| RX 9060 XT | FP16 | 11.4 / 633 | 21.8 / 722 |
| RX 9060 XT | FP32 | 152.7 / 844 | 327.7 / 1004 |
| Radeon 780M | FP16 | 76.3 / 615 | 136.6 / 643 |
| Radeon 780M | FP32 | 146.6 / 687 | 265.3 / 751 |

### FP16 precision controls

With the frozen TensorRT FP16 reference, disabling MIGraphX fast math on the
RX 9060 XT yielded 1,541/1,574 full-frame matches within tolerance. Promoting
convolution, bias and SiLU blocks to FP32 yielded 1,546/1,575. Both had two
unmatched boxes outside the confidence band. Using original FP32 weights
and FP32 compute against that FP16 reference gave 1,519/1,578 with three
outside the band. The mixed-precision experiments used offline graph copies.

The ROCm 6.4.1 FP16 conversion rounded learned FP32 weights toward zero.
Rounding the 83 convolutions' weights and biases to nearest-even before
FP16 compilation changed 12,917,210 of 25,840,323 converted values. With
this derived model the RX 9060 XT reached 1,542/1,575 full frame and
1,524/1,561 tiled. The 780M reached 1,545/1,577 and 1,537/1,565. Neither
device reached 99%. The derived file was used only for that control. Both
FP32 qualification runs used the original model.
