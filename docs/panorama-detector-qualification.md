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
Make a private DeepStream YAML from the `property` and `class-attrs-all`
maps. Resolve `onnx-file`, `labelfile-path` and `custom-lib-path` to absolute
paths, verify the model and label digests in the original YAML, and use a
fresh local `model-engine-file` for each batch size. Set `batch-size` to one
for full-frame mode and two for tiled mode. Expose the installed DeepStream
plugins and libraries as for the NVIDIA CLI.

On AMD, build `//src/gst-plugins/gst-hminfer:panorama_infer_fixture` with
`--config=opt --config=rocm` and use the same MIGraphX runtime as the CLI.
Each driver hashes the encoded bytes it passes to OpenCV. It uploads each
decoded still to the device and writes only the resulting object metadata to
the comparison report. Use separate reports for `mode=0` and `mode=1`.
The two-tile case uses 0.2 overlap and 0.5 merge IoU.

```sh
# NVIDIA, with the batch-specific native_yaml and an empty reports directory.
for frame in "$frames"/*.png; do
  name=$(basename "$frame" .png)
  "$native_bin/tiled_inference_fixture" "$native_yaml" "$frame" "$mode" \
    0.2 0.5 1 "$reports/$name.tsv" || exit 1
done

# AMD, then compare with the reports copied from NVIDIA.
"$amd_bin/panorama_infer_fixture" configs/config_infer_yolov8_hockey_fp16.yaml \
  "$frames" "$amd_report" "$mode" 0.2 0.5 1073741824
python3 scripts/compare_panorama_detections.py "$reports" "$amd_report" \
  configs/config_infer_yolov8_hockey_fp16.yaml
```

The comparator requires each report to name the SHA-256 of its pinned input
and account for every frame and object. It returns a failing exit status
when the [detector acceptance limits](gpu-backend-parity-design.md#equivalence-and-validation)
are missed. Confidence and geometry come directly from SDK metadata before tracking.

## December 2 comparison

TensorRT FP16 on an RTX 5090 and MIGraphX FP16 on an RX 9060 XT produced the
following results on the same 32 SHA-256-verified inputs. Each matched pair
must meet both the 0.95 IoU and 0.02 confidence limits to count as within
tolerance. The required proportion is 99%.

| Mode | NVIDIA boxes | Matched | Within tolerance | Missing / extra | Unmatched outside the threshold band |
| --- | ---: | ---: | ---: | ---: | ---: |
| Full frame | 1,578 | 1,574 | 1,537 (97.65%) | 4 / 2 | 2 |
| Two tiles | 1,566 | 1,557 | 1,504 (96.60%) | 9 / 3 | 2 |

Both modes missed the matched-box limit and produced unmatched boxes outside
the allowed confidence band. The comparison returned exit status 1 in both
cases. The shared pipeline's primary detector therefore remains a qualification
target. The production AMD path retains its existing preprocessing and geometry.
