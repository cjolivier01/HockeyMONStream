#!/usr/bin/env python3
"""Compare two native configurators using disposable copies of a saved game."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile


# `common/StepTiming` prints one HSTREAM_TIMING record per timed step. Its `ms=` is wall time and differs between
# two launches of one binary on one input. Which steps a launch timed and with which detail does not, and no detail
# holds a time. Their order does not either where the steps run one after the other. Steps that run side by side
# print their records as each ends, in an order that differs from one launch to the next: a start that infers the
# roles of two cameras prints roles-model, roles-decode, sync-audio and source-format-ahead that way. The state
# fixture has to keep its saved roles, as the reference calibration does: its launches print none of those records.
# A fixture whose start infers cannot be compared in order.
TIMING = re.compile(rb"^(HSTREAM_TIMING scope=\S+ step=\S+) ms=[0-9.]+")


def protocol_records(contents):
    """The HSTREAM_ records of a launch's output, in order, as the comparison keeps them.

    Every byte of a record, but for a timing record's milliseconds.
    """
    records = [line for line in contents.splitlines(keepends=True) if line.startswith(b"HSTREAM_")]
    return [TIMING.sub(rb"\1", line) for line in records]


def keep_protocol(report, contents):
    """Writes the report's `protocol` from a launch's output and returns its records."""
    records = protocol_records(contents)
    (report / "protocol").write_bytes(b"".join(records))
    return records


def file_digest(path):
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


def snapshot(root):
    result = {}
    for path in sorted(root.rglob("*")):
        name = path.relative_to(root).as_posix()
        if path.is_symlink():
            result[name] = ["link", os.readlink(path)]
        elif path.is_dir():
            result[name] = ["directory"]
        elif path.is_file():
            result[name] = ["sha256", file_digest(path)]
        else:
            raise ValueError(f"Unexpected file type in capture: {path}")
    return result


def compared(report):
    """What two launches of one case have to agree on: the report but for the full log, kept for diagnosis."""
    return {key: value for key, value in snapshot(report).items() if key != "cli.log"}


def differences(reference, result):
    """The names of what two reports of one case do not agree on."""
    return sorted(key for key in reference.keys() | result.keys() if reference.get(key) != result.get(key))


def restore(source, destination):
    # Keep identical files in place. The calibration token records inode and time
    # for unchanged artifacts, which the native configurator then checks.
    if destination.is_symlink() or (destination.exists() and not destination.is_dir()):
        destination.unlink()
    destination.mkdir(exist_ok=True)
    subprocess.run(["rsync", "-a", "--checksum", "--delete", f"{source}/", f"{destination}/"], check=True)


def capture(work, report, executable, configs, state, chapters, profile, rejected):
    game = work / "games" / "guard"
    for path in game.iterdir():
        if path.name != "_hockeymon":
            if path.is_symlink() or not path.is_dir():
                path.unlink()
            else:
                shutil.rmtree(path)
    for chapter in chapters:
        (game / chapter.name).symlink_to(chapter.resolve(strict=True))
    restore(state, game / "_hockeymon")
    restore(configs, work / "configs")
    # The default parser path is staged under launch-<pid>. A real, absolute
    # custom-lib-path exercises the same model and parser at a repeatable input path.
    library = "libnvdsinfer_custom_impl_Yolo.so"
    parser = work / library
    for name in ("config_infer_yolov8_hockey.yaml", "config_infer_yolov8_hockey_fp16.yaml"):
        config = work / "configs" / name
        if config.is_symlink():
            raise ValueError(f"Expected a regular inference config at {config}")
        value = config.read_bytes()
        field = f"  custom-lib-path: {library}\n".encode()
        if value.count(field) != 1:
            raise ValueError(f"{config} does not name the reference parser")
        config.write_bytes(value.replace(field, f"  custom-lib-path: {parser}\n".encode()))
    for name in ("capture", "output", "engines", "runtime"):
        path = work / name
        if path.exists():
            shutil.rmtree(path)
        path.mkdir()
    report.mkdir(parents=True)
    arguments = [
        str(executable), "-g", game.name, "-c", str(work / "configs" / "ds_hockey_app_config.yaml"),
        "--enable-sources=URI-MULTIPLE", "--enable-sinks=ENCODE_PROGRAM_4K_FILE",
        "--start-time=60", "--options=telemetry.enabled=0", f"--options=runtime.gpu_memory_profile={profile}",
    ]
    converter = "invalid-guard-converter" if rejected else ("nvvideoconvert" if profile == "standard" else "dsxvideoconvert")
    overlay = work / "settings.yaml"
    overlay.write_text(f"runtime:\n  video_converter: {converter}\n")
    arguments.append("--settings-overlay=" + str(overlay))
    inherited = {key: value for key, value in os.environ.items() if not key.startswith(("HM_", "HSTREAM_"))}
    environment = dict(inherited, HM_GAME_DIR=str(game.parent), HM_CONFIG_ROOT=str(work / "configs"),
                       HSTREAM_USER_CONFIG_SNAPSHOT=str(work / "user.yaml"), HM_OUTPUT_WORK_DIR=str(work / "output"),
                       HSTREAM_RUNTIME_CACHE_DIR=str(work / "runtime"), HSTREAM_TENSORRT_CACHE_DIR=str(work / "engines"),
                       HSTREAM_UI_PARENT_PID=str(os.getpid()), HSTREAM_CONFIGURATOR_GUARD_OUTPUT=str(work / "capture"))
    log = report / "cli.log"
    with log.open("wb") as output:
        result = subprocess.run(arguments, cwd=work, env=environment, stdin=subprocess.DEVNULL,
                                stdout=output, stderr=subprocess.STDOUT, timeout=600)
    shutil.copytree(work / "capture", report / "configuration")
    status = (report / "configuration" / "stage-0.status").read_text().strip()
    resolved = report / "configuration" / "stage-0-0.yaml"
    if not resolved.is_file() or not resolved.stat().st_size:
        raise RuntimeError(f"No resolved stage configuration in {report}")
    (report / "exit").write_text(f"{result.returncode}\n")
    records = keep_protocol(report, log.read_bytes())
    if not any(line.startswith(b"HSTREAM_STARTUP stage=stitching ") for line in records):
        raise RuntimeError(f"Missing configuration startup protocol: {log}")
    inference_files = sorted((work / "engines").rglob("*.runtime.yaml"))
    for source in inference_files:
        if source.is_symlink() or not source.is_file():
            raise ValueError(f"Expected a regular generated inference config at {source}")
        copy = report / "inference" / source.relative_to(work / "engines")
        copy.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(source, copy)
    if rejected:
        expected_status = "INVALID_ARGUMENT: runtime.video_converter must be nvvideoconvert or dsxvideoconvert"
        if result.returncode <= 0 or status != expected_status:
            raise RuntimeError(f"Unexpected rejection: {status}; see {log}")
    else:
        fields = resolved.read_bytes().splitlines()
        expected = [f"  resolved_gpu_memory_profile: {profile}", f"    video-converter: {converter}"]
        if result.returncode or status != "OK" or not all(key.encode() in fields for key in expected):
            raise RuntimeError(f"Expected the {profile} launch to configure successfully: {status}; see {log}")
        tracker_files = list((game / "_hockeymon/hstream-runtime").glob("play_tracker_config-*.yaml"))
        if len(tracker_files) != 1 or len(inference_files) != 1:
            raise RuntimeError(f"Expected one generated tracker and inference configuration: {log}")
        shutil.copyfile(tracker_files[0], report / tracker_files[0].name)
    for name, tree in (("game", game), ("output", work / "output")):
        (report / (name + ".json")).write_text(json.dumps(snapshot(tree), indent=2) + "\n")
    return compared(report)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--base", required=True, type=Path)
    parser.add_argument("--base-config", required=True, type=Path)
    parser.add_argument("--candidate", type=Path)
    parser.add_argument("--candidate-config", type=Path)
    parser.add_argument("--state", required=True, type=Path, help="clean, private _hockeymon calibration fixture")
    parser.add_argument("--chapters", required=True, type=Path, nargs="+", help="read-only input camera chapters")
    parser.add_argument("--report", required=True, type=Path, help="new report directory")
    args = parser.parse_args()
    if bool(args.candidate) != bool(args.candidate_config):
        parser.error("--candidate and --candidate-config must be supplied together")
    if any(path.is_symlink() for path in args.state.rglob("*")):
        parser.error("the private state fixture must contain only ordinary files and directories")
    if list((args.state / "hstream-runtime").glob("play_tracker_config-*.yaml")):
        parser.error("the private state fixture already contains generated tracker configurations")
    args.report.mkdir(mode=0o700, parents=True, exist_ok=False)
    runs = [("base", args.base, args.base_config), ("base-repeat", args.base, args.base_config)]
    if args.candidate:
        runs.append(("candidate", args.candidate, args.candidate_config))
    with tempfile.TemporaryDirectory(prefix="hstream-configurator-") as temporary:
        work = Path(temporary).resolve()
        game = work / "games" / "guard"
        game.mkdir(parents=True)
        shutil.copyfile(Path(__file__).with_name("reference_run_user_config.yaml"), work / "user.yaml")
        # The engine identity includes the parser's whole ELF. Independent Bazel
        # builds may embed different paths even with identical executable code.
        library = "libnvdsinfer_custom_impl_Yolo.so"
        base = args.base.resolve(strict=True)
        runfiles = base.with_name(base.name + ".runfiles")
        parser_library = work / library
        shutil.copyfile(runfiles / "kstream/src/libs/nvdsinfer_custom_impl_Yolo" / library, parser_library)
        (args.report / "parser.sha256").write_text(file_digest(parser_library) + "  " + library + "\n")
        reference = {}
        for name, executable, configs in runs:
            for profile in ("standard", "low"):
                for rejected in (False, True):
                    case = profile + ("-rejected" if rejected else "-accepted")
                    report = args.report / name / case
                    result = capture(work, report, executable.resolve(strict=True), configs.resolve(strict=True),
                                     args.state.resolve(strict=True), args.chapters, profile, rejected)
                    if name == "base":
                        reference[case] = result
                    else:
                        differing = differences(reference[case], result)
                        if differing:
                            raise RuntimeError(f"{name} {case} differs in {', '.join(differing)}; see {report}")
                    print(f"{name} {case} passed", flush=True)


if __name__ == "__main__":
    main()
