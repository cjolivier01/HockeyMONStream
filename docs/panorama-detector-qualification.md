# Primary detector comparison on pinned hockey frames

The AMD `hminfer` element accepts a single packed RGBA or RGB10A2 panorama
on the detector's HIP device. It runs MIGraphX and attaches SDK object records
and the pre-tracker snapshot to the frame. In full-frame mode the configured
interval counts from startup and resets on flush-stop. Skipped frames carry an
empty snapshot. The existing ROCm Program CLI still uses its own detector.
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

Use `configs/config_infer_yolov8_hockey_fp16.yaml` on both hosts. It pins
the 1984×736 YOLOv8 ONNX and class labels, requests FP16 and sets the
confidence threshold to 0.25. On NVIDIA, build
`//src/apps/apps-common:tiled_inference_fixture` and
`//src/libs/nvdsinfer_custom_impl_Yolo:nvdsinfer_custom_impl_Yolo`.
Set `parser_so` to the built parser's absolute path. On the NVIDIA host,
create a fresh directory for each mode and write a private DeepStream YAML
with a copy of the ONNX beside it. DeepStream serializes the rebuilt engine
alongside the ONNX. The fixture requires that output path to be vacant. Expose the DeepStream
plugins and libraries as for the NVIDIA CLI.

```sh
# Set mode to 0 for full frame or 1 for two tiles. Use that value on both hosts.
run_dir=$(mktemp -d)
native_yaml="$run_dir/infer.yaml"
native_report="$run_dir/native.tsv"
python3 - "$native_yaml" "$parser_so" "$mode" <<'PYCONFIG'
import hashlib, os, shutil, sys
from pathlib import Path
import yaml

path, parser, mode = Path(sys.argv[1]), Path(sys.argv[2]), int(sys.argv[3])
config = yaml.safe_load(Path("configs/config_infer_yolov8_hockey_fp16.yaml").read_text())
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
prop["batch-size"] = 2 if mode else 1
prop["model-engine-file"] = f"{prop['onnx-file']}_b{prop['batch-size']}_gpu{prop['gpu-id']}_fp16.engine"
path.write_text(yaml.safe_dump({"property": prop, "class-attrs-all": config["class-attrs-all"]}))
PYCONFIG
"$native_bin/tiled_inference_fixture" "$native_yaml" "$frames" "$mode" \
  0.2 0.5 1 "$native_report"
```

On AMD, build `//src/gst-plugins/gst-hminfer:panorama_infer_fixture` with
`--config=opt --config=rocm` and use the same MIGraphX runtime as the CLI.
Copy the native TSV to the comparing host and run the same mode. Each
fixture sorts the corpus by filename, hashes the bytes it decodes, and
uploads each still to the GPU once.

```sh
"$amd_bin/panorama_infer_fixture" configs/config_infer_yolov8_hockey_fp16.yaml \
  "$frames" "$amd_report" "$mode" 0.2 0.5 1073741824
python3 scripts/compare_panorama_detections.py "$native_report" "$amd_report" \
  configs/config_infer_yolov8_hockey_fp16.yaml --mode "$mode"
```

The comparator checks the actual model and label SHA-256 against the pins
in the inference YAML, then checks the backend, FP16 selection, inference
interval, parser confidence, NMS threshold and top-k. It requires the
selected full-frame or two-tile mode on both sides. The two-tile reference
uses 0.2 overlap and 0.5 merge IoU. Both reports must account for every
pinned frame digest and object. The comparator exits unsuccessfully when
the [detector acceptance limits](gpu-backend-parity-design.md#equivalence-and-validation)
are missed. Confidence and geometry come directly from SDK metadata before tracking.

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
- **Inference.** With the same full-frame input tensors, 112 output rows across
  the 32 frames fell on different sides of the parser's 0.2 confidence cutoff
  between TensorRT and MIGraphX, before either backend ran NMS. With the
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
