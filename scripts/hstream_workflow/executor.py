"""Controller-side admission and completion for the generic native batch worker.

This module never executes on compute. Scheduler jobs contain only the pinned
C++ worker command; no controller process must stay alive for a batch to finish.
"""

import os
import shutil
from pathlib import Path
from uuid import uuid4

from .files import file_digest, private_directory, read_json, write_json
from .schema import require

SCHEMA = "hstream-runtime-worker-v1"
LOG_SEGMENT_BYTES = 8 * 1024 * 1024


def limits(profile, settings):
    """Reject incompatible native bounds before reserving or dispatching work."""
    worker = profile["runtime"].get("worker")
    require(
        isinstance(worker, str)
        and Path(worker).is_absolute()
        and (
            profile["runtime"].get("installation") == "deployed"
            or worker in profile["runtime"]["files"]
        ),
        "Standalone execution needs a pinned absolute runtime.worker",
    )
    poll_ms = min(settings["poll_interval_ms"], 1000)
    retire_ms = settings["shutdown_timeout_seconds"] * 1000
    require(
        poll_ms <= retire_ms <= 600000,
        "Native worker shutdown_timeout_seconds must be at most 600",
    )
    timeout_ms = (
        profile["resources"]["time_seconds"] * 1000
        + 2 * retire_ms
        + settings["command_timeout_seconds"] * 1000
    )
    require(
        1 <= timeout_ms <= 30 * 24 * 3600 * 1000,
        "Native worker task, shutdown and command timeouts must fit within 30 days",
    )
    return {
        "poll_ms": poll_ms,
        "retire_ms": retire_ms,
        "timeout_ms": timeout_ms,
        "client_timeout_ms": 0,
        "max_bytes": 0,
        "max_log_bytes": LOG_SEGMENT_BYTES,
        "max_tasks": 1,
    }


def installation_environment(runtime, inherited=None):
    environment = dict(inherited) if inherited is not None else {}
    # Packaged ELF RUNPATHs name the installation prefix. Prefer the retained
    # copy before the loader starts the task, not after entering native main().
    installation = runtime.get("root")
    if installation:
        installation = Path(installation)
        deployed = runtime.get("installation") == "deployed"
        pinned = [Path(path) for path in runtime["files"]]
        libraries = [installation / "lib", installation / "lib/gst-plugins"]
        libraries = [
            path
            for path in libraries
            if deployed or any(item.parent == path for item in pinned)
        ]
        if libraries:
            search = [str(path) for path in libraries]
            if environment.get("LD_LIBRARY_PATH"):
                search.append(environment["LD_LIBRARY_PATH"])
            environment["LD_LIBRARY_PATH"] = ":".join(search)
        plugins = installation / "lib/gst-plugins"
        if deployed or any(path.parent == plugins for path in pinned):
            # Native startup extends this with its vendor plugin directories.
            # The versioned variable would hide those subsequent additions.
            environment.pop("GST_PLUGIN_PATH_1_0", None)
            environment["GST_PLUGIN_PATH"] = str(plugins)
        if deployed or str(installation / "configs/baseline.yaml") in runtime["files"]:
            environment["HM_CONFIG_ROOT"] = str(installation / "configs")
    return environment


def prepare(root, request, profile, settings, intent):
    runtime = profile["runtime"]
    worker_limits = limits(profile, settings)
    worker = runtime["worker"]
    directory = private_directory(root / "worker", create=True)
    scratch = private_directory(root / "runtime", create=True)
    environment = {
        **installation_environment(
            runtime,
            (
                {"LD_LIBRARY_PATH": os.environ["LD_LIBRARY_PATH"]}
                if "LD_LIBRARY_PATH" in os.environ
                else {}
            ),
        ),
        "HSTREAM_WORKFLOW_ATTEMPT": intent["attempt_id"],
        "HSTREAM_RUNTIME_CACHE_DIR": str(scratch),
        "HSTREAM_JOB_MANAGED_RUNTIME": "1",
    }
    files = dict(runtime["files"])
    for name in ("request.json", "profile.json", "settings.json"):
        path = root / name
        files[str(path)] = file_digest(path, 8 * 1024 * 1024)["sha256"]
    snapshot = request["runtime"].get("user_config_snapshot")
    if snapshot is not None:
        path = root / "user-config-snapshot.json"
        write_json(path, snapshot, exclusive=True)
        environment["HSTREAM_USER_CONFIG_SNAPSHOT"] = str(path)
        files[str(path)] = file_digest(path, 8 * 1024 * 1024)["sha256"]
    device = intent.get("device")
    if device:
        backend = runtime["backend"]
        require(
            backend in {"nvidia", "amd"}, "Local GPU profile has no recognized backend"
        )
        if backend == "nvidia":
            environment["CUDA_VISIBLE_DEVICES"] = device
        else:
            environment.update(ROCR_VISIBLE_DEVICES=device, HIP_VISIBLE_DEVICES="0")
    workflow_cancel = root.parent.parent / "cancel-intent.json"
    task_ms = profile["resources"]["time_seconds"] * 1000
    spec = {
        "id": request["attempt_id"].replace("-", ""),
        "argv": [*profile["task_command"], "--request", str(root / "request.json")],
        "cwd": str(root),
        "stdout": str(root / "task.log"),
        "stderr": str(root / "task.log"),
        "environment": environment,
        "unset_environment": [
            "HSTREAM_UI_PARENT_PID",
            "HSTREAM_ARCHIVE_RUN_ID",
            "HSTREAM_JOB_MANIFEST",
            "HSTREAM_USER_CONFIG_SNAPSHOT",
            *(["GST_PLUGIN_PATH_1_0"] if "GST_PLUGIN_PATH" in environment else []),
        ],
        "timeout_ms": task_ms,
        "rotate_log": True,
    }
    if request.get("operation") == "program-render":
        spec["report_log_cursor"] = True
    value = {
        "schema": SCHEMA,
        "id": request["attempt_id"],
        "token": uuid4().hex,
        "workspace": str(root),
        "architecture": runtime["architecture"],
        "files": files,
        "read_files": [str(workflow_cancel)],
        "cancel_files": [
            {
                "path": str(root / "cancel.json"),
                "match": {"attempt_id": request["attempt_id"]},
            },
            {
                "path": str(workflow_cancel),
                "match": {
                    "workflow_id": request["workflow_id"],
                    "epoch": request["epoch"],
                },
            },
        ],
        "limits": worker_limits,
        "batch": {
            "spec": spec,
            "artifacts": [
                {"path": str(root / "native-result.json"), "maximum": 4 * 1024 * 1024}
            ],
        },
    }
    if request.get("operation") == "program-render":
        finalizer = str(Path(runtime["exporter"]).with_name("hstream-finalize"))
        require(
            runtime.get("installation") == "deployed" or finalizer in files,
            "The selected installation has no qualified Program finalizer",
        )
    if profile["executor"] == "slurm":
        value["nodes"] = profile["resources"]["nodes"]
    if runtime.get("installation") == "deployed":
        # Resolve only explicitly granted program/configuration paths on compute.
        # Request, profile and settings documents above remain exact byte pins.
        value["resolve_files"] = sorted(
            {
                worker,
                *([finalizer] if request.get("operation") == "program-render" else []),
                profile["task_command"][0],
                *[
                    runtime[key]
                    for key in ("cli", "exporter", "config")
                    if key in runtime
                ],
            }
        )
        if runtime["architecture"] == "native":
            value.pop("architecture")
    require(len(files) <= 4096, "Native worker accepts at most 4096 pinned files")
    path = directory / "request.json"
    write_json(path, value, exclusive=True)
    intent["worker_request_sha256"] = file_digest(path, 4 * 1024 * 1024)["sha256"]
    return [worker, "--request", str(path)]


def completion(root):
    """Adopt native retirement proof before deleting controller-owned scratch."""
    root = Path(root)
    try:
        return read_json(root / "completion.json")
    except FileNotFoundError:
        pass
    result_path = root / "worker/result.json"
    # Open through the pinned parent directories even after an earlier miss.
    # An exists() shortcut can retain an NFS negative lookup for 30 seconds.
    try:
        result = read_json(result_path)
    except FileNotFoundError:
        return None
    intent = read_json(root / "submission.json")
    admitted = read_json(root / "worker/request.json")
    require(
        result.get("schema") == admitted["schema"] == SCHEMA
        and result.get("id") == admitted["id"] == intent["attempt_id"]
        and result.get("token") == admitted["token"]
        and result.get("request_sha256")
        == intent.get("worker_request_sha256")
        == file_digest(root / "worker/request.json", 4 * 1024 * 1024)["sha256"],
        "Native worker completion binding changed",
    )
    require(
        type(result.get("stopped")) is bool, "Invalid native worker retirement result"
    )
    if not result["stopped"]:
        # This never authorizes local cleanup or artifact adoption. The controller
        # may still prove a failed Slurm allocation retired through its exact
        # scheduler identity and qualified cgroup containment.
        return {"stopped": False, "cleanup_complete": False}

    task_id = intent["attempt_id"].replace("-", "")
    tasks = result.get("tasks", {})
    require(set(tasks) <= {task_id}, "Native worker completed unexpected tasks")
    task = tasks.get(task_id)
    require(
        task is None or task.get("stopped") is True,
        "Native task retirement is unproved",
    )
    error = result.get("error", "")
    require(task is not None or error, "Native worker omitted its task result")
    receipt = result.get("artifacts", {}).get(str(root / "native-result.json"))
    value = {
        "schema": 1,
        "attempt_id": intent["attempt_id"],
        "request_digest": intent["request_digest"],
        "profile_digest": intent["profile_digest"],
        "stopped": True,
        "cleanup_complete": False,
        "cancelled": result.get("cancelled") is True,
        "exit_code": task.get("returncode") if task else None,
        "error": error,
    }
    if receipt is not None:
        value["receipt"] = {key: receipt[key] for key in ("size", "sha256")}
    # How long the worker ran on its compute host, for display only. A worker
    # that predates the field, or a malformed value, never delays retirement.
    elapsed = result.get("elapsed_ms")
    if type(elapsed) is int and 0 <= elapsed < 2**53:
        value["elapsed_ms"] = elapsed
    scratch = root / "runtime"
    require(not scratch.is_symlink(), "Runtime cleanup path was replaced")
    if scratch.exists():
        shutil.rmtree(scratch)
    value["cleanup_complete"] = True
    write_json(root / "completion.json", value, exclusive=True)
    return value
