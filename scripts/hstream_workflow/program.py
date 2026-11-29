"""Program archive submission through the shared workflow controller."""

import re
from pathlib import Path

from .files import (
    file_digest,
    log_window,
    private_directory,
    read_bytes,
    read_json,
    read_tail,
)
from .profiles import validate_game
from .schema import require, uuid_value
from .setup import inspect_registry
from .state import indexed_owner


class SetupRequired(ValueError):
    """A Program pool must be configured before submitting this recording."""


def latest(controller, game, ledger, *, retire_missing=False):
    """Find the newest available Program run while holding the registry lock."""
    jobs = sorted(
        (
            (entry["submitted_ns"], key, entry)
            for key, entry in ledger["workflows"].items()
            if entry.get("kind") == "program-render" and entry["game"] == str(game)
        ),
        reverse=True,
    )
    missing = []
    selected = (None, None)
    for _, key, entry in jobs:
        owner = indexed_owner(key, entry)
        if owner is None:
            missing.append(key)
        elif not owner["released"]:
            selected = key, owner
            break
        elif selected[0] is None:
            selected = key, owner
    if missing:
        unavailable = set(missing)
        require(
            not any(
                row["workflow_id"] in unavailable
                for row in ledger["reservations"].values()
            ),
            "A Program job for this recording still has reserved capacity. Wait for cleanup.",
        )
        if (game / "_hockeymon/game-operation.yaml").exists():
            current = controller._native(
                controller.registry.root, "inspect", {"game": str(game)}
            )["owner"]
            require(
                current is None or current["id"] not in unavailable,
                "A Program job still owns this recording. Use Review ownership for this recording.",
            )
    if retire_missing:
        controller.registry.archive_missing(missing, ledger)
    return selected


def options(controller, game):
    game = validate_game(controller.config, game)
    choices = [
        {
            "id": profile["id"],
            "watch": "program-watch" in profile["capabilities"],
            "label": profile.get("label", profile["id"]),
            "nodes": profile["resources"]["nodes"],
            "seconds": profile["resources"]["time_seconds"],
        }
        for profile in controller.profiles()["profiles"]
        if profile["executor"] == "slurm"
        and "program-render" in profile["capabilities"]
    ]
    if not choices:
        raise SetupRequired(
            "Prepare your computers with the updated HStream installation to enable Program jobs."
        )
    ready = inspect_registry(
        controller.registry.root, controller.defaults["command_timeout_seconds"]
    )
    require(ready["ready"], ready["checks"][-1]["message"])
    with controller.registry.lock():
        previous, owner = latest(controller, game, controller.registry.read())
    active = controller.status(previous) if owner and not owner["released"] else {}
    return {
        "profiles": choices,
        "active": active if active and not active["owner_released"] else None,
    }


def submit(controller, game, request):
    require(
        isinstance(request, dict)
        and set(request) - {"output_work_dir", "gpu_memory_profile"}
        == {"id", "profile", "watch", "settings_sha256", "user_config_snapshot"},
        "Invalid Program submission",
    )
    game = validate_game(controller.config, game)
    choices = options(controller, game)["profiles"]
    key = request["profile"]
    require(
        any(p["id"] == key for p in choices), "Choose an available Program computer"
    )
    require(type(request["watch"]) is bool, "Invalid preview choice")
    require(
        not request["watch"] or any(p["id"] == key and p["watch"] for p in choices),
        "Live preview is unavailable on this computer.",
    )
    workflow = uuid_value(request["id"], "Program job ID")
    settings = file_digest(game / "_hockeymon/config.yaml", 4 * 1024 * 1024)["sha256"]
    require(
        settings == request["settings_sha256"],
        "Game settings changed. Submit the current settings again.",
    )
    inputs = {"settings_sha256": settings, "watch": request["watch"]}
    output = request.get("output_work_dir", "")
    require(
        isinstance(output, str) and (not output or Path(output).is_absolute()),
        "Choose an absolute archive working directory shared with the cluster.",
    )
    memory = request.get("gpu_memory_profile", "")
    require(memory in ("", "standard", "low"), "Invalid GPU memory mode")
    if memory:
        inputs["gpu_memory_profile"] = memory
    if output:
        inputs["output_work_dir"] = output
    plan = {
        "schema": 1,
        "workflow_id": workflow,
        "kind": "program-render",
        "source_identity": {"game_directory": str(game)},
        "configuration_digest": settings,
        "runtime_identity": {"user_config_snapshot": request["user_config_snapshot"]},
        "profiles": {key: controller.config["profiles"][key]},
        "limits": {"max_parallel": 1},
        "stages": [
            {
                "id": "render",
                "kind": "program-render",
                "label": "Process Program",
                "candidate_id": "",
                "profile_id": key,
                "dependencies": [],
                "inputs": inputs,
            }
        ],
    }
    return controller.register(plan, game, defer_admission=True)


def _publication_record(path):
    # Only older jobs need this native YAML locator. Current jobs can be viewed
    # on controllers with the standard Python library alone.
    contents = read_bytes(path, 64 * 1024)
    try:
        import yaml

        # Preserve native scalar spellings, including date-like recording names.
        document = yaml.load(contents, Loader=yaml.BaseLoader)
    except ImportError:
        return None
    except (yaml.YAMLError, RecursionError):
        return None
    require(
        isinstance(document, dict) and document.get("schema") == "1",
        "Invalid Program publication",
    )
    return document


def _runtime_log(root, game, workflow, only_attempt):
    try:
        capture = (root / "program-runtime.log").readlink()
    except FileNotFoundError:
        capture = None
    if capture is not None:
        require(capture == Path("task.log"), "Invalid Program runtime log marker")
        # The finalizer only installs the marker for a worker that reports the
        # bytes made visible on shared storage, including its final rotation.
        record = root / "worker/tasks" / root.name.replace("-", "") / "log.json"
        cursor = read_json(record, 1024)
        result = log_window(root / "task.log", root.name, 64 * 1024, cursor=cursor)
        current = read_json(record, 1024)
        require(
            all(
                current.get(key) == cursor.get(key)
                for key in (
                    "generation",
                    "stream",
                    "inode",
                    "previous_inode",
                    "segment_bytes",
                )
            )
            and type(current["end"]) is int
            and current["end"] >= cursor["end"],
            "Task log rotated while reading",
        )
        return result
    try:
        # Compatibility with workers that retained an attempt-local pipeline log.
        return log_window(root / "pipeline.log", root.name, 64 * 1024)
    except FileNotFoundError:
        receipt = _publication_record(
            game / "_hockeymon" / ("hstream-job-" + workflow + ".yaml")
        )
        if not receipt or receipt.get("state") == "complete":
            return None
        require(
            receipt["id"] == workflow
            and receipt["game_id"] == game.name
            and receipt["game_dir"] == str(game),
            "Wrong Program publication",
        )
        work = Path(receipt["work"])
        require(
            work.is_absolute() and work.name == workflow,
            "Invalid Program working directory",
        )
        info = private_directory(work).stat()
        identity = receipt["work_identity"]
        require(
            info.st_ino == int(identity["inode"]) and identity["directory"] == "true",
            "Program working directory changed",
        )
        if info.st_dev != int(identity["device"]):
            # Device numbers are assigned by each host. An independently mounted
            # shared scratch can prove its identity with its original run binding.
            run = _publication_record(work / "run.yaml")
            require(
                run
                and all(
                    run.get(key) == receipt[key]
                    for key in ("id", "game_id", "game_dir", "work", "work_identity")
                ),
                "Program run does not match its admission",
            )
        path = work / "pipeline.log"
        if not only_attempt:
            # The publication uses the workflow ID across retries. Only the
            # attempt that actually started this pipeline may claim its output.
            wrapper = read_tail(root / "task.log", 16 * 1024, allow_append=True)
            if b"Encoding job; log: " + bytes(path) not in wrapper.splitlines():
                return None
        return log_window(
            path, root.name, 64 * 1024, parent_identity=(info.st_dev, info.st_ino)
        )


def status(controller, game, workflow, *, include_log=False):
    implicit = not workflow
    if not implicit:
        uuid_value(workflow, "Program job ID")
        with controller.registry.lock():
            if workflow not in controller.registry.read()["workflows"]:
                try:
                    archived = read_json(controller.registry.history_path(workflow))
                except FileNotFoundError:
                    validate_game(controller.config, game)
                    return {"absent": True}
                # Retirement is bound to the original path. The game itself can
                # have moved or disappeared since the monitor opened.
                require(
                    archived["game"] == str(Path(game).resolve())
                    and archived.get("kind") == "program-render",
                    "Wrong Program job",
                )
                return {"archived": True, "workflow_id": workflow}
    game = validate_game(controller.config, game)
    if implicit:
        # Resolve the latest job once, then poll the exact submission.
        with controller.registry.lock():
            workflow, owner = latest(controller, game, controller.registry.read())
        if not workflow:
            return {}
    directory, entry = controller.registry.lookup(workflow)
    require(
        entry["game"] == str(game) and entry.get("kind") == "program-render",
        "Wrong Program job",
    )
    try:
        result = controller.status(workflow)
    except FileNotFoundError:
        if implicit and owner["released"]:
            return {}
        raise
    node = result["nodes"][0]
    attempts = node["attempts"]
    if not attempts:
        return result
    attempt = uuid_value(attempts[-1]["id"], "Program render attempt")
    root = directory / "attempts" / attempt
    if include_log:
        try:
            log = _runtime_log(root, game, workflow, len(attempts) == 1)
            if log is not None:
                result["runtime_log"] = log
        except (OSError, ValueError, TypeError, KeyError):
            # A missing or unreadable diagnostic never hides the job or its Stop action.
            pass
    if (
        not result["watch"]
        or node["state"] != "running"
        or result["cancellation_pending"]
    ):
        return result
    # A viewer is advisory. It has no authority over task completion or publication.
    try:
        endpoint = read_json(root / "program-preview.json", 4096)
        worker = read_json(root / "worker/state.json")
        intent = read_json(root / "submission.json")
        server = worker["identity"]["node"]
        require(
            worker["id"] == attempt
            and worker["request_sha256"] == intent["worker_request_sha256"]
            and server in node["resources"]["nodes"]
            and re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9.-]*", server)
            and type(endpoint["port"]) is int
            and 0 < endpoint["port"] < 65536
            and re.fullmatch(r"/[0-9a-f-]{36}/", endpoint["path"]),
            "Invalid preview endpoint",
        )
        result["preview"] = {
            "host": server,
            "port": endpoint["port"],
            "path": endpoint["path"],
        }
    except (OSError, ValueError, KeyError, TypeError):
        # Worker state is replaced atomically on each update. A changed pin,
        # missing endpoint or malformed advisory record must never hide job status.
        pass
    return result
