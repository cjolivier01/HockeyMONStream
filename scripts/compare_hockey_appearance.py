#!/usr/bin/env python3
"""Compare appearance embeddings on hand-labeled McGill hockey tracklets."""

import argparse
import hashlib
import json
import os
import tempfile
from collections import Counter
from pathlib import Path
from xml.etree import ElementTree

# ONNX Runtime's package sends what a process runs to Microsoft unless this is set before it is imported
# (docs/user-storage.md).
os.environ["ORT_DISABLE_TELEMETRY"] = "1"

import numpy as np
from check_appearance_backend import migraphx_runner, tensorrt_runner
from PIL import Image
from prepare_player_models import digest

# Two different games from the dataset's test split. CVAT boxes are zero-indexed.
GAMES = {
    "PIT_VS_WAS_2016_001": ("PIT_VS_WAS_2016/PIT_WAS_2016_001.xml", 30),
    "CAR_VS_BOS_2019_001": ("CAR_VS_BOS_2019/CAR_BOS_2019_001.xml", 60),
}


def load_game(root, game, xml):
    annotations = root / "CVAT_Style_labels" / xml
    document = ElementTree.parse(annotations)
    size = tuple(int(document.findtext(f".//original_size/{axis}")) for axis in ("width", "height"))
    rows, crops = [], []
    for track in document.findall('track[@label="player"]'):
        visible = [box for box in track.findall("box") if box.get("outside") == "0"]
        clean = [box for box in visible if box.get("occluded") == "0"]
        if not clean:
            continue
        box = clean[len(clean) // 2]
        frame = int(box.get("frame"))
        image_path = root / "test" / game / "img1" / f"{frame + 1:06d}.jpg"
        keys = ["xtl", "ytl", "xbr", "ybr"]
        x, y, right, bottom = (float(box.get(key)) for key in keys)
        bounds = (
            max(0, int(np.floor(x))),
            max(0, int(np.floor(y))),
            min(size[0], int(np.ceil(right))),
            min(size[1], int(np.ceil(bottom))),
        )
        if bounds[2] <= bounds[0] or bounds[3] <= bounds[1]:
            continue
        with Image.open(image_path) as photo:
            if photo.size != size:
                raise ValueError(f"Annotation/image dimensions differ in {image_path}")
            crop = photo.convert("RGB").crop(bounds)
        team = box.findtext('attribute[@name="team"]')
        jersey = int(box.findtext('attribute[@name="id"]'))
        if not team:
            raise ValueError("Missing skater team")
        rows.append(
            {
                "track": int(track.get("id")),
                "team": team,
                "jersey": jersey,
                "frame": frame,
                "first": int(visible[0].get("frame")),
                "last": int(visible[-1].get("frame")),
                "box": bounds,
                "image_sha256": digest(image_path),
            }
        )
        crops.append(crop)
    return rows, crops, digest(annotations)


def input_chw(crop, chest, candidate):
    if chest:
        w, h = crop.size
        # Same ROI fractions as the deployed team-affiliation model.
        x, y = int(w * 0.32), int(h * 0.20)
        crop = crop.crop((x, y, max(x + 1, int(np.ceil(w * 0.68))), max(y + 1, int(np.ceil(h * 0.45)))))
    if candidate:
        w, h = crop.size
        scaled = (256, 256 * h // w) if w <= h else (256 * w // h, 256)
        crop = crop.resize(scaled, Image.Resampling.BICUBIC)
        x, y = ((edge - 224) // 2 for edge in scaled)
        pixels = np.asarray(crop.crop((x, y, x + 224, y + 224)), dtype=np.float32) / 255
        normalized = (pixels - np.array([0.485, 0.456, 0.406], np.float32)) / np.array(
            [0.229, 0.224, 0.225], np.float32
        )
    else:
        # The native sampler interpolates float pixels at half-pixel centers,
        # with edge clamping, no antialias filter and no uint8 rounding.
        import torch

        src = torch.from_numpy(np.array(crop, dtype=np.float32)).permute(2, 0, 1)
        pixels = (
            torch.nn.functional.interpolate(src[None], size=(256, 128), mode="bilinear", align_corners=False)[0]
            .permute(1, 2, 0)
            .numpy()
        )
        normalized = (pixels - np.array([123.675, 116.28, 103.53], np.float32)) * np.float32(0.01735207357279195)
    return normalized.transpose(2, 0, 1)


def embeddings(infer, crops, chest, candidate):
    features = []
    for start in range(0, len(crops), 8):
        inputs = np.stack([input_chw(c, chest, candidate) for c in crops[start : start + 8]])
        vectors = infer(inputs)
        norms = np.linalg.norm(vectors, axis=1, keepdims=True)
        if not np.isfinite(vectors).all() or not (norms > 0).all():
            raise ValueError("Invalid appearance embedding")
        features.extend(vectors / norms)
    return np.stack(features)


def score(rows, vectors, gap, reid):
    # One probe per tracklet. The whole gallery track must have ended at least
    # one second before this track started. No adjacent crops from one track.
    correct = total = 0
    for i, probe in enumerate(rows):
        gallery = [j for j, ref in enumerate(rows) if ref["last"] + gap <= probe["first"]]
        if reid:
            if probe["jersey"] < 0:
                continue
            gallery = [j for j in gallery if rows[j]["team"] == probe["team"] and rows[j]["jersey"] >= 0]
        field = "jersey" if reid else "team"
        labels = {rows[j][field] for j in gallery}
        if probe[field] not in labels or len(labels) < 2:
            continue
        nearest = gallery[int(np.argmax(vectors[gallery] @ vectors[i]))]
        correct += rows[nearest][field] == probe[field]
        total += 1
    return {"correct": correct, "eligible": total}


def cpu_runner(path):
    import onnxruntime as ort

    options = ort.SessionOptions()
    options.intra_op_num_threads = 4
    session = ort.InferenceSession(str(path), options, providers=["CPUExecutionProvider"])
    name = session.get_inputs()[0].name
    return lambda images: session.run(None, {name: images})[0]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--dataset", type=Path, required=True)
    parser.add_argument("--candidate", type=Path, required=True)
    parser.add_argument("--reference", type=Path, help="deployed NGC graph for a CPU comparison")
    parser.add_argument("--candidate-backend", choices=["cpu", "migraphx", "tensorrt"], default="cpu")
    parser.add_argument("--trtexec", default="trtexec")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as work:
        run(args, Path(work))


def run(args, work):
    results = {"candidate_backend": args.candidate_backend, "games": {}}
    expected = {
        "dinov2": "fa05e810ed7e6bf73719e38bcf62899c6b44c8eeab97dd6a75e754de27c07e1c",
        "reidentificationnet": "0e21d09278508ec835955f422a9fdd3cd59b2a6ecdef98d705f388f33cebac2b",
    }
    for key, path in (("dinov2", args.candidate), ("reidentificationnet", args.reference)):
        if path is not None:
            graph_digest = digest(path)
            if graph_digest != expected[key]:
                raise ValueError(f"{key} graph has unexpected SHA-256 {graph_digest}")
            results[key + "_sha256"] = graph_digest
    if args.candidate_backend == "migraphx":
        candidate = migraphx_runner(args.candidate)
    elif args.candidate_backend == "tensorrt":
        candidate = tensorrt_runner(args.candidate, work, args.trtexec)
    else:
        candidate = cpu_runner(args.candidate)
    sessions = {"dinov2": candidate}
    if args.reference:
        import torch

        torch.set_num_threads(4)
        sessions["reidentificationnet"] = cpu_runner(args.reference)
    for game, (xml, fps) in GAMES.items():
        rows, crops, xml_digest = load_game(args.dataset, game, xml)
        manifest = json.dumps(rows, sort_keys=True, separators=(",", ":")).encode()
        record = {
            "tracklets": len(rows),
            "teams": dict(Counter(row["team"] for row in rows)),
            "annotations_sha256": xml_digest,
            "fixtures_sha256": hashlib.sha256(manifest).hexdigest(),
        }
        for name, session in sessions.items():
            record[name] = {
                metric: score(rows, embeddings(session, crops, chest, name == "dinov2"), fps, not chest)
                for metric, chest in (("same_team_player_retrieval", False), ("team_retrieval", True))
            }
        results["games"][game] = record
    print(json.dumps(results, indent=2))


if __name__ == "__main__":
    main()
