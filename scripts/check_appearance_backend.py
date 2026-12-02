#!/usr/bin/env python3
"""Repeat the FP32 DINOv2-S/14 GPU numerical checks on a target-local runtime."""

import argparse
import json
import subprocess
import sys
import tempfile
from pathlib import Path

import numpy as np
from prepare_player_models import digest, publication


def migraphx_runner(graph):
    import migraphx

    programs = {}

    def infer(images):
        batch = images.shape[0]
        if batch not in programs:
            program = migraphx.parse_onnx(str(graph), map_input_dims={"images": list(images.shape)})
            program.compile(migraphx.get_target("gpu"), offload_copy=True, fast_math=False)
            programs[batch] = program
        (out,) = programs[batch].run({"images": migraphx.argument(np.ascontiguousarray(images))})
        return np.array(out, copy=True)

    return infer


def tensorrt_runner(graph, work, trtexec):
    plan = str(work / "model.plan")
    subprocess.run(
        [
            trtexec,
            f"--onnx={graph}",
            "--minShapes=images:1x3x224x224",
            "--optShapes=images:4x3x224x224",
            "--maxShapes=images:8x3x224x224",
            "--noTF32",
            "--skipInference",
            f"--saveEngine={plan}",
        ],
        stdout=sys.stderr,
        check=True,
    )

    def infer(images):
        raw, out = work / "images.bin", work / "output.json"
        images.tofile(raw)
        out.unlink(missing_ok=True)
        subprocess.run(
            [
                trtexec,
                f"--loadEngine={plan}",
                f"--shapes=images:{len(images)}x3x224x224",
                f"--loadInputs=images:{raw}",
                f"--exportOutput={out}",
                "--warmUp=0",
                "--iterations=1",
                "--duration=0",
            ],
            stdout=sys.stderr,
            check=True,
        )
        (binding,) = json.loads(out.read_text())
        if binding["name"] != "embedding" or binding["dimensions"] != f"{len(images)}x384":
            raise ValueError("TensorRT returned an unexpected binding")
        return np.asarray(binding["values"], dtype=np.float32).reshape(len(images), 384)

    return infer


def compare(actual, reference):
    if actual.shape != reference.shape or not np.isfinite(actual).all() or not np.isfinite(reference).all():
        raise ValueError("Invalid appearance vectors")
    np.testing.assert_allclose(actual, reference, atol=2e-5, rtol=1e-4)
    a, b = actual.astype(np.float64), reference.astype(np.float64)
    norms = np.linalg.norm(a, axis=1)
    np.testing.assert_allclose(norms, 1, atol=2e-5)
    cosines = (a * b).sum(axis=1) / (norms * np.linalg.norm(b, axis=1))
    return {"max_absolute_error": float(np.abs(a - b).max()), "min_cosine": float(cosines.min())}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--backend", choices=["migraphx", "tensorrt"], required=True)
    parser.add_argument("--bundle", type=Path, required=True, help="verified exporter output")
    parser.add_argument("--output", type=Path, required=True, help="a new directory for results")
    parser.add_argument("--trtexec", default="trtexec")
    parser.add_argument("--compare-with", type=Path, help="result directory copied from the other backend")
    args = parser.parse_args()
    hashes = {
        "embedding.onnx": "fa05e810ed7e6bf73719e38bcf62899c6b44c8eeab97dd6a75e754de27c07e1c",
        "images.npy": "2f49eb5f3337fb17d2766a38af8af7dcbb9ac2ea7c64478e618f1a93aa60267d",
        "embedding.npy": "cef683a96826c11d27b1b8f99dbb02d50cb6b2bf94901d69728b4c33e5b2b0a9",
    }
    for name, expected in hashes.items():
        if digest(args.bundle / name) != expected:
            parser.error(f"Unrecognized qualification artifact {name}")

    images = np.load(args.bundle / "images.npy")
    reference = np.load(args.bundle / "embedding.npy")
    other = None
    if args.compare_with:
        other = json.loads((args.compare_with / "result.json").read_text())
        if other["backend"] == args.backend or other["source_sha256"] != hashes:
            parser.error("Comparison needs results for the other backend on the same inputs")
    with publication(args.output) as stage, tempfile.TemporaryDirectory() as scratch:
        work, graph = Path(scratch), args.bundle / "embedding.onnx"
        infer = migraphx_runner(graph) if args.backend == "migraphx" else tensorrt_runner(graph, work, args.trtexec)
        cases = {}
        for batch, active in [(n, n) for n in range(1, 9)] + [(8, n) for n in (3, 5, 7)]:
            padded = batch != active
            source = images[:batch]
            expected = reference[:active]
            if padded:
                source = np.zeros_like(source)
                source[:active] = images[-active:]
                expected = reference[-active:]
            result = infer(source)
            if result.shape != (batch, 384) or not np.isfinite(result).all():
                raise ValueError(f"Invalid full output for physical batch {batch}")
            actual = result[:active]
            key = f"{batch}-{active}"
            artifact = f"{key}.npy"
            cases[key] = {"upstream": compare(actual, expected)}
            np.save(stage / artifact, actual)
            cases[key]["output_sha256"] = digest(stage / artifact)
            if other is not None:
                peer = args.compare_with / artifact
                if digest(peer) != other["cases"][key]["output_sha256"]:
                    raise ValueError(f"Comparison output changed for {key}")
                cases[key]["cross_backend"] = compare(actual, np.load(peer))
        report = {"backend": args.backend, "source_sha256": hashes, "cases": cases}
        (stage / "result.json").write_text(json.dumps(report, indent=2) + "\n")
        print(json.dumps(report, indent=2))


if __name__ == "__main__":
    main()
