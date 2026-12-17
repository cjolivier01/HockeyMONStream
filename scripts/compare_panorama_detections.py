#!/usr/bin/env python3
"""Compare nvinfer and hminfer object metadata on the 32 pinned hockey frames."""

import argparse
import json
import math
import re
import struct
from dataclasses import dataclass
from pathlib import Path


from compare_detection_accuracy import Detection, match_frame


@dataclass(frozen=True)
class DetectorRun:
    backend: str
    model: str
    labels: str
    precision: int
    interval: int
    confidence: float
    nms_iou: float
    topk: int
    mode: int
    overlap: float | None
    merge_iou: float | None


def expected_run(config, mode, backend, native_fp32_defaults=False, low_memory_reference=False):
    def digest(prop):
        pins = [entry["sha256"] for entry in config["pretrained-assets"] if entry.get("property") == prop]
        if len(pins) != 1 or not re.fullmatch(r"[a-f0-9]{64}", pins[0]):
            raise ValueError(f"Need exactly one SHA-256 pin for {prop}")
        return pins[0]

    def f32(value):
        return struct.unpack("f", struct.pack("f", value))[0]

    prop, attrs = config["property"], config["class-attrs-all"]
    precision = prop["network-mode"]
    if precision not in (0, 2) or prop["interval"] != 0 or mode not in (0, 1):
        raise ValueError("Reference requires FP32 or FP16 primary detection on every frame and an explicit tile mode")
    if low_memory_reference:
        if native_fp32_defaults or backend != "tensorrt":
            raise ValueError("Low-memory reference requires the NVIDIA low-memory profile")
        # The NVIDIA CLI selects FP16 at low memory. AMD keeps the inference YAML's precision.
        precision = 2
        backend = f"tensorrt-low-fp16-b{2 if mode else 1}-ws64"
    elif native_fp32_defaults:
        if backend != "tensorrt" or prop["network-mode"] != 0 or prop["batch-size"] < 1:
            raise ValueError("Native FP32 defaults require TensorRT FP32 and a configured inference batch size")
        backend = f"tensorrt-fp32-default-b{prop['batch-size']}"
    elif backend == "tensorrt" and prop["network-mode"] == 0:
        backend = "tensorrt-fp32-no-tf32"
    return DetectorRun(backend, digest("onnx-file"), digest("labelfile-path"), precision, prop["interval"],
                       f32(attrs["pre-cluster-threshold"]), f32(attrs["nms-iou-threshold"]), attrs["topk"], mode,
                       0.2 if mode else None, 0.5 if mode else None)


def read_report(path, frames, expected):
    rows = {}
    expected_counts = {}
    lines = iter(path.read_text().splitlines())
    header = next(lines, "").split("\t")
    if len(header) != 12 or header[0] != "run-v1":
        raise ValueError(f"{path}: missing detector run provenance")
    run = DetectorRun(*header[1:4], int(header[4]), int(header[5]), float(header[6]), float(header[7]),
                      int(header[8]), int(header[9]), *(None if x == "-" else float(x) for x in header[10:]))
    if run != expected:
        raise ValueError(f"{path}: expected {expected}, observed {run}")
    for line in lines:
        fields = line.split("\t")
        if len(fields) == 4 and fields[0] == "frame":
            frame, count = map(int, fields[1:3])
            if frame in rows or frame not in frames or count < 0 or fields[3] != frames[frame]:
                raise ValueError(f"{path}: invalid frame, digest or duplicate index {frame}")
            expected_counts[frame] = count
            rows[frame] = []
        elif len(fields) == 8 and fields[0] == "box":
            frame, label = map(int, fields[1:3])
            score, left, top, right, bottom = map(float, fields[3:])
            if frame not in rows or label < 0 or not all(math.isfinite(x) for x in (score, left, top, right, bottom)):
                raise ValueError(f"{path}: invalid detection")
            if right <= left or bottom <= top or not 0 <= score <= 1:
                raise ValueError(f"{path}: invalid box or score")
            rows[frame].append(Detection(str(label), left, top, right, bottom, score))
        else:
            raise ValueError(f"{path}: unexpected detector record")
    if set(rows) != set(frames) or any(len(rows[i]) != n for i, n in expected_counts.items()):
        raise ValueError(f"{path}: missing frame or wrong object count")
    return rows


def compare(reference, candidate, threshold, class_id=None):
    if not math.isfinite(threshold) or not 0 <= threshold <= 1 or reference.keys() != candidate.keys():
        raise ValueError("Need a valid detector threshold and the same frames")
    summary = dict(frames=len(reference), reference_boxes=0, matched=0, within_tolerance=0,
                   missing=0, extra=0, outside_threshold_band=0, empty_frame_mismatches=0)
    if class_id is not None:
        summary["class_id"] = class_id
        label = str(class_id)
    for index, ref in reference.items():
        cand = candidate[index]
        if class_id is not None:
            ref = [box for box in ref if box.label == label]
            cand = [box for box in cand if box.label == label]
        matched, missing, extra = match_frame(ref, cand, 0.5)
        summary["reference_boxes"] += len(ref)
        summary["matched"] += len(matched)
        summary["within_tolerance"] += sum(iou >= 0.95 and abs(a.confidence - b.confidence) <= 0.02
                                           for a, b, iou in matched)
        summary["missing"] += len(missing)
        summary["extra"] += len(extra)
        summary["outside_threshold_band"] += sum(abs(d.confidence - threshold) > 0.05 for d in missing + extra)
        summary["empty_frame_mismatches"] += int(not ref and bool(cand))
    summary["passed"] = (summary["matched"] > 0 and summary["within_tolerance"] * 100 >= 99 * summary["matched"]
                         and 100 * (summary["missing"] + summary["extra"]) <= summary["reference_boxes"]
                         and summary["outside_threshold_band"] == 0 and summary["empty_frame_mismatches"] == 0)
    return summary


def main():
    import yaml

    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("nvidia_report", type=Path, help="tiled_inference_fixture TSV in sorted PNG order")
    parser.add_argument("amd_report", type=Path, help="panorama_infer_fixture TSV in sorted PNG order")
    parser.add_argument("inference_yaml", type=Path)
    parser.add_argument("--frame-manifest", type=Path,
                        default=Path(__file__).with_name("reference_detector_frames.sha256"),
                        help="pinned SHA-256 manifest for the 32 sorted PNG inputs")
    parser.add_argument("--class-id", type=int, help="score only this detector class after validating both reports")
    parser.add_argument("--mode", type=int, choices=(0, 1), required=True,
                        help="expected qualification mode (0 = full frame, 1 = two tiles at 0.2 overlap and 0.5 merge IoU)")
    native_profile = parser.add_mutually_exclusive_group()
    native_profile.add_argument("--native-fp32-defaults", action="store_true",
                                help="require native TensorRT FP32 math settings and the batch size from the inference YAML")
    native_profile.add_argument("--low-memory-reference", action="store_true",
                                help="require the FP16 NVIDIA low-memory profile; inference_yaml selects AMD precision")
    args = parser.parse_args()
    config = yaml.safe_load(args.inference_yaml.read_text())
    entries = [line.split("  ") for line in args.frame_manifest.read_text().splitlines()]
    names = [name for digest, name in entries]
    if len(names) != 32 or names != sorted(set(names)) or any(not re.fullmatch(r"[a-f0-9]{64}", digest)
                                                              for digest, _ in entries):
        raise ValueError("Expected 32 unique sorted pinned images with SHA-256 digests")
    frames = {i: digest for i, (digest, _) in enumerate(entries)}
    native = expected_run(config, args.mode, "tensorrt", args.native_fp32_defaults, args.low_memory_reference)
    reference = read_report(args.nvidia_report, frames, native)
    if not any(reference.values()):
        raise ValueError(f"{args.nvidia_report}: empty NVIDIA reference on the pinned hockey corpus; "
                         "verify that DeepStream submitted the frame pixels to inference")
    candidate = read_report(args.amd_report, frames, expected_run(config, args.mode, "migraphx"))
    summary = compare(reference, candidate, native.confidence, args.class_id)
    print(json.dumps(summary, indent=2))
    return 0 if summary["passed"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
