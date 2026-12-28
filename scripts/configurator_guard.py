#!/usr/bin/env python3
"""Compare two native configurators using disposable copies of a saved game.

The capture programs are //src/apps/hstream-cli:configurator_guard, NVIDIA's application, and
configurator_guard_one, the one application built for AMD. A program says which it is when it is asked
`--benchmark-backend`, and the base and the candidate have to be of one backend. What differs for AMD: no
detector's parser is copied or pinned, because its inference files name none that a launch stages; no
runtime inference file is generated or expected; and the status an accepted launch ends with is the one
`--accepted-status` gives, while the AMD application refuses a launch that runs a model.
scripts/configurator_documents.py compares an NVIDIA report with an AMD one.
"""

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

# The launches of one report run in one temporary directory of this prefix.
WORK_PREFIX = "hstream-configurator-"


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


# The canonical status codes, by the names a status is printed with: a launch that ends with a status that is
# not OK exits with the code's number.
STATUS_CODES = {
    name: number
    for number, name in enumerate(
        ("OK", "CANCELLED", "UNKNOWN", "INVALID_ARGUMENT", "DEADLINE_EXCEEDED", "NOT_FOUND", "ALREADY_EXISTS",
         "PERMISSION_DENIED", "RESOURCE_EXHAUSTED", "FAILED_PRECONDITION", "ABORTED", "OUT_OF_RANGE",
         "UNIMPLEMENTED", "INTERNAL", "UNAVAILABLE", "DATA_LOSS", "UNAUTHENTICATED"))
}


def status_exit(status):
    """The exit status of a launch that ends with `status`, the text of a status as it is printed."""
    name = status.split(":", 1)[0]
    if name not in STATUS_CODES or (name == "OK") != (status == "OK"):
        raise ValueError(f"Not a status: {status!r}")
    return STATUS_CODES[name]


def backend_of(executable):
    """Which backend a capture program is built for: the word it answers `--benchmark-backend` with."""
    answer = subprocess.run([str(executable), "--benchmark-backend"], stdin=subprocess.DEVNULL,
                            capture_output=True, text=True, timeout=60)
    word = answer.stdout.strip()
    if answer.returncode or word not in ("nvidia", "amd"):
        raise RuntimeError(f"{executable} does not say which backend it is built for: {answer.stdout!r}")
    return word


# The launches of one profile. An accepted launch plays Program into an archive and a rejected one is the
# same with a converter no backend has. A stitching launch plays the stitched panorama alone, which runs no
# model: it is asked for with --stitching-only.
KINDS = ("accepted", "rejected", "stitching")


def launch_arguments(executable, game, application, profile, kind):
    sinks = ["--enable-sinks=FAKE", "--stitching-calibration-only"] if kind == "stitching" else [
        "--enable-sinks=ENCODE_PROGRAM_4K_FILE"]
    return [
        str(executable), "-g", game, "-c", str(application), "--enable-sources=URI-MULTIPLE", *sinks,
        "--start-time=60", "--options=telemetry.enabled=0", f"--options=runtime.gpu_memory_profile={profile}",
    ]


def capture(work, report, executable, configs, state, chapters, profile, kind, backend="nvidia",
            accepted_status="OK"):
    rejected = kind == "rejected"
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
    # An AMD launch stages no parser: its inference files are read as they are.
    pinned = ("config_infer_yolov8_hockey.yaml", "config_infer_yolov8_hockey_fp16.yaml") if backend == "nvidia" else ()
    for name in pinned:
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
    arguments = launch_arguments(executable, game.name, work / "configs" / "ds_hockey_app_config.yaml", profile, kind)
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
        # A launch that plays Program ends with the status the caller says an accepted launch has: OK, but
        # for a backend that does not prepare its models yet. A stitching launch runs none and ends with OK.
        expected_status = "OK" if kind == "stitching" else accepted_status
        fields = resolved.read_bytes().splitlines()
        expected = [f"  resolved_gpu_memory_profile: {profile}", f"    video-converter: {converter}"]
        if (result.returncode != status_exit(expected_status) or status != expected_status or
                not all(key.encode() in fields for key in expected)):
            raise RuntimeError(f"Expected the {profile} launch to configure with {expected_status}: {status}; see {log}")
        tracker_files = sorted((game / "_hockeymon/hstream-runtime").glob("play_tracker_config-*.yaml"))
        # NVIDIA's model preparation writes one runtime inference file for the detector of a launch that
        # plays Program. A stitching launch has no detector, and AMD's preparation writes no such file.
        inference_expected = 1 if backend == "nvidia" and kind == "accepted" else 0
        if (kind == "accepted" and len(tracker_files) != 1) or len(inference_files) != inference_expected:
            raise RuntimeError(f"Expected one generated tracker configuration and {inference_expected} generated "
                               f"inference configurations: {log}")
        for tracker_file in tracker_files:
            shutil.copyfile(tracker_file, report / tracker_file.name)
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
    parser.add_argument("--accepted-status", default="OK",
                        help="the status an accepted launch ends with: OK, or the refusal of a backend that does "
                             "not prepare a launch's models yet")
    parser.add_argument("--stitching-only", action="store_true",
                        help="also capture, in each profile, a launch that plays the stitched panorama alone")
    args = parser.parse_args()
    if bool(args.candidate) != bool(args.candidate_config):
        parser.error("--candidate and --candidate-config must be supplied together")
    try:
        status_exit(args.accepted_status)
    except ValueError as error:
        parser.error(f"--accepted-status: {error}")
    if any(path.is_symlink() for path in args.state.rglob("*")):
        parser.error("the private state fixture must contain only ordinary files and directories")
    if list((args.state / "hstream-runtime").glob("play_tracker_config-*.yaml")):
        parser.error("the private state fixture already contains generated tracker configurations")
    args.report.mkdir(mode=0o700, parents=True, exist_ok=False)
    runs = [("base", args.base, args.base_config), ("base-repeat", args.base, args.base_config)]
    if args.candidate:
        runs.append(("candidate", args.candidate, args.candidate_config))
    backends = {backend_of(executable.resolve(strict=True)) for _, executable, _ in runs}
    if len(backends) != 1:
        parser.error("the base and the candidate are built for two backends")
    backend = backends.pop()
    kinds = KINDS if args.stitching_only else KINDS[:2]
    with tempfile.TemporaryDirectory(prefix=WORK_PREFIX) as temporary:
        work = Path(temporary).resolve()
        game = work / "games" / "guard"
        game.mkdir(parents=True)
        shutil.copyfile(Path(__file__).with_name("reference_run_user_config.yaml"), work / "user.yaml")
        # What a reader of two reports needs of this one: the backend, and the directory its launches ran
        # in, which their documents and records name.
        (args.report / "backend").write_text(backend + "\n")
        (args.report / "work").write_text(str(work) + "\n")
        if backend == "nvidia":
            # The engine identity includes the parser's whole ELF. Independent Bazel
            # builds may embed different paths even with identical executable code.
            library = "libnvdsinfer_custom_impl_Yolo.so"
            base = args.base.resolve(strict=True)
            runfiles = base.with_name(base.name + ".runfiles")
            parser_library = work / library
            shutil.copyfile(runfiles / "_main/src/libs/nvdsinfer_custom_impl_Yolo" / library, parser_library)
            (args.report / "parser.sha256").write_text(file_digest(parser_library) + "  " + library + "\n")
        reference = {}
        for name, executable, configs in runs:
            for profile in ("standard", "low"):
                for kind in kinds:
                    case = f"{profile}-{kind}"
                    report = args.report / name / case
                    result = capture(work, report, executable.resolve(strict=True), configs.resolve(strict=True),
                                     args.state.resolve(strict=True), args.chapters, profile, kind, backend,
                                     args.accepted_status)
                    if name == "base":
                        reference[case] = result
                    else:
                        differing = differences(reference[case], result)
                        if differing:
                            raise RuntimeError(f"{name} {case} differs in {', '.join(differing)}; see {report}")
                    print(f"{name} {case} passed", flush=True)


if __name__ == "__main__":
    main()
