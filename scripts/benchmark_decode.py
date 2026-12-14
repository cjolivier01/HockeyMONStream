#!/usr/bin/env python3
"""Run the native hardware decode benchmark on the recording's selected cameras."""

import argparse
import os
from pathlib import Path
import platform
import subprocess
import sys

import benchmark_stitching as bench


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--game-id", required=True)
    parser.add_argument("--frames", type=int, help="maximum decoded frames per camera (default: complete playlists)")
    parser.add_argument("--build", action="store_true")
    parser.add_argument("--runner", type=Path, help="run.sh beside an existing build's bazel-bin")
    parser.add_argument("--bazel", default=os.environ.get("BAZEL", "bazelisk"))
    cache = Path(os.environ.get("XDG_CACHE_HOME", Path.home() / ".cache"))
    parser.add_argument("--build-root", type=Path, default=cache / "hstream-stitching-benchmark" / platform.node())
    args = parser.parse_args()
    if args.frames is not None and args.frames < 1:
        parser.error("--frames must be positive")
    if args.build and args.runner:
        parser.error("Use either --build or --runner")
    args.gpu_type = bench.gpu_type(os.environ.get("GPU_TYPE"))
    with bench.cancellation_handlers():
        runner = bench.build_runtime(args) if args.build else args.runner or bench.REPO / "run.sh"
        binary = runner.resolve().parent / "bazel-bin/src/apps/hstream-cli/hstream-cli"
        bench.check_backend(binary, args.gpu_type)
        bench.check_cancelled()
    print(f"Benchmarking {args.gpu_type} hardware decode", flush=True)
    command = [str(binary), "--benchmark-decode", args.game_id]
    if args.frames is not None:
        command.append(f"--frames={args.frames}")
    os.execv(binary, command)


if __name__ == "__main__":
    try:
        main()
    except bench.Cancelled as error:
        raise SystemExit(128 + error.number) from None
    except (ValueError, OSError, subprocess.SubprocessError) as error:
        sys.exit(str(error))
