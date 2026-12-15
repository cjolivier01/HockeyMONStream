"""Real local subprocesses exercise controller/worker crash and ownership boundaries."""

import copy
import hashlib
import json
import os
import pwd
import shutil
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from pathlib import Path
from unittest.mock import patch
from uuid import uuid4

from hstream_workflow import executor
from hstream_workflow.controller import Controller, SubmissionRejected
from hstream_workflow.files import file_digest, locked, read_json, write_json
from hstream_workflow.profiles import controller_files
from hstream_workflow.schema import WorkflowError, digest

TASK = r"""
import argparse, hashlib, json, os, subprocess, sys, time
from pathlib import Path
p=argparse.ArgumentParser(); p.add_argument('--admission'); p.add_argument('--request', required=True)
a=p.parse_args(); r=json.loads(Path(a.request).read_text()); game=Path(r['game']); owner=game/'_hockeymon/test-owner.json'
owner.parent.mkdir(parents=True,exist_ok=True)
old=json.loads(owner.read_text()) if owner.exists() else None
if a.admission:
 if a.admission=='acquire':
  if old and old['token'] != r['token']:
   print(json.dumps({'error':'Another game operation owns this recording','code':'conflict'})); sys.exit(2)
  old=old or {'token':r['token'],'kind':r['kind'],'id':r['id'],'revision':1,'workflow_directory':r['workflow_directory']}
  owner.write_text(json.dumps(old))
  if (game/'hold-acquire').exists():
   (game/'acquire-ready').write_text(str(os.getpid()))
   until=time.monotonic()+10
   while not (game/'release-acquire').exists() and time.monotonic()<until: time.sleep(.01)
 elif a.admission=='cancel':
  old['cancel_requested']=True; old['revision']+=1; owner.write_text(json.dumps(old))
 elif a.admission=='release':
  assert old['token']==r['token'] and old['revision']==r['revision'] and r['stopped_and_clean']
  if (game/'hold-release').exists():
   (game/'release-ready').write_text(str(os.getpid()))
   until=time.monotonic()+10
   while not (game/'release-release').exists() and time.monotonic()<until: time.sleep(.01)
  owner.unlink(); old=None
 elif a.admission in {'adopt','adopt-selection','adoption-status'}:
  action=r.get('adoption',a.admission)
  record=game/('_hockeymon/test-'+action+'.json')
  exact={k:r[k] for k in ('workflow_id','attempt_id','catalog_key','workspace')}
  if a.admission=='adoption-status':
   accepted=json.loads(record.read_text()) if record.exists() else None
   assert accepted is None or accepted==exact, 'A different result was already adopted'
   print(json.dumps({'adopted':accepted is not None})); sys.exit(0)
  if record.exists(): assert json.loads(record.read_text())==exact, 'A different result was already adopted'
  else: record.write_text(json.dumps(exact))
  if (game/'hold-adopt').exists():
   (game/'adopt-ready').write_text(str(os.getpid()))
   until=time.monotonic()+10
   while not (game/'release-adopt').exists() and time.monotonic()<until: time.sleep(.01)
 print(json.dumps({'owner':old})); sys.exit(0)
root=Path(r['root']); inputs=r['inputs']
if inputs.get('detached'):
 child=subprocess.Popen([sys.executable,'-c','import os,time; os.setsid(); time.sleep(120)'])
 (root/'detached.pid').write_text(str(child.pid))
time.sleep(inputs.get('delay',0))
if inputs.get('fail'): print(inputs.get('failure_message','fixture solver failed'),flush=True); sys.exit(9)
output=root/'output.txt'; output.write_text(r['stage_id'])
result={key:r[key] for key in ('workflow_id','plan_digest','stage_id','attempt_id')}
result.update(schema=1,status='unavailable' if inputs.get('unavailable') else 'succeeded',outputs={'workspace':str(output)},message='fixture completed',artifacts=[{'identity_schema':2,'storage_namespace':r['runtime']['storage_namespace'],'path':'output.txt','kind':'data','size':output.stat().st_size,'sha256':hashlib.sha256(output.read_bytes()).hexdigest()}])
if inputs.get('catalog_key'): result['outputs'].update(catalog_key=inputs['catalog_key'],adoption=inputs.get('adoption','complete'))
Path(r['result_path']).write_text(json.dumps(result))
"""


class ControllerTest(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(
            prefix="hstream-workflow-controller-"
        )
        self.root = Path(self.temporary.name)
        self.game = self.root / "game"
        self.game.mkdir(mode=0o700)
        self.registry = self.root / "registry"
        self.registry.mkdir(mode=0o700)
        self.task = self.root / "task.py"
        self.task.write_text(TASK)
        python = str(Path(sys.executable).resolve())
        workspace = Path(__file__).resolve().parents[1]
        built = (
            workspace
            / "bazel-bin/src/apps/hstream-runtime-worker/hstream-runtime-worker"
        )
        runfiles = Path(os.environ.get("TEST_SRCDIR", workspace)) / os.environ.get(
            "TEST_WORKSPACE", ""
        )
        packaged = runfiles / "src/apps/hstream-runtime-worker/hstream-runtime-worker"
        worker = str(
            Path(
                os.environ.get(
                    "HSTREAM_RUNTIME_WORKER",
                    str(packaged if packaged.is_file() else built),
                )
            ).resolve()
        )
        if not Path(worker).is_file():
            self.fail("Build hstream-runtime-worker or set HSTREAM_RUNTIME_WORKER")
        self.profile = {
            "executor": "local",
            "pool": "cpu",
            "task_command": [python, str(self.task)],
            "runtime": {
                "worker": worker,
                "files": {
                    path: hashlib.sha256(Path(path).read_bytes()).hexdigest()
                    for path in (
                        python,
                        worker,
                        str(self.task),
                        *map(str, controller_files()),
                    )
                },
                "storage_namespace": "fixture",
                "backend": "cpu",
                "architecture": os.uname().machine,
            },
            "capabilities": ["solve"],
            "resources": {
                "gpus": 0,
                "cpus": 1,
                "memory_mb": 128,
                "time_seconds": 30,
                "partition": "",
                "gres": "",
                "nodes": [],
                "constraint": "",
                "account": "",
                "qos": "",
                "devices": [],
            },
            "limits": {"concurrency": 2, "per_user": 2},
            "qualified_nodes": {},
        }
        defaults = {
            "max_parallel": 2,
            "poll_interval_ms": 10,
            "command_timeout_seconds": 5,
            "shutdown_timeout_seconds": 1,
            "observer_timeout_seconds": 60,
        }
        write_json(
            self.registry / "config.json",
            {
                "schema": 1,
                "defaults": defaults,
                "profiles": {"cpu": self.profile},
                "admission_profile": "cpu",
                "allowed_game_roots": [str(self.root)],
                "observer_registry": None,
            },
        )
        self.controller = Controller(self.registry)
        self.plan = {
            "schema": 1,
            "workflow_id": str(uuid4()),
            "kind": "stitching-experiments",
            "source_identity": {"game_directory": str(self.game)},
            "configuration_digest": "1" * 64,
            "runtime_identity": {"revision": "fixture"},
            "profiles": {"cpu": self.profile},
            "limits": {"max_parallel": 2},
            "stages": [self.stage("a"), self.stage("b")],
        }

    def tearDown(self):
        # Every admitted fixture is cancelled/reconciled before removing its files.
        for entry in self.controller.registry.read()["workflows"].values():
            plan = read_json(Path(entry["directory"]) / "plan.json")
            state = self.controller.status(plan["workflow_id"])
            if state["state"] not in {"succeeded", "failed", "cancelled"}:
                self.controller.cancel(plan["workflow_id"])
                self.wait(plan["workflow_id"])
        self.temporary.cleanup()

    @staticmethod
    def stage(key, dependencies=None, **inputs):
        return {
            "id": key,
            "kind": "solve",
            "label": key,
            "candidate_id": key,
            "dependencies": dependencies or [],
            "inputs": inputs,
            "profile_id": "cpu",
        }

    def wait(self, workflow_id=None):
        workflow_id = workflow_id or self.plan["workflow_id"]
        deadline = time.monotonic() + 20
        while time.monotonic() < deadline:
            self.controller.tick(workflow_id)
            value = self.controller.status(workflow_id)
            if value["state"] in {"succeeded", "failed", "cancelled"}:
                return value
            time.sleep(0.02)
        self.fail(json.dumps(value))

    def configure_program_profile(self, *, preview=False):
        profile = copy.deepcopy(self.profile)
        profile.update(
            executor="slurm",
            pool="gpu",
            label="Test computers",
            capabilities=(
                ["program-render", "program-watch"] if preview else ["program-render"]
            ),
        )
        profile["resources"].update(
            partition="test", gres="gpu:1", nodes=["test-node"], gpus=1
        )
        profile["qualified_nodes"] = {
            "test-node": {
                "runtime_identity": profile["runtime"],
                "capabilities": profile["capabilities"],
            }
        }
        config = read_json(self.registry / "config.json")
        config["profiles"]["gpu"] = profile
        write_json(self.registry / "config.json", config)
        self.controller = Controller(self.registry)

    def test_program_submission_reconnects_and_respects_the_game_owner(self):
        from hstream_workflow import program

        self.configure_program_profile()
        state = self.game / "_hockeymon"
        state.mkdir(mode=0o700)
        (state / "config.yaml").write_text("game: {}\n")
        request = {
            "id": str(uuid4()),
            "watch": False,
            "profile": "gpu",
            "user_config_snapshot": {"schema": 1, "source_path": "", "values": {}},
            "settings_sha256": hashlib.sha256(b"game: {}\n").hexdigest(),
        }
        stale = str(uuid4())
        stale_entry = {
            "kind": "program-render",
            "submitted_ns": 1,
            "game": str(self.game),
            "directory": str(state / "workflows" / stale),
            "plan_digest": "a" * 64,
        }
        registry = self.controller.registry
        with registry.lock():
            ledger = registry.read()
            ledger["workflows"][stale] = stale_entry
            registry.write(ledger)
        with patch.object(
            program,
            "inspect_registry",
            return_value={"ready": True, "checks": [{"message": "Ready"}]},
        ):
            self.assertIsNone(program.options(self.controller, self.game)["active"])
            self.assertEqual(program.status(self.controller, self.game, None), {})
            self.assertFalse(registry.history_path(stale).exists())
            self.assertIn(stale, registry.read()["workflows"])
            with self.assertRaisesRegex(ValueError, "preview is unavailable"):
                program.submit(self.controller, self.game, {**request, "watch": True})
            request.update(
                output_work_dir=str(self.game.parent / "scratch"),
                gpu_memory_profile="low",
            )
            result = program.submit(self.controller, self.game, request)
            directory, _ = self.controller.registry.lookup(request["id"])
            inputs = read_json(directory / "plan.json")["stages"][0]["inputs"]
            self.assertEqual(inputs["gpu_memory_profile"], "low")
            self.assertEqual(inputs["output_work_dir"], request["output_work_dir"])
            self.assertEqual(read_json(registry.history_path(stale)), stale_entry)
            self.assertNotIn(stale, registry.read()["workflows"])
            self.assertEqual(
                program.status(self.controller, self.game, stale),
                {"archived": True, "workflow_id": stale},
            )
            moved = self.game.with_name("renamed-game")
            self.game.rename(moved)
            try:
                self.assertEqual(
                    program.status(self.controller, self.game, stale),
                    {"archived": True, "workflow_id": stale},
                )
                with self.assertRaisesRegex(WorkflowError, "Wrong Program job"):
                    program.status(self.controller, moved, stale)
            finally:
                moved.rename(self.game)
            # A newer released job must not hide this older, active workflow.
            newer = str(uuid4())
            directory = state / "workflows" / newer
            directory.mkdir(mode=0o700)
            write_json(
                directory / "owner.json", {"workflow_id": newer, "released": True}
            )
            with registry.lock():
                ledger = registry.read()
                ledger["workflows"][newer] = {
                    **stale_entry,
                    "directory": str(directory),
                    "submitted_ns": ledger["workflows"][request["id"]]["submitted_ns"]
                    + 1,
                }
                registry.write(ledger)
            self.assertEqual(result["workflow_id"], request["id"])
            self.assertEqual(
                program.status(Controller(self.registry), self.game, None), result
            )
            self.assertEqual(
                program.options(self.controller, self.game)["active"], result
            )
            with self.assertRaisesRegex(ValueError, "already owns"):
                program.submit(
                    self.controller, self.game, {**request, "id": str(uuid4())}
                )
            self.assertTrue(
                program.status(self.controller, self.game, str(uuid4()))["absent"]
            )
            (state / "config.yaml").write_text("game: changed\n")
            with self.assertRaisesRegex(ValueError, "settings changed"):
                program.submit(self.controller, self.game, request)
        self.controller.cancel(request["id"])
        self.assertTrue(self.wait(request["id"])["owner_released"])

    def test_program_status_reads_only_its_attempts_pipeline_log(self):
        from hstream_workflow import graph, program

        self.configure_program_profile(preview=True)
        for watch in (True, False):
            with self.subTest(watch=watch):
                game = self.root / ("watched" if watch else "file-only")
                state_dir = game / "_hockeymon"
                state_dir.mkdir(mode=0o700, parents=True)
                (state_dir / "config.yaml").write_bytes(b"{}")
                workflow, attempt = str(uuid4()), str(uuid4())
                request = {
                    "id": workflow,
                    "watch": watch,
                    "profile": "gpu",
                    "settings_sha256": hashlib.sha256(b"{}").hexdigest(),
                    "user_config_snapshot": {
                        "schema": 1,
                        "source_path": "",
                        "values": {},
                    },
                }
                with patch.object(
                    program,
                    "inspect_registry",
                    return_value={"ready": True, "checks": [{"message": "Ready"}]},
                ):
                    queued = program.submit(self.controller, game, request)
                self.assertIs(queued["watch"], watch)
                self.assertNotIn(
                    "runtime_log",
                    program.status(self.controller, game, None, include_log=True),
                )
                directory, _ = self.controller.registry.lookup(workflow)
                plan, state = (
                    read_json(directory / name) for name in ("plan.json", "state.json")
                )
                state = graph.begin_attempt(
                    plan, state, "render", attempt, "a" * 64, "slurm"
                )
                state = graph.update_attempt(plan, state, "render", attempt, "running")
                write_json(directory / "state.json", state)
                root = directory / "attempts" / attempt
                root.mkdir(parents=True, mode=0o700)
                (root / "task.log").write_text("Launcher output only\n")
                self.assertNotIn(
                    "runtime_log",
                    program.status(self.controller, game, workflow, include_log=True),
                )
                log = root / "pipeline.log"
                log.write_bytes(b"old-start" + b"x" * 70000 + b"\n**PERF: 30 FPS\n")
                expected = {
                    "source": f"{attempt}:{log.stat().st_dev:x}:{log.stat().st_ino:x}",
                    "start": str(log.stat().st_size - 65536),
                    "end": str(log.stat().st_size),
                    "text": log.read_bytes()[-65536:].decode(),
                }
                for lookup in (None, workflow):
                    current = program.status(
                        self.controller, game, lookup, include_log=True
                    )
                    self.assertIs(current["watch"], watch)
                    self.assertEqual(current["runtime_log"], expected)
                    self.assertNotIn(
                        "runtime_log", program.status(self.controller, game, lookup)
                    )
                log.unlink()
                (root / "task.log").write_text(
                    "Encoding job; log: " + str(root / "task.log") + "\n"
                )
                self.assertNotIn(
                    "runtime_log",
                    program.status(self.controller, game, workflow, include_log=True),
                )
                old = (
                    self.root
                    / "scratch"
                    / game.name
                    / "runs"
                    / workflow
                    / "pipeline.log"
                )
                old.parent.mkdir(parents=True, mode=0o700)
                old.write_text("Existing compute log\n")
                (root / "task.log").write_text("Encoding job; log: " + str(old) + "\n")
                self.assertNotIn(
                    "runtime_log",
                    program.status(self.controller, game, workflow, include_log=True),
                )
                info = old.parent.stat()
                binding = {
                    "schema": 1,
                    "id": workflow,
                    "game_id": game.name,
                    "game_dir": str(game),
                    "work": str(old.parent),
                    "state": "admitted",
                    "work_identity": {
                        "device": info.st_dev,
                        "inode": info.st_ino,
                        "directory": True,
                    },
                }
                receipt = state_dir / ("hstream-job-" + workflow + ".yaml")
                write_json(receipt, binding)
                (root / "task.log").write_text("Launcher marker has rotated away\n")
                self.assertEqual(
                    program.status(self.controller, game, workflow, include_log=True)[
                        "runtime_log"
                    ],
                    {
                        "source": f"{attempt}:{old.stat().st_dev:x}:{old.stat().st_ino:x}",
                        "start": "0",
                        "end": str(old.stat().st_size),
                        "text": old.read_text(),
                    },
                )
                binding["work_identity"]["device"] += 1
                write_json(receipt, binding)
                self.assertNotIn(
                    "runtime_log",
                    program.status(self.controller, game, workflow, include_log=True),
                )
                write_json(old.parent / "run.yaml", dict(binding, state="running"))
                self.assertEqual(
                    program.status(self.controller, game, workflow, include_log=True)[
                        "runtime_log"
                    ]["text"],
                    old.read_text(),
                )
                write_json(
                    old.parent / "run.yaml",
                    dict(binding, id=str(uuid4()), state="running"),
                )
                self.assertNotIn(
                    "runtime_log",
                    program.status(self.controller, game, workflow, include_log=True),
                )
                log.symlink_to(old)
                self.assertNotIn(
                    "runtime_log",
                    program.status(self.controller, game, workflow, include_log=True),
                )
                log.unlink()
                capture = root / "task.log"
                capture.write_text("Last GPU line\n")
                (root / "program-runtime.log").symlink_to("task.log")
                cursor = root / "worker/tasks" / attempt.replace("-", "") / "log.json"
                cursor.parent.mkdir(parents=True, mode=0o700)
                write_json(
                    cursor,
                    {"generation": 3, "inode": str(capture.stat().st_ino), "end": 4},
                )
                first = program.status(
                    self.controller, game, workflow, include_log=True
                )["runtime_log"]
                self.assertEqual(
                    (first["start"], first["end"], first["text"]), ("0", "4", "Last")
                )
                write_json(
                    cursor,
                    {
                        "generation": 3,
                        "inode": str(capture.stat().st_ino),
                        "end": capture.stat().st_size,
                    },
                )
                state = graph.update_attempt(
                    plan,
                    state,
                    "render",
                    attempt,
                    "succeeded",
                    {
                        "stopped": True,
                        "cleanup_complete": True,
                        "verified": True,
                        "outputs": {},
                    },
                )
                write_json(directory / "state.json", state)
                terminal = program.status(
                    self.controller, game, workflow, include_log=True
                )
                self.assertEqual(terminal["state"], "succeeded")
                self.assertIs(terminal["watch"], watch)
                self.assertEqual(
                    terminal["runtime_log"],
                    {
                        "source": first["source"],
                        "start": "0",
                        "end": str(capture.stat().st_size),
                        "text": "Last GPU line\n",
                    },
                )

                previous = root / "task.log.1"
                failure = b"Pipeline failed to open the archive sink\n"
                previous.write_bytes(failure.rjust(128, b"."))
                capture.write_bytes(b"Stop complete\n")
                write_json(
                    cursor,
                    {
                        "stream": "a" * 32,
                        "generation": 1,
                        "segment_bytes": 128,
                        "inode": str(capture.stat().st_ino),
                        "previous_inode": str(previous.stat().st_ino),
                        "end": capture.stat().st_size,
                    },
                )
                reopened = program.status(
                    Controller(self.registry), game, None, include_log=True
                )["runtime_log"]
                self.assertEqual(
                    reopened["text"].encode(),
                    previous.read_bytes() + capture.read_bytes(),
                )
                self.assertEqual(
                    (reopened["start"], reopened["end"]),
                    ("0", str(128 + capture.stat().st_size)),
                )

    def test_unavailable_history_is_retained_and_cannot_run_after_restore(self):
        from hstream_workflow import setup_execution

        plan, registry = self.plan, self.controller.registry
        workflow = plan["workflow_id"]
        self.controller.register(plan, self.game, defer_admission=True)
        directory, entry = registry.lookup(workflow)
        moved = self.root / "offline"
        directory.rename(moved)
        with registry.lock():
            self.assertEqual(setup_execution.idle(self.registry), [workflow])
            registry.archive_missing([workflow])
        self.assertEqual(read_json(registry.history_path(workflow)), entry)
        self.assertFalse(directory.exists())
        moved.rename(directory)
        self.assertEqual(self.controller.tick_all(), [])
        with self.assertRaisesRegex(WorkflowError, "was archived"):
            self.controller.register(plan, self.game)
        with self.assertRaisesRegex(WorkflowError, "was archived"):
            self.controller.tick(workflow)
        with self.assertRaisesRegex(WorkflowError, "unregistered"):
            registry.reserve(
                workflow, "test", str(uuid4()), "cpu", self.profile, "a" * 64
            )
        self.assertFalse((self.game / "_hockeymon/test-owner.json").exists())
        self.assertEqual(registry.read()["reservations"], {})

    def test_program_first_use_requires_an_absent_configuration(self):
        launcher = str(Path(__file__).parent / "hstream-workflow")

        def options():
            result = subprocess.run(
                [
                    sys.executable,
                    launcher,
                    "program-options",
                    "--registry",
                    str(self.registry),
                    "--game-dir",
                    str(self.game),
                ],
                capture_output=True,
                text=True,
                timeout=10,
            )
            self.assertNotEqual(result.returncode, 0)
            return json.loads(result.stderr)

        config = self.registry / "config.json"
        config.write_text("{")
        self.assertNotIn("setup_required", options())
        config.unlink()
        self.assertIs(options()["setup_required"], True)

    def test_setup_classifies_an_unrunnable_deferred_job_as_history(self):
        from hstream_workflow import setup_execution

        registry = self.controller.registry
        workflow = self.plan["workflow_id"]
        self.controller.register(self.plan, self.game, defer_admission=True)
        directory, _ = registry.lookup(workflow)
        with self.assertRaisesRegex(WorkflowError, workflow):
            setup_execution.idle(self.registry)
        for name in ("state.json", "plan.json", "owner.json"):
            path = directory / name
            moved = directory / ("saved-" + name)
            path.rename(moved)
            self.assertEqual(setup_execution.idle(self.registry), [workflow])
            moved.rename(path)

        state = read_json(directory / "state.json")
        write_json(directory / "state.json", {**state, "nodes": {}})
        with self.assertRaisesRegex(WorkflowError, "Invalid saved state"):
            setup_execution.idle(self.registry)
        (directory / "plan.json").unlink()
        with registry.lock():
            missing = setup_execution.idle(self.registry)
            self.assertEqual(missing, [workflow])
            registry.archive_missing(missing)

    def test_late_cancel_and_terminal_release_cannot_mutate_an_archived_claim(self):
        from hstream_workflow import setup_execution

        registry = self.controller.registry
        workflow = self.plan["workflow_id"]
        self.controller.register(self.plan, self.game)
        self.controller.cancel(workflow)
        directory, entry = registry.lookup(workflow)
        claim = self.game / "_hockeymon/test-owner.json"
        before = read_json(claim)
        self.assertTrue(before["cancel_requested"])

        def previous_lookup(_):
            moved = self.root / "temporarily-offline"
            directory.rename(moved)
            try:
                with registry.lock():
                    registry.archive_missing(setup_execution.idle(self.registry))
            finally:
                moved.rename(directory)
            return directory, entry

        with patch.object(registry, "lookup", side_effect=previous_lookup):
            with self.assertRaisesRegex(WorkflowError, "no longer scheduled"):
                self.controller.tick(workflow)
        for action in ("cancel", "release"):
            with self.assertRaisesRegex(WorkflowError, "no longer scheduled"):
                self.controller._native(directory, action, {"game": str(self.game)})
        self.assertEqual(read_json(claim), before)
        self.assertEqual(self.controller.tick_all(), [])

    def test_archiving_cannot_cross_a_native_acquire_or_an_old_lookup(self):
        from hstream_workflow import setup_execution

        registry, plan = self.controller.registry, self.plan
        workflow = plan["workflow_id"]
        self.controller.register(plan, self.game, defer_admission=True)
        directory, _ = registry.lookup(workflow)
        offline = self.root / "offline"
        (self.game / "hold-acquire").touch()
        errors = []

        def tick():
            try:
                self.controller.tick(workflow)
            except Exception as error:
                errors.append(error)

        thread = threading.Thread(target=tick)
        thread.start()
        try:
            deadline = time.monotonic() + 5
            while not (self.game / "acquire-ready").exists():
                self.assertLess(time.monotonic(), deadline)
                time.sleep(0.01)
            directory.rename(offline)
            with registry.lock():
                missing = setup_execution.idle(self.registry)
                self.assertEqual(missing, [workflow])
                with self.assertRaisesRegex(
                    ValueError, "ownership change is in progress"
                ):
                    registry.archive_missing(missing)
                self.assertIn(workflow, registry.read()["workflows"])
                self.assertFalse(registry.history_path(workflow).exists())
            offline.rename(directory)
        finally:
            if offline.exists():
                offline.rename(directory)
            (self.game / "release-acquire").touch()
            thread.join(10)
        self.assertFalse(thread.is_alive())
        self.assertFalse(errors, errors)
        self.wait(workflow)
        directory.rename(offline)
        with registry.lock():
            registry.archive_missing([workflow])
        offline.rename(directory)
        owner = read_json(directory / "owner.json")
        owner.update(acquired=False, bound=False, released=False)
        write_json(directory / "owner.json", owner)
        with self.assertRaisesRegex(WorkflowError, "no longer scheduled"), patch.object(
            self.controller, "_native", side_effect=AssertionError("Archived acquire")
        ):
            self.controller._ensure_owner(directory, plan)

    def test_parallel_children_finish_after_controller_recreation(self):
        for stage in self.plan["stages"]:
            stage["inputs"]["delay"] = 0.3
        self.controller.register(self.plan, self.game)
        self.controller.tick(self.plan["workflow_id"])
        self.assertEqual(len(self.controller.registry.read()["reservations"]), 2)
        self.controller = Controller(self.registry)
        result = self.wait()
        self.assertEqual(result["state"], "succeeded")
        self.assertFalse((self.game / "_hockeymon/test-owner.json").exists())
        self.assertEqual(self.controller.registry.read()["reservations"], {})

    def test_cli_submit_returns_durable_status_before_native_admission(self):
        (self.game / "hold-acquire").touch()
        plan = self.root / "plan.json"
        write_json(plan, self.plan)
        command = [
            sys.executable,
            str(Path(__file__).parent / "hstream-workflow"),
            "submit",
            "--registry",
            str(self.registry),
            "--plan",
            str(plan),
        ]
        result = subprocess.run(
            command, capture_output=True, text=True, check=True, timeout=5
        )
        status = json.loads(result.stdout)
        self.assertEqual(status["workflow_id"], self.plan["workflow_id"])
        self.assertFalse(status["owner_released"])
        self.assertTrue(all(not node["attempts"] for node in status["nodes"]))
        directory, _ = self.controller.registry.lookup(self.plan["workflow_id"])
        self.assertEqual(read_json(directory / "plan.json"), self.plan)
        self.assertFalse(read_json(directory / "owner.json")["acquired"])
        self.assertFalse((self.game / "acquire-ready").exists())
        self.assertFalse((self.game / "_hockeymon/test-owner.json").exists())
        self.assertEqual(self.controller.registry.read()["reservations"], {})
        # Reattaching the same sealed request must also remain responsive while
        # the service owns its reconciliation lock.
        with locked(directory / "controller.lock"):
            repeated = subprocess.run(
                command, capture_output=True, text=True, check=True, timeout=5
            )
        self.assertEqual(
            json.loads(repeated.stdout)["workflow_id"], status["workflow_id"]
        )
        (self.game / "release-acquire").touch()
        self.controller = Controller(self.registry)
        self.assertEqual(self.wait()["state"], "succeeded")
        self.assertFalse((self.game / "_hockeymon/test-owner.json").exists())

    def test_deferred_submission_cancelled_before_admission_never_claims_game(self):
        self.controller.register(self.plan, self.game, defer_admission=True)
        native = self.controller._native
        actions = []

        def record_native(directory, action, payload, **kwargs):
            actions.append(action)
            return native(directory, action, payload, **kwargs)

        with patch.object(self.controller, "_native", side_effect=record_native):
            self.controller.cancel(self.plan["workflow_id"], expected_epoch=0)
            result = self.wait()
        self.assertEqual(result["state"], "cancelled")
        self.assertTrue(result["owner_released"])
        self.assertTrue(all(not node["attempts"] for node in result["nodes"]))
        self.assertNotIn("acquire", actions)
        self.assertNotIn("bind", actions)
        self.assertFalse((self.game / "_hockeymon/test-owner.json").exists())
        self.assertEqual(self.controller.registry.read()["reservations"], {})

    def test_deferred_admission_conflict_stays_cancelled_after_owner_releases(self):
        self.controller.register(self.plan, self.game)
        rejected = copy.deepcopy(self.plan)
        rejected["workflow_id"] = str(uuid4())
        self.controller.register(rejected, self.game, defer_admission=True)
        with self.assertRaisesRegex(WorkflowError, "Another game operation"):
            self.controller.tick(rejected["workflow_id"])
        rejected_status = self.controller.status(rejected["workflow_id"])
        self.assertEqual(rejected_status["state"], "cancelled")
        self.assertTrue(rejected_status["owner_released"])
        self.assertIn(
            "Another game operation", rejected_status["controller_error"]["error"]
        )
        self.wait()
        result = self.controller.tick(rejected["workflow_id"])
        self.assertEqual(result["state"], "cancelled")
        self.assertTrue(all(not node["attempts"] for node in result["nodes"]))
        self.assertFalse((self.game / "_hockeymon/test-owner.json").exists())
        # A later released-owner tick clears transient controller failures, but
        # the durable admission rejection remains actionable until retry.
        status = self.controller.status(rejected["workflow_id"])
        self.assertIn("Another game operation", status["controller_error"]["error"])
        self.controller.retry(rejected["workflow_id"], ["a", "b"], expected_epoch=0)
        retried = self.wait(rejected["workflow_id"])
        self.assertEqual(retried["state"], "succeeded")
        self.assertNotIn("controller_error", retried)

    def test_profile_rejection_has_exact_unregistered_submission_identity(self):
        self.controller.config["profiles"]["cpu"]["label"] = "changed"
        with self.assertRaises(SubmissionRejected) as failure:
            self.controller.register(self.plan, self.game)
        self.assertEqual(failure.exception.workflow_id, self.plan["workflow_id"])
        self.assertEqual(self.controller.registry.read()["workflows"], {})
        self.assertFalse((self.game / "_hockeymon/test-owner.json").exists())

    def test_missing_experiment_snapshot_is_rejected_before_admission(self):
        self.profile["capabilities"].append("experiment-solve")
        self.plan["stages"][0]["kind"] = "experiment-solve"
        with self.assertRaisesRegex(SubmissionRejected, "frozen user configuration"):
            self.controller.register(self.plan, self.game)
        self.assertEqual(self.controller.registry.read()["workflows"], {})
        self.assertEqual(self.controller.registry.read()["reservations"], {})
        self.assertFalse((self.game / "_hockeymon").exists())

    def test_legacy_missing_snapshot_does_not_allocate_on_repeated_polls(self):
        self.profile["capabilities"].append("experiment-solve")
        self.controller.config["profiles"]["cpu"]["capabilities"].append(
            "experiment-solve"
        )
        write_json(self.registry / "config.json", self.controller.config)
        self.plan["stages"][0]["kind"] = "experiment-solve"
        # Reproduce a plan accepted by the earlier controller. Admission still
        # fails closed, but cancellation must release it without leaked attempts.
        with patch.object(self.controller, "_user_config_snapshot", return_value={}):
            self.controller.register(self.plan, self.game)
        directory, _ = self.controller.registry.lookup(self.plan["workflow_id"])
        for _ in range(3):
            with self.assertRaisesRegex(WorkflowError, "frozen user configuration"):
                self.controller.tick(self.plan["workflow_id"])
        self.assertFalse((directory / "attempts").exists())
        self.assertEqual(self.controller.registry.read()["reservations"], {})
        self.controller.cancel(self.plan["workflow_id"])
        result = self.wait()
        self.assertEqual(result["state"], "cancelled")
        self.assertTrue(result["owner_released"])

    def test_cancel_reconciles_committed_acquire_with_lost_response(self):
        native = self.controller._native

        def lose_response(directory, action, payload, **kwargs):
            result = native(directory, action, payload, **kwargs)
            if action == "acquire":
                raise OSError("response lost after claim")
            return result

        with patch.object(
            self.controller, "_native", side_effect=lose_response
        ), self.assertRaises(OSError):
            self.controller.register(self.plan, self.game)
        directory, _ = self.controller.registry.lookup(self.plan["workflow_id"])
        self.assertFalse(read_json(directory / "owner.json")["acquired"])
        self.assertTrue((self.game / "_hockeymon/test-owner.json").exists())
        self.controller.cancel(self.plan["workflow_id"], expected_epoch=0)
        result = self.wait()
        self.assertEqual(result["state"], "cancelled")
        self.assertTrue(result["owner_released"])
        self.assertFalse((self.game / "_hockeymon/test-owner.json").exists())
        self.controller.retry(self.plan["workflow_id"], ["a", "b"], expected_epoch=0)
        self.assertEqual(self.wait()["state"], "succeeded")

    def test_cancel_terminal_stages_retires_unreleased_claim_and_keeps_results(self):
        native = self.controller._native

        def lose_release(directory, action, payload, **kwargs):
            if action == "release":
                raise OSError("Release unavailable")
            return native(directory, action, payload, **kwargs)

        self.controller.register(self.plan, self.game)
        with patch.object(self.controller, "_native", side_effect=lose_release):
            deadline = time.monotonic() + 20
            while time.monotonic() < deadline:
                try:
                    self.controller.tick(self.plan["workflow_id"])
                except OSError as error:
                    self.assertEqual(str(error), "Release unavailable")
                    break
                time.sleep(0.02)
        before = self.controller.status(self.plan["workflow_id"])
        self.assertEqual(before["state"], "succeeded")
        self.assertFalse(before["owner_released"])
        directory, _ = self.controller.registry.lookup(self.plan["workflow_id"])
        # Reconstruct an unacknowledged ownership record alongside terminal
        # results: a false acquired flag must never authorize a fresh claim.
        owner = read_json(directory / "owner.json")
        owner.update(acquired=False, bound=False)
        owner.pop("record", None)
        write_json(directory / "owner.json", owner)
        self.assertTrue((self.game / "_hockeymon/test-owner.json").exists())
        actions = []

        def cleanup_only(directory, action, payload, **kwargs):
            actions.append(action)
            self.assertNotIn(action, {"acquire", "bind"})
            return native(directory, action, payload, **kwargs)

        with patch.object(self.controller, "_native", side_effect=cleanup_only):
            self.controller.cancel(self.plan["workflow_id"], expected_epoch=0)
            self.assertTrue((directory / "cancel-intent.json").exists())
            self.controller.tick(self.plan["workflow_id"])
        after = self.controller.status(self.plan["workflow_id"])
        self.assertTrue(after["owner_released"])
        self.assertEqual(after["state"], "succeeded")
        self.assertEqual(before["nodes"], after["nodes"])
        self.assertIn("release", actions)
        self.assertFalse((self.game / "_hockeymon/test-owner.json").exists())
        history = {
            path: path.read_bytes() for path in directory.iterdir() if path.is_file()
        }
        self.controller.cancel(self.plan["workflow_id"], expected_epoch=0)
        self.assertEqual(
            history,
            {path: path.read_bytes() for path in directory.iterdir() if path.is_file()},
        )

    def test_cancel_recovers_a_committed_release_with_a_lost_response(self):
        native = self.controller._native

        def lose_release_reply(directory, action, payload, **kwargs):
            result = native(directory, action, payload, **kwargs)
            if action == "release":
                raise OSError("Release reply lost")
            return result

        self.controller.register(self.plan, self.game)
        with patch.object(self.controller, "_native", side_effect=lose_release_reply):
            deadline = time.monotonic() + 20
            while time.monotonic() < deadline:
                try:
                    self.controller.tick(self.plan["workflow_id"])
                except OSError as error:
                    self.assertEqual(str(error), "Release reply lost")
                    break
                time.sleep(0.02)
            else:
                self.fail("The worker did not reach native release")
        before = self.controller.status(self.plan["workflow_id"])
        self.assertEqual(before["state"], "succeeded")
        self.assertFalse(before["owner_released"])
        self.assertFalse((self.game / "_hockeymon/test-owner.json").exists())
        directory, _ = self.controller.registry.lookup(self.plan["workflow_id"])

        # A different present owner must still stop cancellation/reconciliation.
        with patch.object(
            self.controller,
            "_native",
            return_value={"owner": {"token": "another-owner"}},
        ):
            self.controller.cancel(self.plan["workflow_id"], expected_epoch=0)
            with self.assertRaisesRegex(WorkflowError, "Game owner changed"):
                self.controller.tick(self.plan["workflow_id"])
        self.assertFalse(
            self.controller.status(self.plan["workflow_id"])["owner_released"]
        )

        with patch.object(self.controller, "_native", wraps=native) as control:
            self.controller.cancel(self.plan["workflow_id"], expected_epoch=0)
            # Cancellation itself never promotes absence to successful cleanup.
            self.assertFalse(read_json(directory / "owner.json")["released"])
            self.controller.tick(self.plan["workflow_id"])
        self.assertTrue(
            all(call.args[1] == "inspect" for call in control.call_args_list)
        )
        after = self.controller.status(self.plan["workflow_id"])
        self.assertTrue(after["owner_released"])
        self.assertEqual(after["state"], "succeeded")
        self.assertEqual(before["nodes"], after["nodes"])

    def test_cancel_waits_for_orphaned_native_acquire_helper(self):
        (self.game / "hold-acquire").touch()
        plan = self.root / "plan.json"
        write_json(plan, self.plan)
        parent = subprocess.Popen(
            [
                sys.executable,
                str(Path(__file__).parent / "hstream-workflow"),
                "run",
                "--registry",
                str(self.registry),
                "--plan",
                str(plan),
            ],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
        )
        outcomes, failures = [], []
        thread = None
        try:
            deadline = time.monotonic() + 5
            while (
                not (self.game / "acquire-ready").exists()
                and time.monotonic() < deadline
            ):
                time.sleep(0.01)
            self.assertTrue((self.game / "acquire-ready").exists())
            parent.kill()
            parent.wait(timeout=5)
            entered = threading.Event()

            def cancel():
                entered.set()
                try:
                    outcomes.append(
                        self.controller.cancel(
                            self.plan["workflow_id"], expected_epoch=0
                        )
                    )
                except Exception as exc:  # noqa: BLE001 - retain thread failures
                    failures.append(exc)

            thread = threading.Thread(target=cancel)
            thread.start()
            self.assertTrue(entered.wait(2))
            thread.join(0.1)
            self.assertTrue(
                thread.is_alive(), "Orphan helper lost the native admission barrier"
            )
            directory, _ = self.controller.registry.lookup(self.plan["workflow_id"])
            self.assertFalse((directory / "cancel-intent.json").exists())
        finally:
            (self.game / "release-acquire").touch()
            if parent.poll() is None:
                parent.kill()
                parent.wait(timeout=5)
            if thread is not None:
                thread.join(5)
                self.assertFalse(thread.is_alive())
        self.assertFalse(failures)
        self.assertEqual(len(outcomes), 1)
        result = self.wait()
        self.assertEqual(result["state"], "cancelled")
        self.assertTrue(result["owner_released"])
        self.assertFalse((self.game / "_hockeymon/test-owner.json").exists())

    def test_real_local_fork_rejection_releases_game_and_allows_retry(self):
        self.controller.register(self.plan, self.game)
        script = """
import resource, sys
from hstream_workflow.controller import Controller
controller = Controller(sys.argv[1])
before = resource.getrlimit(resource.RLIMIT_NPROC)
try:
 resource.setrlimit(resource.RLIMIT_NPROC, (0, before[1]))
 controller.tick(sys.argv[2])
finally:
 resource.setrlimit(resource.RLIMIT_NPROC, before)
"""
        if os.geteuid() == 0:
            self.controller.cancel(self.plan["workflow_id"])
            self.wait()
            self.skipTest("Root is exempt from RLIMIT_NPROC")
        subprocess.run(
            [
                sys.executable,
                "-c",
                script,
                str(self.registry),
                self.plan["workflow_id"],
            ],
            check=True,
            env=dict(os.environ, PYTHONPATH=os.pathsep.join(sys.path)),
        )
        self.controller.cancel(self.plan["workflow_id"], expected_epoch=0)
        result = self.wait()
        self.assertEqual(result["state"], "cancelled")
        self.assertTrue(result["owner_released"])
        self.assertEqual(self.controller.registry.read()["reservations"], {})
        self.controller.retry(self.plan["workflow_id"], ["a", "b"], expected_epoch=0)
        self.assertEqual(self.wait()["state"], "succeeded")

    def test_registered_or_unreadable_state_never_claims_nonacceptance(self):
        self.controller.register(self.plan, self.game)
        self.controller.config["profiles"]["cpu"]["label"] = "changed"
        with self.assertRaises(WorkflowError) as failure:
            self.controller.register(self.plan, self.game)
        self.assertNotIsInstance(failure.exception, SubmissionRejected)
        self.controller.config["profiles"]["cpu"].pop("label")
        self.wait()
        fresh = copy.deepcopy(self.plan)
        fresh["workflow_id"] = str(uuid4())
        fresh["profiles"]["cpu"]["label"] = "changed"
        with patch.object(
            self.controller.registry, "read", side_effect=OSError("unavailable")
        ), self.assertRaises(WorkflowError) as failure:
            self.controller.register(fresh, self.game)
        self.assertNotIsInstance(failure.exception, SubmissionRejected)

    def test_cli_classifies_profile_and_configuration_rejection(self):
        plan = self.root / "plan.json"
        write_json(plan, self.plan)
        config = read_json(self.registry / "config.json")
        for invalid_config in (False, True):
            with self.subTest(invalid_config=invalid_config):
                changed = copy.deepcopy(config)
                if invalid_config:
                    changed["defaults"] = {}
                else:
                    changed["profiles"]["cpu"]["label"] = "changed"
                write_json(self.registry / "config.json", changed)
                result = subprocess.run(
                    [
                        sys.executable,
                        str(Path(__file__).parent / "hstream-workflow"),
                        "submit",
                        "--registry",
                        str(self.registry),
                        "--plan",
                        str(plan),
                    ],
                    capture_output=True,
                    text=True,
                    check=False,
                )
                self.assertEqual(result.returncode, 2)
                error = json.loads(result.stderr)
                self.assertEqual(error["submission"], "rejected")
                self.assertEqual(error["workflow_id"], self.plan["workflow_id"])
        write_json(self.registry / "config.json", config)

    def test_failed_sibling_retry_preserves_successful_result(self):
        self.plan["stages"][0]["inputs"]["fail"] = True
        self.controller.register(self.plan, self.game)
        result = self.wait()
        self.assertEqual(
            [node["state"] for node in result["nodes"]], ["failed", "succeeded"]
        )
        self.assertIn(
            "Task log (tail):\nfixture solver failed", result["nodes"][0]["reason"]
        )
        retained = result["nodes"][1]["result"]
        registry = self.controller.registry
        workflow = self.plan["workflow_id"]
        self.controller.retry(workflow, ["a"])
        result = self.wait()
        self.assertEqual(result["nodes"][1]["result"], retained)
        self.assertEqual(len(result["nodes"][0]["attempts"]), 2)
        events = self.controller.events(self.plan["workflow_id"], "a")["events"]
        self.assertEqual({event["epoch"] for event in events}, {0, 1})
        self.assertEqual(
            [event["revision"] for event in events],
            sorted({event["revision"] for event in events}),
        )
        count = len(events)
        self.controller.tick(self.plan["workflow_id"])
        self.assertEqual(
            len(self.controller.events(self.plan["workflow_id"], "a")["events"]), count
        )

    def test_finished_attempts_record_how_long_their_worker_ran(self):
        self.plan["stages"] = [
            self.stage("a", delay=0.3),
            self.stage("b", delay=0.3, fail=True),
            self.stage("c", delay=0.3, catalog_key="c"),
        ]
        self.plan["limits"]["max_parallel"] = 1
        began = time.monotonic()
        self.controller.register(self.plan, self.game)
        result = self.wait()
        ceiling = (time.monotonic() - began) * 1000
        attempts = {node["id"]: node["attempts"][-1] for node in result["nodes"]}
        self.assertEqual(
            {key: attempt["state"] for key, attempt in attempts.items()},
            {"a": "succeeded", "b": "failed", "c": "succeeded"},
        )
        for key, attempt in attempts.items():
            with self.subTest(stage=key):
                elapsed = attempt["details"]["elapsed_ms"]
                # Each fixture task sleeps 300 ms inside its worker, and the
                # three ran one after another within this test's own wait.
                self.assertIs(type(elapsed), int)
                self.assertGreaterEqual(elapsed, 300)
        self.assertLessEqual(
            sum(attempt["details"]["elapsed_ms"] for attempt in attempts.values()),
            ceiling,
        )
        directory, _ = self.controller.registry.lookup(self.plan["workflow_id"])
        root = directory / "attempts" / attempts["c"]["id"]
        self.assertNotIn(
            "elapsed_ms", read_json(root / "adoption-intent.json")["details"]
        )
        self.assertEqual(
            read_json(root / "completion.json")["elapsed_ms"],
            attempts["c"]["details"]["elapsed_ms"],
        )

    def test_worker_without_a_usable_run_time_still_completes(self):
        self.plan["stages"] = [self.stage("a")]
        completion = executor.completion

        def predates(root):
            # Drop the field before the controller first adopts the result, as
            # a worker that never reported it would have left it.
            path = Path(root) / "worker/result.json"
            if path.exists() and not (Path(root) / "completion.json").exists():
                result = read_json(path)
                result.pop("elapsed_ms")
                write_json(path, result)
            return completion(root)

        self.controller.register(self.plan, self.game)
        with patch(
            "hstream_workflow.controller.executor.completion", side_effect=predates
        ):
            result = self.wait()
        self.assertEqual(result["state"], "succeeded")
        attempt = result["nodes"][0]["attempts"][-1]
        self.assertNotIn("elapsed_ms", attempt["details"])
        # The same retired attempt, adopted again with each value a result
        # could carry: only a whole, nonnegative number of milliseconds is kept.
        directory, _ = self.controller.registry.lookup(self.plan["workflow_id"])
        root = directory / "attempts" / attempt["id"]
        for index, (reported, kept) in enumerate(
            (
                (-1, None),
                (1.5, None),
                (True, None),
                ("7", None),
                (None, None),
                (2**53, None),
                (0, 0),
                (2**53 - 1, 2**53 - 1),
            )
        ):
            with self.subTest(reported=reported):
                adopted = self.root / f"adopted-{index}"
                shutil.copytree(root, adopted)
                (adopted / "completion.json").unlink()
                reported_result = read_json(adopted / "worker/result.json")
                write_json(
                    adopted / "worker/result.json",
                    {**reported_result, "elapsed_ms": reported},
                )
                value = executor.completion(adopted)
                self.assertTrue(value["stopped"] and value["cleanup_complete"])
                self.assertEqual(value.get("elapsed_ms"), kept)
                self.assertEqual(Controller._work_time(value).get("elapsed_ms"), kept)

    def test_retry_omits_removed_candidates_from_binding_and_admission(self):
        self.plan["stages"] = [
            self.stage("a", fail=True, catalog_key="a"),
            self.stage("b", fail=True, catalog_key="b"),
        ]
        self.controller.register(self.plan, self.game)
        result = self.wait()
        self.assertEqual(
            [node["state"] for node in result["nodes"]], ["failed", "failed"]
        )
        native = self.controller._native
        bindings = []

        def record_native(directory, action, payload, **kwargs):
            if action == "bind":
                bindings.append(payload["catalog_keys"])
            return native(directory, action, payload, **kwargs)

        with patch.object(self.controller, "_native", side_effect=record_native):
            self.controller.retry(self.plan["workflow_id"], ["a"], 0, ["a"])
        self.assertEqual(bindings, [["a"]])
        result = self.wait()
        self.assertEqual([node["id"] for node in result["nodes"]], ["a"])
        self.assertEqual(len(result["nodes"][0]["attempts"]), 2)
        directory, _ = self.controller.registry.lookup(self.plan["workflow_id"])
        retained = read_json(directory / "state.json")
        self.assertEqual(len(retained["nodes"]["b"]["attempts"]), 1)

    def test_failure_diagnostic_is_bounded_and_keeps_final_native_error(self):
        self.plan["stages"] = [
            self.stage(
                "a",
                fail=True,
                failure_message="x" * 20000
                + "\nHugin artifact changed while being published",
            )
        ]
        self.controller.register(self.plan, self.game)
        result = self.wait()
        self.assertEqual(result["state"], "failed")
        self.assertIn(
            "Hugin artifact changed while being published", result["nodes"][0]["reason"]
        )
        self.assertLess(len(result["nodes"][0]["reason"]), 8192)
        self.assertTrue(result["owner_released"])

    def test_unreadable_failure_log_does_not_hold_verified_cleanup(self):
        self.plan["stages"] = [self.stage("a", fail=True)]
        self.controller.register(self.plan, self.game)
        with patch(
            "hstream_workflow.controller.read_tail",
            side_effect=OSError("Log unavailable"),
        ):
            result = self.wait()
        self.assertEqual(result["state"], "failed")
        self.assertEqual(result["nodes"][0]["reason"], "Native task failed with exit 9")
        self.assertTrue(result["owner_released"])
        self.assertEqual(self.controller.registry.read()["reservations"], {})

    def test_stop_retires_detached_descendant_and_prevents_dependents(self):
        self.plan["stages"] = [
            self.stage("a", delay=10, detached=True),
            self.stage("b", ["a"]),
        ]
        self.controller.register(self.plan, self.game)
        self.controller.tick(self.plan["workflow_id"])
        directory, _ = self.controller.registry.lookup(self.plan["workflow_id"])
        deadline = time.monotonic() + 5
        while (
            not list(directory.glob("attempts/*/detached.pid"))
            and time.monotonic() < deadline
        ):
            time.sleep(0.02)
        pid_path = next(directory.glob("attempts/*/detached.pid"))
        pid = int(pid_path.read_text())
        self.controller.cancel(self.plan["workflow_id"])
        result = self.wait()
        self.assertEqual(result["state"], "cancelled")
        self.assertFalse(Path(f"/proc/{pid}").exists())
        self.assertEqual(result["nodes"][1]["attempts"], [])

    def test_definite_admission_conflict_never_starts_after_owner_releases(self):
        self.controller.register(self.plan, self.game)
        rejected = copy.deepcopy(self.plan)
        rejected["workflow_id"] = str(uuid4())
        with self.assertRaisesRegex(WorkflowError, "Another game operation"):
            self.controller.register(rejected, self.game)
        self.wait()
        result = self.controller.tick(rejected["workflow_id"])
        self.assertEqual(result["state"], "cancelled")
        self.assertTrue(all(not node["attempts"] for node in result["nodes"]))
        self.assertFalse((self.game / "_hockeymon/test-owner.json").exists())

    def test_cancel_and_status_do_not_wait_for_busy_controller(self):
        self.controller.register(self.plan, self.game)
        directory, _ = self.controller.registry.lookup(self.plan["workflow_id"])
        with locked(directory / "controller.lock"):
            started = time.monotonic()
            status = self.controller.cancel(self.plan["workflow_id"], expected_epoch=0)
            self.assertLess(time.monotonic() - started, 2)
            self.assertTrue(status["cancel_requested"])
            self.assertTrue(status["cancellation_pending"])
        result = self.wait()
        self.assertTrue(all(not node["attempts"] for node in result["nodes"]))

    def completed_attempt_before_adoption(self):
        self.plan["stages"] = [self.stage("a")]
        self.controller.register(self.plan, self.game)
        self.controller.tick(self.plan["workflow_id"])
        directory, _ = self.controller.registry.lookup(self.plan["workflow_id"])
        root = next((directory / "attempts").iterdir())
        until = time.monotonic() + 10
        while executor.completion(root) is None and time.monotonic() < until:
            time.sleep(0.02)
        self.assertTrue((root / "completion.json").exists())
        return directory, root

    def test_interrupted_program_publication_retires_after_cancellation(self):
        directory, root = self.completed_attempt_before_adoption()
        state = read_json(directory / "state.json")
        owner = read_json(directory / "owner.json")
        stage = self.plan["stages"][0]
        attempt = state["nodes"][stage["id"]]["attempts"][-1]
        with patch.object(
            self.controller,
            "_native",
            return_value={"pending_publication": "/shared/game/recovery journal.yaml"},
        ):
            evidence = self.controller._program_publication(
                directory, self.plan["workflow_id"], owner, "compute1"
            )
        from hstream_workflow import graph

        saved = self.controller._finish_from_receipt(
            self.plan, graph.cancel(self.plan, state), stage, attempt, evidence
        )
        outcome = saved["nodes"][stage["id"]]
        self.assertEqual(outcome["state"], "cancelled")
        self.assertIn(
            "compute1 with hstream-finalize --manifest '/shared/game/recovery journal.yaml'",
            outcome["reason"],
        )
        self.assertIsNone(outcome["result"])

    def cancel_without_success_file(self, missing):
        _, root = self.completed_attempt_before_adoption()
        (root / missing).unlink()
        self.controller.cancel(self.plan["workflow_id"], expected_epoch=0)
        result = self.wait()
        self.assertEqual(result["state"], "cancelled")
        self.assertTrue(result["owner_released"])
        self.assertEqual(self.controller.registry.read()["reservations"], {})

    def test_cancel_stopped_attempt_without_success_receipt(self):
        self.cancel_without_success_file("native-result.json")

    def test_cancel_stopped_attempt_without_success_artifact(self):
        self.cancel_without_success_file("output.txt")

    def test_cancel_cannot_release_foreign_completion(self):
        _, root = self.completed_attempt_before_adoption()
        completion = read_json(root / "completion.json")
        changed = {**completion, "attempt_id": str(uuid4())}
        write_json(root / "completion.json", changed)
        self.controller.cancel(self.plan["workflow_id"], expected_epoch=0)
        result = self.controller.tick(self.plan["workflow_id"])
        self.assertEqual(result["state"], "recovery")
        self.assertFalse(
            self.controller.status(self.plan["workflow_id"])["owner_released"]
        )
        self.assertEqual(len(self.controller.registry.read()["reservations"]), 1)
        write_json(root / "completion.json", completion)
        self.assertEqual(self.wait()["state"], "cancelled")

    def test_cancel_committed_before_publication_prevents_adoption(self):
        self.completed_attempt_before_adoption()
        verify = self.controller._verify_result

        def verified(*args):
            result = verify(*args)
            result["outputs"].update(
                catalog_key="candidate", workspace={"fixture": "result"}
            )
            with patch.object(
                self.controller,
                "_cancel_owner",
                side_effect=OSError("cancel helper timed out"),
            ):
                self.controller.cancel(self.plan["workflow_id"], expected_epoch=0)
            return result

        with patch.object(
            self.controller, "_verify_result", side_effect=verified
        ), patch.object(
            self.controller, "_native", wraps=self.controller._native
        ) as native:
            result = self.controller.tick(self.plan["workflow_id"])
        self.assertFalse(
            any(
                call.args[1] in {"adopt", "adopt-selection"}
                for call in native.call_args_list
            )
        )
        self.assertEqual(result["state"], "cancelled")
        self.assertTrue(
            self.controller.status(self.plan["workflow_id"])["owner_released"]
        )

    def test_inflight_adoption_publishes_before_later_cancel(self):
        directory, _ = self.completed_attempt_before_adoption()
        verify, native = self.controller._verify_result, self.controller._native
        attempted = threading.Event()
        outcomes, failures, threads = [], [], []

        def verified(*args):
            result = verify(*args)
            result["outputs"].update(
                catalog_key="candidate", workspace={"fixture": "result"}
            )
            return result

        def cancel():
            attempted.set()
            try:
                outcomes.append(
                    self.controller.cancel(self.plan["workflow_id"], expected_epoch=0)
                )
            except Exception as exc:  # noqa: BLE001 - retain thread failures
                failures.append(exc)

        def adopting(directory, action, payload, **kwargs):
            if action == "adopt":
                thread = threading.Thread(target=cancel)
                threads.append(thread)
                thread.start()
                self.assertTrue(attempted.wait(2))
                thread.join(0.1)
                self.assertTrue(thread.is_alive())
                self.assertFalse((directory / "cancel-intent.json").exists())
            return native(directory, action, payload, **kwargs)

        try:
            with patch.object(
                self.controller, "_verify_result", side_effect=verified
            ), patch.object(self.controller, "_native", side_effect=adopting):
                result = self.controller.tick(self.plan["workflow_id"])
        finally:
            for thread in threads:
                thread.join(5)
                self.assertFalse(thread.is_alive())
        self.assertFalse(failures)
        self.assertEqual(len(outcomes), 1)
        self.assertEqual(result["state"], "succeeded")
        # Cancellation can now fence final owner cleanup after publication.
        # That intent must not undo the adopted result or claim ownership again.
        state = read_json(directory / "state.json")
        self.assertEqual(state["nodes"]["a"]["state"], "succeeded")
        adopted = read_json(self.game / "_hockeymon/test-adopt.json")
        self.assertEqual(adopted["workflow_id"], self.plan["workflow_id"])
        self.assertEqual(adopted["catalog_key"], "candidate")
        self.assertEqual(adopted["workspace"], {"fixture": "result"})
        self.assertTrue(
            self.controller.status(self.plan["workflow_id"])["owner_released"]
        )
        self.assertFalse((self.game / "_hockeymon/test-owner.json").exists())
        with patch.object(
            self.controller,
            "_native",
            side_effect=AssertionError("Completed history reacquired ownership"),
        ):
            self.controller.tick(self.plan["workflow_id"])
        self.assertEqual(state["nodes"], read_json(directory / "state.json")["nodes"])
        self.assertEqual(adopted, read_json(self.game / "_hockeymon/test-adopt.json"))

    def test_cancel_reconciles_committed_adoption_after_lost_response(self):
        for adoption, action in (
            ("complete", "adopt"),
            ("selection", "adopt-selection"),
        ):
            with self.subTest(adoption=adoption):
                plan = copy.deepcopy(self.plan)
                plan["workflow_id"] = str(uuid4())
                plan["stages"] = [
                    self.stage("a", catalog_key="candidate", adoption=adoption)
                ]
                self.controller.register(plan, self.game)
                native = self.controller._native

                def lost_response(
                    directory,
                    command,
                    payload,
                    *,
                    _native=native,
                    _action=action,
                    **kwargs,
                ):
                    response = _native(directory, command, payload, **kwargs)
                    if command == _action:
                        raise OSError("Lost native adoption response after commit")
                    return response

                with patch.object(
                    self.controller, "_native", side_effect=lost_response
                ):
                    deadline = time.monotonic() + 10
                    while time.monotonic() < deadline:
                        status = self.controller.tick(plan["workflow_id"])
                        if status["state"] == "recovery":
                            break
                        time.sleep(0.02)
                self.assertEqual(status["state"], "recovery")
                directory, _ = self.controller.registry.lookup(plan["workflow_id"])
                root = next((directory / "attempts").iterdir())
                for name in ("native-result.json", "output.txt"):
                    (root / name).unlink()
                self.controller.cancel(plan["workflow_id"], expected_epoch=0)
                with patch.object(self.controller, "_native", wraps=native) as calls:
                    status = self.wait(plan["workflow_id"])
                self.assertEqual(status["state"], "succeeded")
                self.assertEqual(status["nodes"][0]["state"], "succeeded")
                self.assertTrue(status["owner_released"])
                self.assertFalse(
                    any(
                        call.args[1] in {"adopt", "adopt-selection"}
                        for call in calls.call_args_list
                    )
                )
                self.assertEqual(self.controller.registry.read()["reservations"], {})
                # The saved intent carries no run time; it comes back from the
                # worker's completion when the lost adoption is reconciled.
                self.assertEqual(
                    status["nodes"][0]["attempts"][-1]["details"]["elapsed_ms"],
                    read_json(root / "completion.json")["elapsed_ms"],
                )

    def test_cancel_uncommitted_adoption_intent_without_output_artifacts(self):
        self.plan["stages"] = [self.stage("a", catalog_key="candidate")]
        self.controller.register(self.plan, self.game)
        native = self.controller._native

        def not_committed(directory, action, payload, **kwargs):
            if action == "adopt":
                raise OSError("Native helper did not accept adoption")
            return native(directory, action, payload, **kwargs)

        with patch.object(self.controller, "_native", side_effect=not_committed):
            deadline = time.monotonic() + 10
            while time.monotonic() < deadline:
                status = self.controller.tick(self.plan["workflow_id"])
                if status["state"] == "recovery":
                    break
                time.sleep(0.02)
        self.assertEqual(status["state"], "recovery")
        directory, _ = self.controller.registry.lookup(self.plan["workflow_id"])
        root = next((directory / "attempts").iterdir())
        self.assertTrue((root / "adoption-intent.json").exists())
        for name in ("native-result.json", "output.txt"):
            (root / name).unlink()
        self.controller.cancel(self.plan["workflow_id"], expected_epoch=0)
        self.assertEqual(self.wait()["state"], "cancelled")

    def orphan_control(self, action, command):
        (self.game / ("hold-" + action)).touch()
        parent = subprocess.Popen(
            [
                sys.executable,
                str(Path(__file__).parent / "hstream-workflow"),
                command,
                "--registry",
                str(self.registry),
                "--workflow",
                self.plan["workflow_id"],
            ],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
        )
        deadline = time.monotonic() + 5
        while (
            not (self.game / (action + "-ready")).exists()
            and time.monotonic() < deadline
        ):
            time.sleep(0.01)
        self.assertTrue((self.game / (action + "-ready")).exists())
        parent.kill()
        parent.wait(timeout=5)
        return self.game / ("release-" + action)

    def test_cancel_waits_for_orphaned_adoption_and_retains_committed_result(self):
        self.plan["stages"] = [self.stage("a", catalog_key="candidate")]
        self.controller.register(self.plan, self.game)
        self.controller.tick(self.plan["workflow_id"])
        directory, _ = self.controller.registry.lookup(self.plan["workflow_id"])
        root = next((directory / "attempts").iterdir())
        deadline = time.monotonic() + 5
        while executor.completion(root) is None and time.monotonic() < deadline:
            time.sleep(0.01)
        self.assertTrue((root / "completion.json").exists())
        release = self.orphan_control("adopt", "reconcile")
        outcomes = []
        thread = threading.Thread(
            target=lambda: outcomes.append(
                self.controller.cancel(self.plan["workflow_id"], expected_epoch=0)
            )
        )
        try:
            thread.start()
            thread.join(0.1)
            self.assertTrue(thread.is_alive())
            self.assertFalse((directory / "cancel-intent.json").exists())
        finally:
            release.touch()
            thread.join(5)
        self.assertFalse(thread.is_alive())
        self.assertEqual(len(outcomes), 1)
        self.assertEqual(self.wait()["state"], "succeeded")

    def test_retry_waits_for_orphaned_release_and_confirmed_ownership_retirement(self):
        self.plan["stages"] = [self.stage("a", fail=True)]
        self.controller.register(self.plan, self.game)
        self.controller.tick(self.plan["workflow_id"])
        directory, _ = self.controller.registry.lookup(self.plan["workflow_id"])
        root = next((directory / "attempts").iterdir())
        deadline = time.monotonic() + 5
        while executor.completion(root) is None and time.monotonic() < deadline:
            time.sleep(0.01)
        self.assertTrue((root / "completion.json").exists())
        release = self.orphan_control("release", "reconcile")
        errors = []

        def retry():
            try:
                self.controller.retry(self.plan["workflow_id"], ["a"], expected_epoch=0)
            except WorkflowError as exc:
                errors.append(str(exc))

        thread = threading.Thread(target=retry)
        try:
            thread.start()
            thread.join(0.1)
            self.assertTrue(thread.is_alive())
            self.assertEqual(read_json(directory / "state.json")["epoch"], 0)
        finally:
            release.touch()
            thread.join(5)
        self.assertFalse(thread.is_alive())
        self.assertEqual(
            errors, ["Wait for confirmed game ownership release before retrying"]
        )
        self.assertTrue(self.wait()["owner_released"])
        self.controller.retry(self.plan["workflow_id"], ["a"], expected_epoch=0)
        self.wait()

    def test_old_epoch_cannot_cancel_or_retry_a_new_attempt(self):
        self.plan["stages"] = [self.stage("a", fail=True)]
        self.controller.register(self.plan, self.game)
        self.wait()
        self.controller.retry(self.plan["workflow_id"], ["a"], expected_epoch=0)
        with self.assertRaisesRegex(WorkflowError, "Stale workflow epoch"):
            self.controller.cancel(self.plan["workflow_id"], expected_epoch=0)
        with self.assertRaisesRegex(WorkflowError, "Stale workflow epoch"):
            self.controller.retry(self.plan["workflow_id"], ["a"], expected_epoch=0)
        self.wait()

    def test_crash_after_reservation_before_attempt_releases_capacity(self):
        self.controller.register(self.plan, self.game)
        with patch(
            "hstream_workflow.controller.graph.begin_attempt",
            side_effect=OSError("crash"),
        ), self.assertRaises(OSError):
            self.controller.tick(self.plan["workflow_id"])
        self.assertEqual(len(self.controller.registry.read()["reservations"]), 1)
        self.controller = Controller(self.registry)
        self.assertEqual(self.wait()["state"], "succeeded")
        self.assertEqual(self.controller.registry.read()["reservations"], {})

    def test_crash_after_terminal_save_before_capacity_release_reconciles(self):
        self.controller.register(self.plan, self.game)
        original = self.controller.registry.release
        count = 0

        def crash(*args, **kwargs):
            nonlocal count
            count += 1
            if count == 1:
                raise OSError("crash after terminal save")
            return original(*args, **kwargs)

        with patch.object(
            self.controller.registry, "release", side_effect=crash
        ), self.assertRaisesRegex(OSError, "crash after terminal save"):
            self.wait()
        self.controller = Controller(self.registry)
        self.wait()
        self.controller.tick(self.plan["workflow_id"])
        self.assertEqual(self.controller.registry.read()["reservations"], {})

    def test_partial_registration_is_completed_before_native_acquisition(self):
        directory = self.game / "_hockeymon/workflows" / self.plan["workflow_id"]
        directory.mkdir(parents=True, mode=0o700)
        write_json(directory / "plan.json", self.plan)
        self.controller.register(self.plan, self.game)
        self.assertEqual(self.wait()["state"], "succeeded")

    def test_shared_pool_limit_applies_across_controllers_and_games(self):
        self.plan["stages"] = [self.stage("a", delay=0.3), self.stage("b", delay=0.3)]
        self.controller.register(self.plan, self.game)
        other_game = self.root / "game2"
        other_game.mkdir(mode=0o700)
        second = copy.deepcopy(self.plan)
        second["workflow_id"] = str(uuid4())
        second["source_identity"]["game_directory"] = str(other_game)
        other = Controller(self.registry)
        other.register(second, other_game)
        self.controller.tick(self.plan["workflow_id"])
        other.tick(second["workflow_id"])
        self.assertEqual(len(self.controller.registry.read()["reservations"]), 2)
        self.assertTrue(
            all(
                not node["attempts"]
                for node in other.status(second["workflow_id"])["nodes"]
            )
        )
        self.wait()
        self.assertEqual(self.wait(second["workflow_id"])["state"], "succeeded")

    def test_worker_limits_are_rejected_before_admission(self):
        config = read_json(self.registry / "config.json")
        for shutdown, duration, message in (
            (601, 30, "at most 600"),
            (1, 30 * 24 * 3600, "within 30 days"),
        ):
            with self.subTest(shutdown=shutdown, duration=duration):
                config["defaults"]["shutdown_timeout_seconds"] = shutdown
                config["profiles"]["cpu"]["resources"]["time_seconds"] = duration
                self.plan["profiles"]["cpu"] = copy.deepcopy(config["profiles"]["cpu"])
                write_json(self.registry / "config.json", config)
                self.controller = Controller(self.registry)
                with self.assertRaisesRegex(WorkflowError, message):
                    self.controller.register(self.plan, self.game)
                self.assertEqual(self.controller.registry.read()["reservations"], {})
                self.assertFalse((self.game / "_hockeymon/test-owner.json").exists())
                self.assertFalse((self.game / "_hockeymon/workflows").exists())

    def test_compute_execution_needs_no_controller_package(self):
        profile = copy.deepcopy(self.profile)
        for path in controller_files():
            profile["runtime"]["files"].pop(str(path))
        self.plan["profiles"]["cpu"] = profile
        config = read_json(self.registry / "config.json")
        config["profiles"] = {"cpu": profile, "helper": self.profile}
        config["admission_profile"] = "helper"
        write_json(self.registry / "config.json", config)
        self.controller = Controller(self.registry)
        self.controller.register(self.plan, self.game)
        self.controller.tick(self.plan["workflow_id"])
        directory, _ = self.controller.registry.lookup(self.plan["workflow_id"])
        root = next((directory / "attempts").iterdir())
        command = read_json(root / "worker-command.json")["argv"]
        self.assertEqual(
            command,
            [
                profile["runtime"]["worker"],
                "--request",
                str(root / "worker/request.json"),
            ],
        )
        pins = read_json(root / "worker/request.json")["files"]
        self.assertFalse(any(str(path) in pins for path in controller_files()))
        self.assertEqual(self.wait()["state"], "succeeded")

    def test_changed_worker_request_cannot_release_completed_attempt(self):
        self.plan["stages"] = [self.stage("a")]
        self.controller.register(self.plan, self.game)
        self.controller.tick(self.plan["workflow_id"])
        directory, _ = self.controller.registry.lookup(self.plan["workflow_id"])
        root = next((directory / "attempts").iterdir())
        deadline = time.monotonic() + 5
        while (
            not (root / "worker/result.json").exists() and time.monotonic() < deadline
        ):
            time.sleep(0.01)
        self.assertTrue((root / "worker/result.json").exists())
        path = root / "worker/request.json"
        original = path.read_bytes()
        path.write_bytes(original + b" ")
        self.assertEqual(
            self.controller.tick(self.plan["workflow_id"])["state"], "recovery"
        )
        self.assertTrue((root / "runtime").exists())
        self.assertEqual(len(self.controller.registry.read()["reservations"]), 1)
        path.write_bytes(original)
        self.assertEqual(self.wait()["state"], "succeeded")

    def test_busy_controller_does_not_delay_batch_cancellation(self):
        self.plan["stages"] = [self.stage("a", delay=20)]
        self.controller.register(self.plan, self.game)
        self.controller.tick(self.plan["workflow_id"])
        directory, _ = self.controller.registry.lookup(self.plan["workflow_id"])
        root = next((directory / "attempts").iterdir())
        with locked(directory / "controller.lock"):
            self.controller.cancel(self.plan["workflow_id"], expected_epoch=0)
            deadline = time.monotonic() + 5
            while (
                not (root / "worker/result.json").exists()
                and time.monotonic() < deadline
            ):
                time.sleep(0.01)
            result = read_json(root / "worker/result.json")
            self.assertTrue(result["cancelled"])
            self.assertTrue(result["stopped"])
        self.assertEqual(self.wait()["state"], "cancelled")

    def slurm_attempt(self, grouped=False):
        self.plan["stages"] = [self.stage("a")]
        profile = copy.deepcopy(self.profile)
        profile["executor"] = "slurm"
        profile["pool"] = "cluster"
        profile["resources"].update(partition="cpu", nodes=["compute"])
        profile["qualified_nodes"] = {
            "compute": {
                "runtime_identity": copy.deepcopy(profile["runtime"]),
                "capabilities": profile["capabilities"],
            }
        }
        if grouped:
            from hstream_workflow.profiles import combine_profiles
            other = copy.deepcopy(profile)
            other["resources"]["nodes"] = ["other-compute"]
            other["qualified_nodes"] = {"other-compute": copy.deepcopy(profile["qualified_nodes"]["compute"])}
            profile = combine_profiles("All computers", [profile, other])
        self.plan["profiles"]["cpu"] = profile
        config = read_json(self.registry / "config.json")
        config["profiles"] = {"cpu": profile, "helper": self.profile}
        config["admission_profile"] = "helper"
        write_json(self.registry / "config.json", config)
        self.controller = Controller(self.registry)
        self.controller.register(self.plan, self.game)
        directory, _ = self.controller.registry.lookup(self.plan["workflow_id"])

        def submit(root, *_args):
            write_json(
                root / "dispatch.json", {"attempt_id": root.name, "backend": "slurm"}
            )
            return {"scheduler_id": "42", "cluster": "fixture"}

        with patch("hstream_workflow.controller.slurm.submit", side_effect=submit):
            self.controller.tick(self.plan["workflow_id"])
        root = next((directory / "attempts").iterdir())
        request = read_json(root / "request.json")
        return profile, root, request

    def test_grouped_pool_seals_concrete_profile_and_worker_request(self):
        self.failed_slurm_retirement(grouped=True)

    def test_failed_slurm_can_clean_up_bound_unproved_native_retirement(self):
        self.failed_slurm_retirement(grouped=False)

    def failed_slurm_retirement(self, grouped):
        profile, root, request = self.slurm_attempt(grouped=grouped)
        if grouped:
            concrete = read_json(root / "profile.json")
            self.assertNotIn("alternatives", concrete)
            self.assertIn(concrete, profile["alternatives"])
            self.assertEqual(concrete["resources"]["nodes"], ["compute"])
            self.assertEqual(request["runtime"], concrete["runtime"])
        admitted = read_json(root / "worker/request.json")
        result = {
            "schema": admitted["schema"],
            "id": admitted["id"],
            "token": admitted["token"],
            "request_sha256": read_json(root / "submission.json")[
                "worker_request_sha256"
            ],
            "stopped": False,
            "error": "Native retirement evidence was lost",
        }
        observation = {
            "scheduler_id": "42",
            "cluster": "fixture",
            "state": "FAILED",
            "exit_code": "1:0",
            "terminal": True,
        }
        with patch(
            "hstream_workflow.controller.slurm.lookup", return_value=observation
        ):
            write_json(root / "worker/result.json", {**result, "token": "foreign"})
            self.assertEqual(
                self.controller.tick(self.plan["workflow_id"])["state"], "recovery"
            )
            self.assertTrue((root / "runtime").exists())
            self.assertEqual(len(self.controller.registry.read()["reservations"]), 1)
            write_json(root / "worker/result.json", result)
            state = self.controller.tick(self.plan["workflow_id"])
            self.assertEqual(state["state"], "failed")
            self.assertTrue(
                self.controller.status(self.plan["workflow_id"])["owner_released"]
            )
            self.assertEqual(self.controller.registry.read()["reservations"], {})
            self.assertFalse((root / "runtime").exists())
            self.assertFalse((root / "completion.json").exists())

    def test_slurm_accounting_cannot_release_a_completing_allocation(self):
        _profile, root, _request = self.slurm_attempt()
        intent = read_json(root / "submission.json")
        intent.update(cluster="fixture", user=pwd.getpwuid(os.getuid()).pw_name)
        write_json(root / "submission.json", intent)
        queued = True
        queue_available = True

        def command(arguments, _timeout):
            if arguments[0] == "squeue":
                if not queue_available:
                    raise subprocess.CalledProcessError(1, arguments)
                output = (
                    f"42|{intent['name']}|COMPLETING|None|compute|"
                    f"{intent['user']}|{root.name}\n"
                    if queued
                    else ""
                )
            elif arguments[0] == "sacct":
                output = (
                    f"42|{intent['name']}|FAILED|1:0|compute|"
                    f"{intent['user']}|{root.name}|fixture\n"
                )
            else:
                self.fail("Unexpected scheduler command: " + str(arguments))
            return subprocess.CompletedProcess(arguments, 0, stdout=output)

        with patch("hstream_workflow.slurm.run_command", side_effect=command):
            self.controller.tick(self.plan["workflow_id"])
            status = self.controller.status(self.plan["workflow_id"])
            self.assertEqual(status["state"], "running")
            self.assertFalse(status["owner_released"])
            self.assertTrue((root / "runtime").exists())
            self.assertEqual(len(self.controller.registry.read()["reservations"]), 1)
            queue_available = False
            self.controller.tick(self.plan["workflow_id"])
            status = self.controller.status(self.plan["workflow_id"])
            self.assertEqual(status["state"], "recovery")
            self.assertFalse(status["owner_released"])
            self.assertTrue((root / "runtime").exists())
            self.assertEqual(len(self.controller.registry.read()["reservations"]), 1)
            queue_available = True
            queued = False
            self.controller.tick(self.plan["workflow_id"])
        status = self.controller.status(self.plan["workflow_id"])
        self.assertEqual(status["state"], "failed")
        self.assertTrue(status["owner_released"])
        self.assertFalse((root / "runtime").exists())
        self.assertEqual(self.controller.registry.read()["reservations"], {})

    def test_unproved_local_retirement_retains_ownership_and_scratch(self):
        _directory, root = self.completed_attempt_before_adoption()
        (root / "completion.json").unlink()
        (root / "runtime").mkdir()
        result = read_json(root / "worker/result.json")
        write_json(root / "worker/result.json", {**result, "stopped": False})
        self.assertEqual(
            self.controller.tick(self.plan["workflow_id"])["state"], "recovery"
        )
        self.assertTrue((root / "runtime").exists())
        self.assertEqual(len(self.controller.registry.read()["reservations"]), 1)
        self.assertFalse((root / "completion.json").exists())
        write_json(root / "worker/result.json", result)
        self.assertEqual(self.wait()["state"], "succeeded")

    def test_successful_slurm_job_waits_for_delayed_nfs_receipt(self):
        profile, root, request = self.slurm_attempt()
        subprocess.run(
            [*profile["task_command"], "--request", str(root / "request.json")],
            check=True,
        )
        observation = {
            "scheduler_id": "42",
            "cluster": "fixture",
            "state": "COMPLETED",
            "exit_code": "0:0",
            "terminal": True,
        }
        with patch(
            "hstream_workflow.controller.slurm.lookup", return_value=observation
        ):
            self.controller.tick(self.plan["workflow_id"])
            status = self.controller.status(self.plan["workflow_id"])
            self.assertEqual(status["state"], "recovery")
            self.assertFalse(status["owner_released"])
            self.assertEqual(len(self.controller.registry.read()["reservations"]), 1)
            self.assertTrue((root / "output.txt").exists())
            write_json(
                root / "completion.json",
                {
                    "schema": 1,
                    "attempt_id": root.name,
                    "request_digest": digest(request),
                    "profile_digest": digest(profile),
                    "stopped": True,
                    "cleanup_complete": True,
                    "exit_code": 0,
                    "receipt": file_digest(root / "native-result.json", 4096),
                },
            )
            self.controller.tick(self.plan["workflow_id"])
        status = self.controller.status(self.plan["workflow_id"])
        self.assertEqual(status["state"], "succeeded")
        self.assertTrue(status["owner_released"])
        self.assertEqual(len(status["nodes"][0]["attempts"]), 1)
        self.assertEqual(self.controller.registry.read()["reservations"], {})

    def test_status_revision_is_the_persisted_revision(self):
        self.controller.register(self.plan, self.game)
        directory, _ = self.controller.registry.lookup(self.plan["workflow_id"])
        self.assertEqual(
            self.controller.status(self.plan["workflow_id"])["revision"],
            read_json(directory / "state.json")["revision"],
        )

    def test_repeated_submit_attaches_without_new_attempts(self):
        self.controller.register(self.plan, self.game)
        self.controller.register(self.plan, self.game)
        result = self.wait()
        self.assertTrue(all(len(node["attempts"]) == 1 for node in result["nodes"]))
        self.assertEqual(len(self.controller.registry.read()["workflows"]), 1)


if __name__ == "__main__":
    unittest.main()
