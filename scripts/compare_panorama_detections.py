#!/usr/bin/env python3
"""Compare nvinfer and hminfer object metadata on the 32 pinned hockey frames."""

import argparse
import json
import math
import re
from pathlib import Path


from compare_detection_accuracy import Detection, match_frame


def read_report(path, frames):
    rows = {}
    expected_counts = {}
    for line in path.read_text().splitlines():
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


def compare(reference, candidate, threshold):
    if not math.isfinite(threshold) or not 0 <= threshold <= 1 or reference.keys() != candidate.keys():
        raise ValueError("Need a valid detector threshold and the same frames")
    summary = dict(frames=len(reference), reference_boxes=0, matched=0, within_tolerance=0,
                   missing=0, extra=0, outside_threshold_band=0, empty_frame_mismatches=0)
    for index, ref in reference.items():
        cand = candidate[index]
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
    parser.add_argument("nvidia_reports", type=Path, help="one TSV per image, named with its PNG stem")
    parser.add_argument("amd_report", type=Path, help="panorama_infer_fixture TSV in sorted PNG order")
    parser.add_argument("inference_yaml", type=Path)
    args = parser.parse_args()
    config = yaml.safe_load(args.inference_yaml.read_text())
    if config["property"]["network-mode"] != 2 or config["property"]["interval"] != 0:
        parser.error("this reference requires FP16 primary detection on every frame")
    manifest = Path(__file__).with_name("reference_detector_frames.sha256")
    entries = [line.split("  ") for line in manifest.read_text().splitlines()]
    names = [name for digest, name in entries]
    if len(names) != 32 or names != sorted(set(names)) or any(not re.fullmatch(r"[a-f0-9]{64}", digest)
                                                              for digest, _ in entries):
        raise ValueError("Expected 32 unique sorted pinned images with SHA-256 digests")
    reference = {i: read_report(args.nvidia_reports / (Path(name).stem + ".tsv"), {0: digest})[0]
                 for i, (digest, name) in enumerate(entries)}
    candidate = read_report(args.amd_report, {i: digest for i, (digest, _) in enumerate(entries)})
    summary = compare(reference, candidate, float(config["class-attrs-all"]["pre-cluster-threshold"]))
    print(json.dumps(summary, indent=2))
    return 0 if summary["passed"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
