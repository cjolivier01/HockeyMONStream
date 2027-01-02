"""Build and qualify a private registry using the ordinary native workflow graph.

Unqualified profiles exist only in a setup generation. Activation requires every
node's runtime/GPU probe to succeed, including native retirement proof.
Closing the editor does not revoke ownership or erase test evidence.
"""

import copy
import hashlib
import json
import os
import platform
import re
import shlex
import socket
import tempfile
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from uuid import uuid4

from .files import (
    file_digest,
    locked,
    private_directory,
    read_bytes,
    read_json,
    sync_directory,
    write_json,
)
from .profiles import DEFAULT_FIELDS, controller_files, load_config, validate_config
from .schema import WorkflowError, digest, positive, require, uuid_value, validate_plan
from .setup import (
    HELPER_PROBE,
    SetupStore,
    absolute,
    activation,
    legacy_controller,
    preserve,
    run_readonly,
    setup_document,
    setup_helper_problem,
    validate_draft,
    web_profiles,
)
from .setup_progress import failure_detail
from .setup_progress import summary as test_summary

CPU = ["experiment-create", "experiment-reuse-selection", "experiment-complete"]
GPU = [
    "experiment-probe",
    "experiment-baseline",
    "experiment-scan",
    "experiment-materialize",
    "experiment-run",
]


def publish_file(path, data, mode, *, replace=None):
    """Install a complete file, upgrading only a recognized managed unit."""
    descriptor, temporary = tempfile.mkstemp(prefix=".setup-", dir=path.parent)
    try:
        with os.fdopen(descriptor, "wb") as output:
            os.fchmod(output.fileno(), mode)
            output.write(data)
            output.flush()
            os.fsync(output.fileno())
        if replace is None:
            os.link(temporary, path, follow_symlinks=False)
        else:
            require(
                read_bytes(path) == replace,
                "The controller service changed during setup.",
            )
            os.replace(temporary, path)
        sync_directory(path.parent)
    finally:
        Path(temporary).unlink(missing_ok=True)


def server_command(server, timeout, command):
    return [
        "ssh",
        "-oBatchMode=yes",
        "-oStrictHostKeyChecking=yes",
        "-oConnectTimeout=" + str(timeout),
        "--",
        server,
        shlex.join(command),
    ]


def check_setup_helper(server, timeout, retry):
    probe = ["python3", "-c", HELPER_PROBE + "\nprint(json.dumps(helper))", str(timeout)]
    helper = json.loads(run_readonly(server_command(server, timeout, probe), timeout))
    problem = setup_helper_problem(helper, server, retry)
    require(not problem, problem)


def remote(request):
    root = private_directory(
        absolute(request["registry"], "Settings folder"), create=True
    )
    draft = SetupStore(root).read()["draft"]
    require(draft is not None, "Save your setup choices first")
    require(draft["server"], "Enter your main server name and save it first")
    if request["action"] in {"build", "start-test", "activate"}:
        require(
            validate_draft(request["draft"]) == draft,
            "Save the edited choices before building, testing or applying them",
        )
    timeout = request["timeout_seconds"]
    positive(timeout, "Setup timeout", 300)
    # A resumed wizard can jump straight to Enable. Check before preparing
    # shared storage, admitting a new test or stopping a running service.
    # Keep status and cancellation available across upgrades.
    retry = {
        "build": "Prepare computers",
        "start-test": "Test my computers",
        "activate": "Enable these computers",
        "stop-service": "Enable these computers",
        "start-service": "Finish setup",
    }.get(request["action"])
    if retry:
        started = time.monotonic()
        check_setup_helper(draft["server"], timeout, retry)
        timeout -= int(time.monotonic() - started)
        require(timeout > 0, "Checking the main server took too long. Try again.")
        request = {**request, "timeout_seconds": timeout}
    storage_message = ""
    if request["action"] == "build":
        from .setup_storage import prepare

        started = time.monotonic()
        request, storage_message = prepare(request)
        if request["draft"]["server"] != draft["server"]:
            check_setup_helper(request["draft"]["server"], timeout, retry)
        timeout -= int(time.monotonic() - started)
        require(
            timeout > 0,
            "Checking shared storage exceeded the setup timeout. Check the computer connections and build again.",
        )
        request = {**request, "timeout_seconds": timeout}
        root = private_directory(
            absolute(request["registry"], "Shared settings folder")
        )
        draft = request["draft"]
    launcher = "hstream-workflow"
    path = root / ("setup-request-" + uuid4().hex + ".json")
    # The random challenge also proves that the server sees the same storage.
    challenge = uuid4().hex
    write_json(
        path, {**request, "on_server": True, "challenge": challenge}, exclusive=True
    )
    try:
        argv = server_command(draft["server"], timeout, [launcher, "setup", "--request", str(path)])
        result = json.loads(run_readonly(argv, timeout))
        require(
            result.pop("challenge", None) == challenge,
            "The server cannot see the same settings folder",
        )
        if storage_message:
            result["message"] = storage_message + "\n" + result.get("message", "")
        return result
    finally:
        path.unlink(missing_ok=True)


def inventory(root, *, cpu, paths=None):
    """Pin an installed shared runtime, including libraries and configuration.

    The native worker rechecks every pin on each allocated node. Differing
    installations fail qualification instead of borrowing dispatcher evidence.
    """
    root = absolute(root, "HStream installation").resolve()
    location = "main server" if cpu else "compute profile"
    next_step = (
        "Click Find computers / test connection, then Use installed HStream for main server."
        if cpu
        else "Open Advanced profile settings and choose the current HStream installation folder for these computers."
    )
    repair = (
        "If make deploy just succeeded, the saved folder may refer to an older installation. "
        + next_step
        + " Then Save and build registry again."
    )
    require(
        root.is_dir() and root != Path("/"),
        "The "
        + location
        + " has an unavailable HStream installation folder: "
        + str(root)
        + ".\n"
        + repair,
    )
    binary = root / "bin" if (root / "bin").is_dir() else root
    task = binary / "hstream-experiment-task"
    worker = binary / "hstream-runtime-worker"
    for path in (task, worker):
        require(
            path.is_file() and not path.is_symlink() and os.access(path, os.X_OK),
            "The "
            + location
            + " still points to a folder without the required HStream job programs.\n"
            "Saved folder: "
            + str(root)
            + "\nMissing program: "
            + path.name
            + "\n"
            + repair,
        )
    # ELF machine identity works for cross-architecture installations without
    # executing a foreign binary on the controller.
    with task.open("rb") as source:
        header = source.read(20)
    require(
        header[:4] == b"\x7fELF" and header[5] in {1, 2},
        "The experiment task must be the installed native binary",
    )
    machine = int.from_bytes(header[18:20], "little" if header[5] == 1 else "big")
    architecture = {62: "x86_64", 183: "aarch64"}.get(machine)
    require(architecture is not None, "Unsupported HStream processor architecture")
    if cpu:
        require(
            architecture == platform.machine(),
            "The main-server installation is for another processor",
        )
    files = {}
    # Compute tasks do not execute the bundled Python controller. Its identity
    # belongs to the admission profile, separately from native task programs.
    entries = []
    for index, path in enumerate(root.rglob("*") if paths is None else paths):
        require(
            index < 20000,
            "Choose an installed HStream folder, not a source checkout or home directory",
        )
        entries.append(path)
    bundled_controllers = {
        path.parent
        for path in entries
        if path.name == "hstream-workflow"
        and (path.parent / "hstream_workflow" / "cli.py").is_file()
    }
    for path in entries:
        if "__pycache__" in path.parts or path.suffix in {".pyc", ".pyo"}:
            continue
        if any(
            path == directory / "hstream-workflow"
            or path.is_relative_to(directory / "hstream_workflow")
            for directory in bundled_controllers
        ):
            continue
        if path.is_file():
            canonical = path.resolve(strict=True)
            require(
                canonical.is_relative_to(root),
                "Runtime links must stay inside the installed folder: " + str(path),
            )
            require(len(files) < 4000, "The HStream installation has too many files")
            files[str(canonical)] = file_digest(canonical, 8 * 1024**3)["sha256"]
    runtime = {
        "root": str(root),
        "worker": str(worker),
        "files": files,
        "architecture": architecture,
        "backend": "cpu" if cpu else "nvidia",
    }
    if not cpu:
        for key, path in {
            "cli": binary / "hstream-cli",
            "exporter": binary / "hstream-job",
            "config": root / "configs/ds_hockey_app_config.yaml",
        }.items():
            require(str(path) in files, "Missing HStream runtime file: " + str(path))
            runtime[key] = str(path)
    return str(task), runtime


def compile_configuration(
    draft, defaults, metadata_resources, inspect=inventory, prepared=None
):
    draft = validate_draft(draft)
    require(draft["profiles"], "Choose at least one computer profile")
    require(draft["game_roots"], "Choose the shared folder containing your recordings")
    require(
        set(defaults) == DEFAULT_FIELDS,
        "Resolve workflow defaults from the HStream baseline",
    )
    for key, value in defaults.items():
        positive(value, key)
    require(
        set(metadata_resources) == {"cpus", "memory_mb", "time_seconds"},
        "Resolve CPU resources from the HStream baseline",
    )
    for key, value in metadata_resources.items():
        positive(value, key)
    namespace = "setup-" + digest(draft["registry"])[:24]
    if prepared is None:
        task, runtime = inspect(draft["controller_runtime"], cpu=True)
    else:
        task, runtime = (
            prepared["metadata"]["task"],
            copy.deepcopy(prepared["metadata"]["runtime"]),
        )
    runtime["storage_namespace"] = namespace
    if runtime.get("installation") != "deployed":
        runtime["files"].update(
            {
                str(path): file_digest(path, 8 * 1024 * 1024)["sha256"]
                for path in controller_files()
            }
        )
    profiles = {
        "metadata": {
            "label": "Prepare experiment files",
            "executor": "local",
            "pool": "metadata",
            "task_command": [task],
            "runtime": runtime,
            "capabilities": CPU,
            "qualified_nodes": {},
            "resources": {
                **metadata_resources,
                "gpus": 0,
                "nodes": [],
                "devices": [],
                **{
                    key: ""
                    for key in ("partition", "gres", "account", "qos", "constraint")
                },
            },
            "limits": {
                "concurrency": defaults["max_parallel"],
                "per_user": defaults["max_parallel"],
            },
        }
    }
    # Overlapping aliases share a counter. Never silently multiply capacity.
    groups = []
    expanded = []
    for key, source in draft["profiles"].items():
        if prepared is None:
            expanded.append((key, source, None, source["nodes"]))
            continue
        variants = prepared["profiles"][key]
        require(variants, source["label"] + ": choose at least one computer")
        for variant in variants:
            actual = copy.deepcopy(source)
            actual["nodes"] = sorted(variant["nodes"])
            actual["gres"] = variant.get("gres", source["gres"])
            profile_id = key
            if len(variants) > 1:
                profile_id = key[:80] + "-" + digest(actual["nodes"])[:12]
                actual["label"] = (
                    source["label"] + " — " + ", ".join(actual["nodes"])
                )[:256]
            expanded.append((profile_id, actual, variant, source["nodes"]))
    for key, source, variant, pool_nodes in expanded:
        require(
            key not in profiles,
            "Prepared profile IDs overlap; rename the duplicate profile",
        )
        require(
            key != "metadata",
            "The profile ID metadata is reserved for file preparation",
        )
        require(
            source["nodes"] and source["partition"] and source["gres"],
            source["label"] + ": choose computers, a queue and a GPU type",
        )
        nodes = set(pool_nodes)
        matching = [group for group in groups if group[1] & nodes]
        identifiers = {key}
        for group in matching:
            groups.remove(group)
            identifiers |= group[0]
            nodes |= group[1]
        groups.append((identifiers, nodes))
        try:
            if variant is None:
                task, runtime = inspect(source["runtime_root"], cpu=False)
            else:
                task, runtime = variant["task"], copy.deepcopy(variant["runtime"])
        except WorkflowError as error:
            raise WorkflowError(source["label"] + ": " + str(error)) from error
        runtime["storage_namespace"] = namespace
        capabilities = CPU + GPU
        if variant and variant.get("source_camera_preview") is True:
            capabilities = [*capabilities, "source-camera-preview"]
        if (
            variant
            and variant.get("program_render")
            and prepared["metadata"].get("program_owner")
        ):
            capabilities = [*capabilities, "program-render"]
        profiles[key] = {
            "label": source["label"],
            "executor": "slurm",
            "pool": key,
            "task_command": [task],
            "runtime": runtime,
            "capabilities": capabilities,
            "resources": {
                **{
                    field: copy.deepcopy(source[field])
                    for field in (
                        "nodes",
                        "partition",
                        "gres",
                        "cpus",
                        "memory_mb",
                        "time_seconds",
                        "account",
                        "qos",
                        "constraint",
                    )
                },
                "devices": [],
                "gpus": 1,
            },
            "limits": {field: source[field] for field in ("concurrency", "per_user")},
            # These declarations are confined to a test registry. They become
            # production evidence only after qualification_status verifies runs.
            "qualified_nodes": {
                node: {
                    "runtime_identity": copy.deepcopy(runtime),
                    "capabilities": capabilities,
                }
                for node in source["nodes"]
            },
        }
    for identifiers, _ in groups:
        pool = sorted(identifiers)[0]
        for key in identifiers:
            require(
                profiles[key]["limits"] == profiles[pool]["limits"],
                "Profiles sharing computers must use the same parallel-job limits",
            )
            profiles[key]["pool"] = pool
    return {
        "schema": 1,
        "defaults": copy.deepcopy(defaults),
        "profiles": profiles,
        "admission_profile": "metadata",
        "allowed_game_roots": draft["game_roots"],
        "observer_registry": draft["observer_registry"],
    }


def generation_id(store, inputs):
    # Test progress changes in place. The directory name covers the immutable
    # inputs, including the feature fields introduced after the first builds.
    return digest({
        "draft": store,
        "configuration": inputs["configuration"],
        "configuration_revision": inputs["configuration_revision"],
        **{key: inputs[key] for key in ("setup_features", "gpu_supported") if key in inputs},
    })


def build(root, request, prepared=None, repaired_draft=None):
    from .dispatch import installed_launcher

    store = SetupStore(root).read()
    require(
        store["revision"] == request["revision"],
        "Setup choices changed. Save and build them again.",
    )
    if previous_build(root) is not None:
        previous = qualification_status(root, tick=False)
        require(
            all(row.get("finished", True) for row in previous["tests"]),
            "Resume or stop the previous test before rebuilding",
        )
    expected_revision = store["revision"]
    if repaired_draft is not None:
        store = {"draft": repaired_draft, "revision": digest(repaired_draft)}
    if prepared is None:
        configuration = compile_configuration(
            store["draft"], request["defaults"], request["metadata_resources"]
        )
    else:
        configuration = compile_configuration(
            store["draft"],
            request["defaults"],
            request["metadata_resources"],
            prepared=prepared,
        )
    installed_launcher(configuration)
    configuration_revision = current_revision(root)
    setup_features = prepared.get("features", []) if prepared else []
    gpu_supported = bool(prepared and prepared.get("gpu_supported") is True)
    inputs = {
        "schema": 1,
        "revision": store["revision"],
        "configuration": configuration,
        "setup_features": setup_features,
        "gpu_supported": gpu_supported,
        "configuration_revision": configuration_revision,
    }
    generation = generation_id(store, inputs)
    directory = private_directory(root / "setup-builds" / generation, create=True)
    with locked(directory / "build.lock"):
        record = directory / "build.json"
        existing, contents = setup_document(record)
        if not usable_build(directory, existing) or any(
            existing.get(key) != value for key, value in inputs.items()
        ):
            check_saved_tests(directory)
            if contents is not None:
                preserve(record, contents)
            # A lost response or interrupted write can leave part of this
            # deterministic generation. Reuse only matching immutable inputs.
            for name, value in {
                "setup-test-only.json": {"schema": 1},
                "config.json": {**configuration, "observer_registry": None},
            }.items():
                path = directory / name
                previous, original = setup_document(path)
                if previous != value:
                    if original is not None:
                        preserve(path, original)
                    write_json(path, value, exclusive=original is None)
            load_config(directory)
            write_json(
                record,
                {
                    **inputs,
                    "tests": {},
                    "host": socket.gethostname(),
                },
                exclusive=contents is None,
            )
        # Validate the complete generation before committing repaired choices.
        # Concurrent edits win over a slow runtime preparation.
        with locked(root / "setup.lock"):
            require(
                SetupStore(root).read()["revision"] == expected_revision,
                "These settings changed in another window. Recover them before building again.",
            )
            if repaired_draft is not None:
                write_json(root / "setup.json", repaired_draft)
            write_json(root / "setup-build.json", {"generation": generation})
    return {
        "generation": generation,
        **store,
        "message": "Computers prepared. Run the quick HStream and GPU checks, then enable your computers.",
    }


def usable_build(directory, saved):
    if not (
        saved is not None
        and saved.get("schema") == 1
        and isinstance(saved.get("revision"), str)
        and "configuration_revision" in saved
        and (
            saved["configuration_revision"] is None
            or isinstance(saved["configuration_revision"], str)
        )
        and isinstance(saved.get("setup_features", []), list)
        and isinstance(saved.get("tests"), dict)
    ):
        return False
    try:
        config = validate_config(saved["configuration"])
        for key, test in saved["tests"].items():
            workflow = uuid_value(test["workflow"], "test workflow")
            private = directory / "tests" / workflow
            if (
                test["registry"] != str(private)
                or (private / ("unavailable-" + workflow + ".json")).exists()
                or key != test["profile"] + "/" + test["node"]
                or test["node"] not in config["profiles"][test["profile"]]["resources"]["nodes"]
            ):
                return False
    except (WorkflowError, KeyError, TypeError, AttributeError):
        return False
    return True


def generation(root):
    require(
        (root / "setup-build.json").exists(),
        "Build the setup before testing or applying it. Click Save and build registry. If that step reported a problem, correct it first.",
    )
    identity = read_json(root / "setup-build.json").get("generation")
    require(
        isinstance(identity, str) and re.fullmatch("[a-f0-9]{64}", identity),
        "Invalid setup generation",
    )
    path = private_directory(root / "setup-builds" / identity)
    saved = read_json(path / "build.json")
    require(usable_build(path, saved), "Missing setup generation data")
    # A lost profile can leave an otherwise valid configuration. Verify the
    # full build when the original draft is available. After an edit, earlier
    # tests still need to be reachable for status and cancellation.
    store = SetupStore(root).read()
    if store["revision"] == saved["revision"]:
        require(
            generation_id(store, saved) == identity,
            "The prepared settings changed. Prepare computers again.",
        )
    return path, saved


def check_saved_tests(directory, saved=None):
    """Check tests lost from the journal, including a restored older copy of it."""
    from .state import Registry

    tests = directory / "tests"
    if not tests.exists():
        return
    require(tests.resolve() == tests, "Test history cannot contain symlinks")
    tracked = {test["workflow"] for test in saved["tests"].values()} if saved else set()
    for test in tests.iterdir():
        if test.name in tracked:
            continue
        registry = Registry(test)
        problem = "Check the saved test history before rebuilding: " + str(test)
        with registry.lock():
            ledger = registry.read()
            require(not ledger["reservations"], problem)
            if not ledger["workflows"]:
                if (test / "rejected.json").exists():
                    rejection_reason(test, test.name, read_json(test / "plan.json"))
                    continue
                archived = registry.history_path(test.name)
                require(archived.exists(), problem)
                entry = read_json(archived)
            else:
                require(set(ledger["workflows"]) == {test.name}, problem)
                if not idle(test):
                    continue
                entry = ledger["workflows"][test.name]
            # The sample recording may have moved since this check finished.
            # Fence future admissions as for missing experiment history, and
            # recognize only an archive for this exact test on later scans.
            plan = read_json(test / "plan.json")
            game = entry.get("game")
            require(
                isinstance(game, str) and Path(game).is_absolute()
                and entry.get("directory") == str(Path(game) / "_hockeymon/workflows" / test.name)
                and plan.get("workflow_id") == test.name
                and entry.get("plan_digest") == digest(plan),
                problem,
            )
            if ledger["workflows"]:
                registry.archive_missing([test.name], ledger)


def check_untracked_tests(root, current, saved):
    # A restored pointer can be well-formed but predate a newer, unfinished
    # test. Only scan old attempts before changes, never during UI polling.
    builds = root / "setup-builds"
    if builds.exists():
        require(builds.resolve() == builds, "Setup generations cannot contain symlinks")
        for directory in builds.iterdir():
            check_saved_tests(directory, saved if directory == current else None)


def previous_build(root, *, check_history=True):
    """A dangling preparation pointer must not strand the wizard on Check saved progress."""
    directory, saved = None, None
    if (root / "setup-build.json").exists():
        try:
            directory, saved = generation(root)
        except (FileNotFoundError, WorkflowError):
            pass
    if check_history:
        check_untracked_tests(root, directory, saved)
    return saved


def qualification_checks(saved):
    """Share proof only for identical node, runtime and allocation requirements.

    Preparation resolves generic GPUs only when Slurm reports one exact type.
    Legacy generations keep their original rows so their jobs can still retire.
    """
    grouped = {}
    quick = "cluster-readiness-v1" in saved.get("setup_features", [])
    for key, profile in saved["configuration"]["profiles"].items():
        if key == "metadata":
            continue
        for node in profile["resources"]["nodes"]:
            identity = (
                digest(
                    {
                        "node": node,
                        "executor": profile["executor"],
                        "task_command": profile["task_command"],
                        "runtime": profile["runtime"],
                        "capabilities": profile["capabilities"],
                        "resources": {**profile["resources"], "nodes": [node]},
                    }
                )
                if quick
                else key + "/" + node
            )
            grouped.setdefault(identity, []).append((key, node))
    return [
        (members[0][0], members[0][1], [key for key, _ in members])
        for members in grouped.values()
    ]


def test_plan(configuration, profile_id, node, game, snapshot, scan_seconds):
    # scan_seconds remains accepted for older desktop/browser request schemas.
    # Setup validates deployment readiness. Recording processing belongs to an
    # ordinary stitching experiment, not a mandatory cluster configuration test.
    gpu = copy.deepcopy(configuration["profiles"][profile_id])
    gpu["resources"]["nodes"] = [node]
    gpu["resources"]["time_seconds"] = min(
        gpu["resources"]["time_seconds"],
        configuration["defaults"]["command_timeout_seconds"],
    )
    plan = {
        "schema": 1,
        "workflow_id": str(uuid4()),
        "kind": "cluster-qualification",
        "source_identity": {"game_directory": str(game)},
        "configuration_digest": digest(configuration),
        "runtime_identity": {**gpu["runtime"], "user_config_snapshot": snapshot},
        "profiles": {
            profile_id: gpu,
            "metadata": copy.deepcopy(configuration["profiles"]["metadata"]),
        },
        "stages": [
            {
                "id": "probe",
                "kind": "experiment-probe",
                "label": "Check HStream and the GPU",
                "candidate_id": "setup",
                "dependencies": [],
                "inputs": {
                    **(
                        {"check_program_watch": True}
                        if "program-render" in gpu["capabilities"]
                        else {}
                    ),
                    **(
                        {"check_source_camera_preview": True}
                        if "source-camera-preview" in gpu["capabilities"]
                        else {}
                    ),
                },
                "profile_id": profile_id,
            }
        ],
        "limits": {"max_parallel": 1},
    }
    return validate_plan(plan)


def program_probe(status):
    return next(
        (
            (stage.get("result") or {})
            for stage in status.get("nodes", [])
            if stage["id"] == "probe"
        ),
        {},
    )


def start_test(root, request):
    from .profiles import validate_game

    directory, saved = generation(root)
    require(
        saved["revision"] == SetupStore(root).read()["revision"],
        "Build the changed setup before testing",
    )
    key, node = request["profile"], request["node"]
    config = saved["configuration"]
    require(
        key != "metadata" and key in config["profiles"], "Choose a built GPU profile"
    )
    require(
        node in config["profiles"][key]["resources"]["nodes"],
        "Choose a computer in this profile",
    )
    for representative, computer, aliases in qualification_checks(saved):
        if node == computer and key in aliases:
            key = representative
            break
    game = validate_game(config, request["game"])
    program = request.get("program", False) is True
    parallel = request.get("all_computers", False)
    require(type(parallel) is bool, "Choose whether to check all computers")
    with locked(directory / "build.lock"):
        saved = read_json(directory / "build.json")
        check_untracked_tests(root, directory, saved)
        active, complete = {}, set()
        from .setup_checks import is_deferred

        for identity, test in saved["tests"].items():
            _, status, rejection = restore_test(test)
            if rejection is None:
                if not status["owner_released"]:
                    active[identity] = test
                elif (
                    status["state"] == "succeeded"
                    and (
                        not program
                        or "program-render"
                        not in config["profiles"][test["profile"]]["capabilities"]
                        or program_probe(status).get("program_archive") is True
                    )
                ) or (
                    saved.get("gpu_supported")
                    and is_deferred(test, status)
                    and not program
                ):
                    complete.add(identity)
        require(
            parallel or not active,
            "A previous test is still running or needs cleanup. Resume or stop it first.",
        )
        targets = [(key, node)]
        if parallel:
            targets += [
                (k, n)
                for k, n, _ in qualification_checks(saved)
                if (k, n) != (key, node)
            ]
        for key, node in targets:
            identity = key + "/" + node
            if identity in complete or identity in active:
                continue
            if len(active) >= config["defaults"]["max_parallel"]:
                break
            if any(test["node"] == node for test in active.values()):
                continue
            profile = config["profiles"][key]
            in_pool = sum(
                config["profiles"][t["profile"]]["pool"] == profile["pool"]
                for t in active.values()
            )
            if in_pool >= min(profile["limits"].values()):
                continue
            # The probe reads no recording inputs. Give each computer a private
            # empty game for ordinary native ownership and verified receipts.
            probe_game = (
                private_directory(
                    game
                    / "_hockeymon/cluster-checks"
                    / directory.name
                    / digest(identity),
                    create=True,
                )
                if parallel
                else game
            )
            plan = test_plan(
                config,
                key,
                node,
                probe_game,
                request["user_config_snapshot"],
                request["scan_seconds"],
            )
            test_root = private_directory(
                directory / "tests" / plan["workflow_id"], create=True
            )
            write_json(
                test_root / "setup-test-only.json", {"schema": 1}, exclusive=True
            )
            write_json(
                test_root / "config.json",
                {**config, "profiles": plan["profiles"], "observer_registry": None},
                exclusive=True,
            )
            write_json(test_root / "plan.json", plan, exclusive=True)
            test = {
                "registry": str(test_root),
                "workflow": plan["workflow_id"],
                "profile": key,
                "node": node,
                "sample": str(game),
                "program": program,
            }
            saved["tests"][identity] = test
            # Seal each resumable intent before admission or a lost response.
            write_json(directory / "build.json", saved)
            restore_test(test)
            active[identity] = test
    return qualification_status(root, tick=False, program=program)


def rejection_reason(root, workflow, plan):
    record = read_json(root / "rejected.json")
    require(
        record.get("workflow") == workflow == plan.get("workflow_id")
        and record.get("plan_digest") == digest(plan)
        and isinstance(record.get("reason"), str),
        "The saved test rejection belongs to another plan",
    )
    return record["reason"]


def restore_test(test):
    from .controller import Controller, SubmissionRejected

    root = Path(test["registry"])
    plan = read_json(root / "plan.json")
    rejected = root / "rejected.json"
    if rejected.exists():
        return None, None, rejection_reason(root, test["workflow"], plan)
    controller = Controller(root)
    try:
        status = controller.register(
            plan, plan["source_identity"]["game_directory"], defer_admission=True
        )
    except SubmissionRejected as error:
        # This exception proves absence under the registry lock. Never infer
        # rejection from response loss, an unknown status or a scheduler outage.
        write_json(
            rejected,
            {
                "workflow": test["workflow"],
                "plan_digest": digest(plan),
                "reason": str(error),
            },
            exclusive=True,
        )
        return None, None, str(error)
    return controller, status, None


def qualification_status(root, *, tick, program=False):
    from .setup_runtime import has_current_preparation

    directory, saved = generation(root)
    current_programs = has_current_preparation(saved)
    from .setup_checks import defer_busy, is_deferred

    def check(target):
        key, node, aliases = target
        profile = saved["configuration"]["profiles"][key]
        test = saved["tests"].get(key + "/" + node)
        row = {
            "profile": key,
            "label": (
                "HStream and GPU"
                if "cluster-readiness-v1" in saved.get("setup_features", [])
                else profile.get("label", key)
            ),
            "profiles": aliases,
            "node": node,
            "state": "not-tested",
            "passed": False,
        }
        if test:
            row["game"] = (
                test.get("sample")
                or read_json(Path(test["registry"]) / "plan.json")["source_identity"][
                    "game_directory"
                ]
            )
            controller, status, rejection = restore_test(test)
            if rejection is not None:
                explanation = (
                    rejection
                    + "\nCorrect the setup, then save and build again. No job was admitted."
                )
                row.update(
                    state="rejected",
                    finished=True,
                    log=explanation,
                    next=explanation,
                )
                return row
            if tick and not status["owner_released"]:
                if not current_programs:
                    # Older clients may have saved intent before their first
                    # poll, or lost an acquire/submission response. Cancel
                    # through the normal fenced path before any tick: owner
                    # inspection and cleanup remain available, but neither
                    # ownership acquisition nor a new stage can be admitted.
                    status = controller.cancel(test["workflow"], status["epoch"])
                status = defer_busy(
                    controller,
                    test,
                    status,
                    enabled=current_programs
                    and saved.get("gpu_supported") is True
                    and not test.get("program"),
                )
                controller.tick(test["workflow"])
                status = controller.status(test["workflow"])
            row.update(
                state=status["state"],
                passed=status["state"] == "succeeded" and status["owner_released"],
                finished=status["owner_released"],
                status=status,
            )
            if (
                program
                and row["passed"]
                and "program-render" in profile["capabilities"]
                and program_probe(status).get("program_archive") is not True
            ):
                row.update(
                    passed=False,
                    ready=False,
                    state="failed",
                    next="This computer has no verified HEVC archive encoder. Test it again or choose a different GPU.",
                )
            # The controller owns bounded live and failed-stage log reads.
            if status["state"] in {"failed", "recovery", "running"}:
                # A later running/cleanup stage must not hide the failed
                # attempt or substitute an earlier, recovered diagnostic.
                stages = [
                    stage
                    for state in ("failed", "recovery", "running")
                    for stage in status["nodes"]
                    if stage["state"] == state
                ]
                if stages:
                    stage = stages[0]
                    if stage["attempts"]:
                        try:
                            row["log"] = controller.log(test["workflow"], stage["id"])[
                                "text"
                            ][-32768:]
                        except (OSError, ValueError):
                            pass
                    if stage["state"] in {"failed", "recovery"}:
                        row["next"] = failure_detail(
                            stage, row.get("log", ""), finished=row["finished"]
                        )
            if not current_programs and (
                not row["finished"] or status.get("cancel_requested")
            ):
                if row["finished"]:
                    instruction = "The old test has stopped. Go back to Prepare computers before testing again."
                elif status.get("cancel_requested") or status.get(
                    "cancellation_pending"
                ):
                    instruction = "The old test is stopping before any more stages can start. Wait for cleanup, then go back to Prepare computers."
                else:
                    instruction = (
                        "Stop this old test before going back to Prepare computers."
                    )
                row["next"] = (
                    "This test uses HStream programs that have not been checked for current stitching settings. "
                    + instruction
                )
            if saved.get("gpu_supported") is True and is_deferred(test, status):
                row.update(
                    state="deferred",
                    ready=not program,
                    finished=True,
                    next=(
                        "This GPU was busy. Click Test my computers to qualify it for Program."
                        if program
                        else "Slurm resources are busy. Connection, storage and installed HStream are ready; the GPU check is deferred. Workflows will wait for a free GPU."
                    ),
                )
        row["ready"] = row.get("ready", row["passed"])
        return row

    targets = qualification_checks(saved)
    if tick:
        with ThreadPoolExecutor(
            max_workers=saved["configuration"]["defaults"]["max_parallel"]
        ) as workers:
            rows = list(workers.map(check, targets))
    else:
        rows = list(map(check, targets))
    return {
        "tests": rows,
        "test_progress": test_summary(rows),
        "tested": bool(rows) and all(row.get("ready", row["passed"]) for row in rows),
        "current": saved["revision"] == SetupStore(root).read()["revision"],
        "message": "Quick checks start HStream on each computer and verify its GPU and shared storage. No video is processed. Passed checks are kept.",
    }


def current_revision(root):
    value, contents = setup_document(root / "config.json")
    if contents is None:
        return None
    # Still compare-and-swap a truncated config against the bytes Prepare saw.
    if value is None:
        return "damaged-" + hashlib.sha256(contents).hexdigest()
    return digest(value)


def idle(root):
    """Return references that cannot execute. Call under the registry lock before retiring them."""

    from .state import Registry, indexed_owner

    ledger = Registry(root).read()
    require(
        not ledger["reservations"],
        "Wait for running experiments and cleanup before applying cluster changes",
    )
    missing = []
    for workflow, entry in ledger["workflows"].items():
        owner = indexed_owner(workflow, entry)
        if owner is None:
            missing.append(workflow)
        else:
            require(
                owner["released"],
                f"Workflow {workflow} still owns or is waiting for {Path(entry['game']).name}. "
                "Finish or stop it before applying cluster changes.",
            )
    return missing


def require_current_setup(saved):
    from .setup_runtime import has_current_preparation

    require(
        has_current_preparation(saved),
        "These prepared computers have not been checked for current stitching settings. "
        "Go back to Prepare computers before testing or enabling them. "
        "If HStream is outdated, update the main server and all selected computers.",
    )


def activate(root):
    # The service holds this lock from before reading configuration until exit.
    # Nonblocking acquisition also excludes a concurrently starting controller.
    try:
        with locked(root / "controller-service.lock", blocking=False):
            return activate_stopped(root)
    except BlockingIOError as error:
        raise ValueError(
            "Stop the HStream controller before applying settings"
        ) from error


def activate_stopped(root):
    from .profiles import preflight_runtime
    from .state import Registry

    directory, saved = generation(root)
    registry = Registry(root)
    with (
        locked(root / "setup.lock"),
        locked(directory / "build.lock"),
        registry.lock(),
    ):
        saved = read_json(directory / "build.json")
        check_untracked_tests(root, directory, saved)
        require_current_setup(saved)
        require(
            saved["revision"] == SetupStore(root).read()["revision"],
            "Test the changed setup before applying it",
        )
        status = qualification_status(root, tick=False)
        require(
            status["tested"],
            "Every computer needs a finished check or a safely deferred busy GPU check before it can be enabled",
        )
        configuration = copy.deepcopy(saved["configuration"])
        for key, profile in configuration["profiles"].items():
            if not {"program-render", "source-camera-preview"} & set(
                profile["capabilities"]
            ):
                continue
            camera_candidate = "source-camera-preview" in profile["capabilities"]
            checks = [row for row in status["tests"] if key in row["profiles"]]
            checked = {
                row["node"]
                for row in checks
                if row["passed"]
                and program_probe(row["status"]).get("program_archive") is True
            }
            preview_nodes = {
                row["node"]
                for row in checks
                if row["passed"]
                and program_probe(row["status"]).get("program_watch") is True
            }
            preview_checked = preview_nodes == set(profile["resources"]["nodes"])
            camera_nodes = {
                row["node"]
                for row in checks
                if row["passed"]
                and program_probe(row["status"]).get("source_camera_preview") is True
            }
            camera_checked = camera_nodes == set(profile["resources"]["nodes"])
            if "program-render" in profile["capabilities"]:
                if checked != set(profile["resources"]["nodes"]):
                    profile["capabilities"].remove("program-render")
                elif preview_checked:
                    profile["capabilities"].append("program-watch")
            if (
                "source-camera-preview" in profile["capabilities"]
                and not camera_checked
            ):
                profile["capabilities"].remove("source-camera-preview")
            for node, evidence in profile["qualified_nodes"].items():
                evidence["capabilities"] = list(profile["capabilities"])
                if camera_candidate and node in camera_nodes and not camera_checked:
                    evidence["capabilities"].append("source-camera-preview")
        # Qualification keeps exact GPU/runtime groups private. Publish the
        # operator's original choice as one pool after checking every group.
        from .profiles import combine_profiles

        for key, source in SetupStore(root).read()["draft"]["profiles"].items():
            keys = [
                candidate for candidate, profile in configuration["profiles"].items()
                if candidate != "metadata"
                and set(profile["resources"]["nodes"]) <= set(source["nodes"])
                and (candidate == key or candidate == key[:80] + "-" +
                     digest(sorted(profile["resources"]["nodes"]))[:12])
            ]
            if len(keys) > 1:
                alternatives = [configuration["profiles"].pop(candidate) for candidate in keys]
                configuration["profiles"][key] = combine_profiles(
                    source["label"], alternatives, gres=source["gres"]
                )
        target_revision = digest(configuration)
        previous = current_revision(root)
        active = activation(root)
        same_build = (
            active.get("revision") == saved["revision"]
            and active.get("built_revision") == digest(saved["configuration"])
            and active.get("configuration_revision") == previous
        )
        require(
            previous in {saved["configuration_revision"], target_revision}
            or same_build,
            "The installed settings changed. Rebuild before applying.",
        )
        missing = idle(root)
        # One activation verifies shared files once across equivalent aliases.
        # This cache lasts only for this operation; every worker still checks its pins.
        verified = set()
        for profile in saved["configuration"]["profiles"].values():
            if (
                profile["executor"] == "local"
                or profile["runtime"].get("installation") != "deployed"
            ):
                preflight_runtime(profile, verified)
        # Older services do not hold controller-service.lock. Heartbeat age is
        # not retirement proof: an idle or paused process can still resume.
        identity = legacy_controller(root)
        if identity is not None:
            from .processes import host_identity, same_process

            require(
                identity.get("host") == host_identity()["host"],
                "Apply settings on the previous controller's server after stopping it: "
                + str(identity.get("host", "unknown")),
            )
            require(
                not same_process(identity),
                "Stop the existing HStream controller service on the main server before applying. A stale heartbeat does not mean the process stopped.",
            )
        if previous is not None and previous != target_revision:
            config_path = root / "config.json"
            if previous.startswith("damaged-"):
                preserve(config_path, read_bytes(config_path))
            else:
                backup = root / ("config-before-" + previous + ".json")
                if not backup.exists():
                    write_json(backup, read_json(config_path), exclusive=True)
        registry.archive_missing(missing)
        # Readiness must come from the service that starts after activation,
        # even if we rebuilt exactly the same settings.
        (root / "heartbeat.json").unlink(missing_ok=True)
        write_json(root / "config.json", configuration)
        write_json(root / "web-profiles.json", web_profiles(configuration))
        write_json(
            root / "setup-active.json",
            {
                "controller_host": socket.gethostname(),
                "revision": saved["revision"],
                "configuration_revision": current_revision(root),
                "built_revision": digest(saved["configuration"]),
            },
        )
    return {
        "applied": True,
        "message": "Cluster settings saved. Start the controller on the main server to use them.",
    }


def service_content(root, launcher, host):
    # systemd uses percent specifiers even inside quoted arguments.
    def quote(value):
        return (
            '"'
            + str(value)
            .replace("\\", "\\\\")
            .replace('"', '\\"')
            .replace("%", "%%")
            .replace("$", "$$")
            + '"'
        )

    condition = "ConditionHost=" + host + "\n" if host else ""
    return (
        "# HStream registry: " + json.dumps(str(root)) + "\n"
        "[Unit]\nDescription=HStream experiment controller\nAfter=network-online.target\n"
        + condition
        + "\n[Service]\n"
        "Type=simple\nUMask=0077\nKillMode=process\nRestart=on-failure\nExecStart="
        + quote(launcher)
        + " serve --registry "
        + quote(root)
        + "\nWorkingDirectory="
        + str(launcher.parent).replace("%", "%%")
        + "\n\n[Install]\nWantedBy=default.target\n"
    ).encode()


def managed_unit(root, path):
    # An old deployment path may no longer exist. Match the full generated
    # unit without executing or resolving anything named in it.
    previous = read_bytes(path)
    host = re.search(rb"^ConditionHost=([A-Za-z0-9_.-]+)$", previous, re.MULTILINE)
    directory = re.search(rb"^WorkingDirectory=(/[^\n]*)$", previous, re.MULTILINE)
    require(
        directory
        and previous
        == service_content(
            root,
            Path(directory[1].decode().replace("%%", "%")) / "hstream-workflow",
            host[1].decode() if host else None,
        ),
        "The controller service has local changes. Check " + str(path),
    )
    return previous


def start_service(root, timeout):
    from .dispatch import installed_launcher

    require(
        (root / "setup-active.json").exists(),
        "This setup has not been applied yet. First Save and build registry, test each computer, and Apply tested settings. Then Start controller.",
    )
    active = read_json(root / "setup-active.json")
    require(
        active["configuration_revision"] == current_revision(root),
        "Apply tested settings before starting the managed controller",
    )
    host = socket.gethostname()
    require(
        active.get("controller_host") == host
        and re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9_.-]*", host),
        "Apply the tested settings on this main server before starting the controller.",
    )
    launcher = installed_launcher(load_config(root))
    unit = "hstream-workflow-" + digest(str(root))[:16] + ".service"
    directory = private_directory(Path.home() / ".config/systemd/user", create=True)
    content = service_content(root, launcher, host)
    path = directory / unit
    if path.exists():
        previous = managed_unit(root, path)
        if previous != content:
            # A deleted registry can leave its old enabled unit in the shared home.
            publish_file(path, content, 0o600, replace=previous)
    else:
        publish_file(path, content, 0o600)
    run_readonly(["systemctl", "--user", "daemon-reload"], timeout)
    run_readonly(["systemctl", "--user", "enable", "--now", unit], timeout)
    return {
        "service": unit,
        "message": "Controller started. Check installed setup to verify its heartbeat. For operation after logout, enable user lingering on the main server.",
    }


def stop_service(root, timeout):
    from .state import Registry

    with Registry(root).lock():
        idle(root)
        unit = "hstream-workflow-" + digest(str(root))[:16] + ".service"
        managed = Path.home() / ".config/systemd/user" / unit
        if managed.exists():
            previous = managed_unit(root, managed)
            run_readonly(["systemctl", "--user", "disable", "--now", unit], timeout)
            require(
                read_bytes(managed) == previous,
                "The controller service changed during setup.",
            )
            managed.unlink()
        # The existing system service is outside this editor's ownership. Show
        # the exact action rather than replacing an administrator's unit.
    return {
        "message": "Managed controller stopped. If the older system service still uses this registry, run sudo systemctl stop hstream-workflow-controller on the main server after its jobs finish. Apply settings, then Start controller."
    }


def execute(request):
    root = private_directory(absolute(request["registry"], "Settings folder"))
    # A second browser or desktop may use the same registry. Keep generation
    # changes, test admission and activation in one order across those clients.
    with locked(root / "setup-execution.lock"):
        return execute_locked(root, request)


def execute_locked(root, request):
    action = request["action"]
    if action in {"build", "start-test", "activate"}:
        require(
            validate_draft(request["draft"]) == SetupStore(root).read()["draft"],
            "Saved setup choices changed before the server received this action",
        )
    if action == "build":
        from .setup_runtime import prepare
        from .setup_storage import recovered

        store = SetupStore(root).read()
        require(
            recovered(root) == store,
            "This setup moved while preparing. Recover the saved setup and try Prepare computers again.",
        )
        require(
            store["revision"] == request["revision"],
            "Setup choices changed. Recover the saved setup before building again.",
        )
        if previous_build(root) is not None:
            status = qualification_status(root, tick=False)
            require(
                all(row.get("finished", True) for row in status["tests"]),
                "Resume or stop the previous test before rebuilding",
            )
        parallel = request["defaults"]["max_parallel"]
        positive(parallel, "Runtime preparation parallelism", 256)
        draft, prepared, messages = prepare(
            root, store["draft"], request["timeout_seconds"], parallel
        )
        result = build(root, request, prepared=prepared, repaired_draft=draft)
        result["message"] = "\n".join(
            [
                *messages,
                "Installed HStream programs and shared settings are ready on every selected computer.",
                result["message"],
            ]
        )
    elif action == "start-test":
        _, saved = generation(root)
        require_current_setup(saved)
        check_scheduler(request["timeout_seconds"])
        result = start_test(root, request)
    elif action == "test-status":
        result = qualification_status(
            root, tick=request.get("tick", True), program=request.get("program") is True
        )
    elif action == "cancel-test":
        _, saved = generation(root)
        for test in saved["tests"].values():
            controller, status, rejection = restore_test(test)
            if rejection is None and not status["owner_released"]:
                controller.cancel(test["workflow"], status["epoch"])
        result = qualification_status(root, tick=True)
    elif action == "activate":
        result = activate(root)
    elif action == "start-service":
        result = start_service(root, request["timeout_seconds"])
    elif action == "stop-service":
        result = stop_service(root, request["timeout_seconds"])
    else:
        raise ValueError("Unknown setup execution step")
    return {**result, "challenge": request["challenge"]}


def check_scheduler(timeout):
    """Fail before recording submission intent when this is not a usable client."""
    config = run_readonly(["scontrol", "show", "config"], timeout)
    cluster = re.search(
        r"^ClusterName\s*=\s*([A-Za-z0-9_.-]+)\s*$", config, re.MULTILINE
    )
    require(cluster is not None, "Slurm did not report a cluster name")
    require(
        re.search(r"^ProctrackType\s*=\s*proctrack/cgroup\s*$", config, re.MULTILINE)
        and re.search(r"^TaskPlugin\s*=.*task/cgroup", config, re.MULTILINE),
        "Slurm needs proctrack/cgroup and task/cgroup before tests can run",
    )
    try:
        run_readonly(
            ["squeue", "--noheader", "--format=%i", "--clusters=" + cluster.group(1)],
            timeout,
        )
        run_readonly(
            [
                "sacct",
                "--noheader",
                "--allocations",
                "--starttime=now",
                "--format=JobID",
                "--clusters=" + cluster.group(1),
            ],
            timeout,
        )
    except ValueError as error:
        raise ValueError(
            "This server cannot query the Slurm cluster. Choose the main submission server or repair its Slurm client connection before starting a test. "
            + str(error)
        ) from error
