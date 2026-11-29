"""Program archive submission through the shared workflow controller."""

import re
from pathlib import Path

from .files import file_digest, read_json
from .profiles import validate_game
from .schema import require, uuid_value
from .setup import inspect_registry


def latest(controller, game):
    with controller.registry.lock():
        jobs = [
            (entry["submitted_ns"], key)
            for key, entry in controller.registry.read()["workflows"].items()
            if entry.get("kind") == "program-render" and entry["game"] == str(game)
        ]
    return max(jobs)[1] if jobs else None


def options(controller, game):
    game = validate_game(controller.config, game)
    ready = inspect_registry(
        controller.registry.root, controller.defaults["command_timeout_seconds"]
    )
    require(ready["ready"], ready["checks"][-1]["message"])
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
    require(
        choices,
        "Prepare your computers with the updated HStream installation to enable Program jobs.",
    )
    previous = latest(controller, game)
    active = controller.status(previous) if previous else {}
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


def status(controller, game, workflow):
    game = validate_game(controller.config, game)
    if not workflow:
        # Only new Program entries carry this field. Look up once on opening
        # the monitor, then poll the exact workflow, even after a profile edit.
        workflow = latest(controller, game)
        if not workflow:
            return {}
    else:
        uuid_value(workflow, "Program job ID")
        with controller.registry.lock():
            if workflow not in controller.registry.read()["workflows"]:
                return {"absent": True}
    directory, entry = controller.registry.lookup(workflow)
    require(
        entry["game"] == str(game) and entry.get("kind") == "program-render",
        "Wrong Program job",
    )
    result = controller.status(workflow)
    node = result["nodes"][0]
    attempts = node["attempts"]
    if node["state"] != "running" or not attempts or result["cancellation_pending"]:
        return result
    attempt = attempts[-1]["id"]
    root = directory / "attempts" / attempt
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
