"""Registry creation, recovery and qualification admission regressions."""

import copy
from contextlib import contextmanager
import json
import os
import shutil
import shlex
import subprocess
import sys
import tempfile
import time
import unittest
from pathlib import Path
from uuid import uuid4
from unittest.mock import Mock, patch

from hstream_workflow import (
    setup,
    setup_execution as execution,
    setup_runtime as runtime_setup,
)
from hstream_workflow.files import locked, read_json, write_json
from hstream_workflow.profiles import load_config
from hstream_workflow.schema import WorkflowError, digest


class SetupTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.registry = self.root / "cluster"
        self.draft = {
            "schema": 1,
            "server": "ripper",
            "registry": str(self.registry),
            "controller_runtime": "/installed/cpu",
            "observer_registry": None,
            "game_roots": [str(self.root / "recordings")],
            "profiles": {
                "gpu": {
                    "label": "Fast computers",
                    "nodes": ["mini", "meshy"],
                    "partition": "gpu",
                    "gres": "gpu:rtx5090:1",
                    "cpus": 4,
                    "memory_mb": 16000,
                    "time_seconds": 1800,
                    "concurrency": 3,
                    "per_user": 3,
                    "account": "",
                    "qos": "",
                    "constraint": "",
                    "runtime_root": "/installed/gpu",
                }
            },
        }
        self.defaults = {
            "max_parallel": 3,
            "poll_interval_ms": 1000,
            "command_timeout_seconds": 30,
            "shutdown_timeout_seconds": 30,
            "observer_timeout_seconds": 86400,
        }
        self.cpu = {"cpus": 1, "memory_mb": 4096, "time_seconds": 600}
        self.verified = {"features": runtime_setup.REQUIRED_FEATURES}

    def inspect(self, root, *, cpu):
        task, worker = (
            root + "/hstream-experiment-task",
            root + "/hstream-runtime-worker",
        )
        return task, {
            "root": root,
            "worker": worker,
            "architecture": "x86_64",
            "backend": "cpu" if cpu else "nvidia",
            "files": {task: "a" * 64, worker: "b" * 64},
        }

    def save(self):
        return setup.SetupStore(self.registry).save(self.draft, None)

    def compile(self):
        return execution.compile_configuration(
            self.draft, self.defaults, self.cpu, self.inspect
        )

    def test_camera_preparation_requires_the_native_operation_and_protocol(self):
        adapter = self.root / "bin/hstream-web-job"
        adapter.parent.mkdir()
        adapter.write_text("unused")
        adapter.chmod(0o700)
        prepared = {
            "task": str(adapter.with_name("hstream-experiment-task")),
            "runtime": {"root": str(self.root), "files": {}},
        }
        task_caps = {
            "features": [
                *runtime_setup.REQUIRED_FEATURES,
                "source-camera-readiness-v1",
            ],
            "gpu_backend": "nvidia",
            "gpu_operations_supported": True,
        }
        native = {
            "schema": 1,
            "operations": ["source-camera-preview"],
            "features": ["source-camera-preview-v1"],
        }
        for field, value, expected in (
            ("schema", 1, True),
            ("schema", 2, False),
            ("operations", [], False),
            ("features", [], False),
            ("operations", "source-camera-preview", False),
            ("features", "source-camera-preview-v1", False),
        ):
            with self.subTest(field=field, value=value):
                reply = {**native, field: value}
                with patch.object(
                    runtime_setup,
                    "run_readonly",
                    side_effect=[json.dumps(task_caps), json.dumps(reply)],
                ):
                    result = runtime_setup.require_current_task(
                        prepared, 30, ["mini"], gpu=True
                    )
                self.assertIs(result["source_camera_preview"], expected)
        old_task = {**task_caps, "features": runtime_setup.REQUIRED_FEATURES}
        with patch.object(
            runtime_setup, "run_readonly", return_value=json.dumps(old_task)
        ) as probe:
            result = runtime_setup.require_current_task(
                prepared, 30, ["mini"], gpu=True
            )
        self.assertFalse(result["source_camera_preview"])
        self.assertEqual(probe.call_count, 1)

    def test_camera_only_profile_still_runs_the_native_preview_check(self):
        config = self.compile()
        gpu = config["profiles"]["gpu"]
        gpu["capabilities"].append("source-camera-preview")
        for evidence in gpu["qualified_nodes"].values():
            evidence["capabilities"] = list(gpu["capabilities"])
        plan = execution.test_plan(
            config,
            "gpu",
            "mini",
            self.root / "game",
            {"schema": 1, "source_path": "", "values": {}},
            60,
        )
        self.assertEqual(
            plan["stages"][0]["inputs"], {"check_source_camera_preview": True}
        )
        self.assertEqual(len(plan["stages"]), 1)
        self.assertNotIn("program-render", gpu["capabilities"])

    def test_preparation_separates_nodes_missing_the_native_camera_player(self):
        def installed(cpu, node=""):
            task, runtime = self.inspect("/opt/hstream", cpu=cpu)
            runtime.update(
                installation="deployed",
                files={},
                architecture="x86_64" if cpu else "native",
            )
            return {
                "source": "/opt/hstream",
                "task": task,
                "runtime": runtime,
                "features": runtime_setup.REQUIRED_FEATURES,
                "gpu_supported": not cpu,
                "source_camera_preview": node == "mini",
            }

        with (
            patch.object(runtime_setup, "snapshot", return_value=installed(True)),
            patch.object(
                runtime_setup,
                "require_current_task",
                side_effect=lambda value, *args: value,
            ),
            patch.object(
                runtime_setup,
                "from_node",
                side_effect=lambda registry, node, *args: installed(False, node),
            ),
            patch.object(
                runtime_setup,
                "run_readonly",
                return_value="mini|gpu|gpu:rtx5090:1\nmeshy|gpu|gpu:rtx5090:1\n",
            ),
        ):
            draft, prepared, _ = runtime_setup.prepare(self.registry, self.draft, 30, 3)
        config = execution.compile_configuration(
            draft, self.defaults, self.cpu, prepared=prepared
        )
        gpu = [
            profile
            for profile in config["profiles"].values()
            if profile["executor"] == "slurm"
        ]
        self.assertEqual(len(gpu), 2)
        self.assertEqual(len({profile["pool"] for profile in gpu}), 1)
        camera = [
            profile
            for profile in gpu
            if "source-camera-preview" in profile["capabilities"]
        ]
        self.assertEqual(len(camera), 1)
        self.assertEqual(camera[0]["resources"]["nodes"], ["mini"])

    def test_camera_activation_retains_only_successfully_checked_nodes(self):
        saved = self.save()
        config = self.compile()
        gpu = config["profiles"]["gpu"]
        gpu["capabilities"].append("source-camera-preview")
        for evidence in gpu["qualified_nodes"].values():
            evidence["capabilities"] = list(gpu["capabilities"])
        checks = [
            {
                "node": node,
                "profiles": ["gpu"],
                "passed": True,
                "status": {
                    "nodes": [
                        {"id": "probe", "result": {"source_camera_preview": True}}
                    ]
                },
            }
            for node in gpu["resources"]["nodes"]
        ]
        checks[0]["status"]["nodes"][0]["result"]["source_camera_preview"] = False
        checks[0]["status"]["nodes"][0]["result"]["program_watch"] = True
        with (
            patch.object(execution, "compile_configuration", return_value=config),
            patch.object(
                execution,
                "qualification_status",
                return_value={"tested": True, "tests": checks},
            ),
            patch("hstream_workflow.profiles.preflight_runtime"),
        ):
            execution.build(
                self.registry,
                {
                    "revision": saved["revision"],
                    "defaults": self.defaults,
                    "metadata_resources": self.cpu,
                },
                prepared=self.verified,
            )
            execution.activate(self.registry)
            self.assertNotIn(
                "source-camera-preview",
                read_json(self.registry / "config.json")["profiles"]["gpu"][
                    "capabilities"
                ],
            )
            partial = read_json(self.registry / "config.json")["profiles"]["gpu"]
            self.assertNotIn(
                "source-camera-preview",
                partial["qualified_nodes"][checks[0]["node"]]["capabilities"],
            )
            self.assertIn(
                "source-camera-preview",
                partial["qualified_nodes"][checks[1]["node"]]["capabilities"],
            )
            checks[0]["status"]["nodes"][0]["result"]["source_camera_preview"] = True
            checks[0]["passed"] = False
            execution.activate(self.registry)
            deferred = read_json(self.registry / "config.json")["profiles"]["gpu"]
            self.assertNotIn(
                "source-camera-preview",
                deferred["qualified_nodes"][checks[0]["node"]]["capabilities"],
            )
            self.assertIn(
                "source-camera-preview",
                deferred["qualified_nodes"][checks[1]["node"]]["capabilities"],
            )
            checks[0]["passed"] = True
            execution.activate(self.registry)
            profile = read_json(self.registry / "config.json")["profiles"]["gpu"]
            self.assertIn("source-camera-preview", profile["capabilities"])
            self.assertNotIn("program-render", profile["capabilities"])
            for evidence in profile["qualified_nodes"].values():
                self.assertEqual(evidence["capabilities"], profile["capabilities"])
    def test_runtime_compatibility_is_checked_before_build_or_admission(self):
        prepared = {
            "task": "/installed/bin/hstream-experiment-task",
            "runtime": {"root": "/installed", "files": {}},
        }
        for features in (None, [], "experiment-control-point-selection-v1", {}):
            with patch.object(
                runtime_setup,
                "run_readonly",
                return_value=json.dumps({"features": features}),
            ):
                with self.assertRaisesRegex(
                    WorkflowError, "make deploy NODES=ripper,mini"
                ):
                    runtime_setup.require_current_task(prepared, 30, ["ripper", "mini"])
        with patch.object(
            runtime_setup,
            "run_readonly",
            return_value=json.dumps({"features": runtime_setup.REQUIRED_FEATURES}),
        ):
            self.assertEqual(
                runtime_setup.require_current_task(prepared, 30, ["ripper", "mini"])[
                    "features"
                ],
                runtime_setup.REQUIRED_FEATURES,
            )
        self.save()
        with patch.object(
            execution,
            "generation",
            return_value=(self.registry, {"setup_features": []}),
        ), patch.object(execution, "check_scheduler") as scheduler, patch.object(
            execution, "start_test"
        ) as start:
            with self.assertRaisesRegex(WorkflowError, "Go back to Prepare computers"):
                execution.execute_locked(
                    self.registry, {"action": "start-test", "draft": self.draft}
                )
            scheduler.assert_not_called()
            start.assert_not_called()
        self.assertFalse((self.registry / "registry.json").exists())

    def test_old_prepared_setup_returns_to_prepare_without_changing_history(self):
        saved = self.save()
        request = {
            "revision": saved["revision"],
            "defaults": self.defaults,
            "metadata_resources": self.cpu,
        }
        with patch.object(
            execution, "compile_configuration", return_value=self.compile()
        ):
            execution.build(self.registry, request)
            old_directory, old = execution.generation(self.registry)
            self.assertFalse(setup.progress(self.registry)["build_current"])
            with patch.object(
                execution, "qualification_status", return_value={"tested": True}
            ), patch("hstream_workflow.profiles.preflight_runtime") as runtime:
                with self.assertRaisesRegex(
                    WorkflowError, "Go back to Prepare computers"
                ):
                    execution.activate(self.registry)
                runtime.assert_not_called()
                self.assertFalse((self.registry / "config.json").exists())
            write_json(self.registry / "config.json", old["configuration"])
            write_json(
                self.registry / "setup-active.json",
                {
                    "revision": saved["revision"],
                    "configuration_revision": digest(old["configuration"]),
                },
            )
            self.assertFalse(setup.progress(self.registry)["applied"])
            execution.build(self.registry, request, prepared=self.verified)
        self.assertTrue(setup.progress(self.registry)["build_current"])
        self.assertNotEqual(execution.generation(self.registry)[0], old_directory)
        self.assertEqual(read_json(old_directory / "build.json"), old)

    def legacy_qualification(self):
        """Reproduce durable test intent saved by a client before compatibility checks."""
        import hstream_workflow_controller_test as fixtures

        fixture = fixtures.ControllerTest()
        fixture.setUp()
        self.addCleanup(fixture.tearDown)
        self.draft["game_roots"] = [str(fixture.root)]
        self.draft["profiles"]["gpu"]["nodes"] = ["mini"]
        saved = self.save()
        config = self.compile()
        for key in ("metadata", "gpu"):
            profile = copy.deepcopy(fixture.profile)
            profile["capabilities"] = execution.CPU + execution.GPU
            profile["resources"]["nodes"] = ["mini"] if key == "gpu" else []
            profile["pool"] = key
            config["profiles"][key] = profile
        with patch.object(execution, "compile_configuration", return_value=config):
            execution.build(
                self.registry,
                {
                    "revision": saved["revision"],
                    "defaults": self.defaults,
                    "metadata_resources": self.cpu,
                },
            )
        # This internal call models the old client's durable pre-poll intent;
        # the current start-test API rejects this generation before calling it.
        execution.start_test(
            self.registry,
            {
                "profile": "gpu",
                "node": "mini",
                "game": str(fixture.game),
                "scan_seconds": 60,
                "user_config_snapshot": {"schema": 1, "source_path": "", "values": {}},
            },
        )
        test = execution.generation(self.registry)[1]["tests"]["gpu/mini"]
        controller, _, _ = execution.restore_test(test)
        fixture.controller = controller
        directory, _ = controller.registry.lookup(test["workflow"])
        self.assertFalse(setup.progress(self.registry)["build_current"])
        return fixture, test, controller, directory

    def legacy_status(self, *, tick=True):
        return execution.execute_locked(
            self.registry,
            {"action": "test-status", "challenge": "test", "tick": tick},
        )["tests"][0]

    def test_unchecked_dormant_intent_is_readable_and_cannot_admit_on_poll(self):
        from hstream_workflow.controller import Controller

        fixture, test, controller, directory = self.legacy_qualification()
        roots = [directory, Path(test["registry"])]
        before = {
            path: path.read_bytes()
            for root in roots
            for path in root.rglob("*")
            if path.is_file()
        }
        with patch.object(
            Controller,
            "_native",
            side_effect=AssertionError("Read-only status invoked native helper"),
        ):
            row = self.legacy_status(tick=False)
        self.assertFalse(row["finished"])
        self.assertIn("Stop this old test", row["next"])
        self.assertEqual(
            before,
            {
                path: path.read_bytes()
                for root in roots
                for path in root.rglob("*")
                if path.is_file()
            },
        )
        actions = []
        native = Controller._native

        def record(instance, directory, action, payload, **kwargs):
            actions.append(action)
            return native(instance, directory, action, payload, **kwargs)

        with patch.object(
            Controller, "_native", autospec=True, side_effect=record
        ), patch.object(
            Controller,
            "_admit",
            side_effect=AssertionError("Unchecked test admitted a stage"),
        ):
            row = self.legacy_status()
        self.assertTrue(row["finished"])
        self.assertFalse(row["passed"])
        self.assertIn("old test has stopped", row["next"])
        self.assertNotIn("acquire", actions)
        self.assertNotIn("bind", actions)
        self.assertTrue(all(not stage["attempts"] for stage in row["status"]["nodes"]))
        self.assertFalse((fixture.game / "_hockeymon/test-owner.json").exists())
        self.assertEqual(controller.registry.read()["reservations"], {})

    def test_unchecked_test_recovers_lost_acquire_without_acquiring_again(self):
        from hstream_workflow.controller import Controller

        fixture, test, controller, directory = self.legacy_qualification()
        native = controller._native

        def lose_response(directory, action, payload, **kwargs):
            result = native(directory, action, payload, **kwargs)
            if action == "acquire":
                raise OSError("Lost ownership response")
            return result

        with patch.object(
            controller, "_native", side_effect=lose_response
        ), self.assertRaisesRegex(OSError, "Lost ownership"):
            controller.tick(test["workflow"])
        self.assertFalse(read_json(directory / "owner.json")["acquired"])
        self.assertTrue((fixture.game / "_hockeymon/test-owner.json").exists())
        native = Controller._native

        def cleanup_only(instance, directory, action, payload, **kwargs):
            self.assertNotIn(action, {"acquire", "bind"})
            return native(instance, directory, action, payload, **kwargs)

        with patch.object(
            Controller, "_native", autospec=True, side_effect=cleanup_only
        ), patch.object(
            Controller,
            "_admit",
            side_effect=AssertionError("Unchecked test admitted a stage"),
        ):
            row = self.legacy_status()
        self.assertTrue(row["finished"])
        self.assertFalse((fixture.game / "_hockeymon/test-owner.json").exists())
        self.assertEqual(controller.registry.read()["reservations"], {})

    def test_unchecked_admitted_test_cancels_and_retires_without_new_stages(self):
        from hstream_workflow.controller import Controller

        fixture, test, controller, directory = self.legacy_qualification()
        controller.tick(test["workflow"])
        self.assertTrue(read_json(directory / "owner.json")["acquired"])
        before = controller.status(test["workflow"])
        attempts = [
            attempt["id"] for stage in before["nodes"] for attempt in stage["attempts"]
        ]
        self.assertEqual(len(attempts), 1)
        pins = {
            path: path.read_bytes()
            for path in [
                directory / "plan.json",
                Path(test["registry"]) / "config.json",
            ]
        }
        with patch.object(
            Controller,
            "_admit",
            side_effect=AssertionError("Unchecked test admitted a stage"),
        ):
            deadline = time.monotonic() + 30
            while time.monotonic() < deadline:
                row = self.legacy_status()
                if row["finished"]:
                    break
                self.assertIn("old test is stopping", row["next"])
                time.sleep(0.02)
        self.assertTrue(row["finished"], row)
        self.assertFalse(row["passed"])
        self.assertEqual(
            attempts,
            [
                attempt["id"]
                for stage in row["status"]["nodes"]
                for attempt in stage["attempts"]
            ],
        )
        self.assertEqual(pins, {path: path.read_bytes() for path in pins})
        self.assertFalse((fixture.game / "_hockeymon/test-owner.json").exists())
        self.assertEqual(controller.registry.read()["reservations"], {})

    def test_new_registry_draft_can_be_saved_reopened_and_conflicts_preserve_last_save(
        self,
    ):
        self.assertEqual(
            setup.handle_request({"action": "load", "registry": str(self.registry)})[
                "draft"
            ],
            None,
        )
        saved = self.save()
        self.assertEqual(setup.SetupStore(self.registry).read(), saved)
        changed = copy.deepcopy(self.draft)
        changed["profiles"]["gpu"]["label"] = "My cluster"
        newer = setup.SetupStore(self.registry).save(changed, saved["revision"])
        with self.assertRaisesRegex(WorkflowError, "another window"):
            setup.SetupStore(self.registry).save(self.draft, saved["revision"])
        self.assertEqual(setup.SetupStore(self.registry).read(), newer)
        self.assertFalse((self.registry / "config.json").exists())

    def test_legacy_registry_can_be_edited_without_enabling_or_replacing_it(self):
        self.save()
        config = self.compile()
        del config["profiles"]["gpu"]["runtime"]["worker"]
        write_json(self.registry / "config.json", config)
        before = (self.registry / "config.json").read_bytes()
        imported = setup.import_configuration(self.registry, "ripper")
        self.assertEqual(imported["draft"], self.draft)
        self.assertIn("older", imported["issues"][0]["message"])
        self.assertFalse(setup.inspect_registry(self.registry, 30)["ready"])
        self.assertEqual(before, (self.registry / "config.json").read_bytes())

    def test_transport_forwards_fragmented_progress_before_helper_finishes(self):
        from hstream_workflow import setup_progress

        acknowledgement = self.root / "progress-seen"
        script = """
import json, pathlib, sys, time
line = ('HSTREAM_SETUP_PROGRESS ' + json.dumps({'message': 'stubby: checking…'}, ensure_ascii=False) + '\\n').encode()
sys.stderr.buffer.write(line[:-3]); sys.stderr.flush()
time.sleep(.15)
sys.stderr.buffer.write(line[-3:]); sys.stderr.flush()
deadline = time.monotonic() + 3
while not pathlib.Path(sys.argv[1]).exists() and time.monotonic() < deadline: time.sleep(.01)
assert pathlib.Path(sys.argv[1]).exists(), 'progress was buffered until exit'
print('{"ready":true}')
"""

        def received(message):
            self.assertEqual(message, "stubby: checking…")
            acknowledgement.touch()

        with patch.object(setup_progress, "emit", side_effect=received):
            self.assertEqual(
                json.loads(
                    setup.run_readonly(
                        [sys.executable, "-c", script, str(acknowledgement)], 5
                    )
                ),
                {"ready": True},
            )

    def test_progress_counts_checks_separately_and_explains_scheduler_wait(self):
        from hstream_workflow.setup_progress import summary

        rows = [
            {
                "node": "mini",
                "profile": "gpu",
                "state": "succeeded",
                "passed": True,
                "finished": True,
            },
            {
                "node": "monster",
                "profile": "gpu",
                "state": "running",
                "passed": False,
                "finished": False,
                "status": {
                    "nodes": [
                        {"id": "prepare", "state": "succeeded"},
                        {
                            "id": "prepare-target",
                            "state": "queued",
                            "reason": "(Resources)",
                            "resources": {"nodes": ["monster"]},
                        },
                    ]
                },
            },
            {"node": "mini", "profile": "rtx", "state": "not-tested", "passed": False},
        ]
        result = summary(rows)
        self.assertIn(
            "0 of 2 computers ready · 1 of 3 checks passed · 2 remaining",
            result["summary"],
        )
        self.assertIn("Check 2 of 3 · computer 2 of 2 · monster", result["current"])
        self.assertIn("Waiting for Slurm to make monster available", result["current"])
        self.assertIn("1 of 2 stages complete", result["current"])
        self.assertIn("Resources", result["current"])
        self.assertEqual(
            result["next"], "Check 2 of 3 · computer 2 of 2 · monster · gpu"
        )

    def test_metadata_queue_names_the_stage_host_not_the_selected_gpu(self):
        from hstream_workflow.setup_progress import summary

        stage = {
            "id": "prepare",
            "state": "queued",
            "reason": "(Resources)",
            "profile_id": "metadata",
            "resources": {"nodes": ["ripper"]},
        }
        rows = [
            {
                "node": "mini",
                "profile": "gpu",
                "state": "running",
                "passed": False,
                "finished": False,
                "status": {"nodes": [stage]},
            }
        ]
        value = summary(rows)["current"]
        self.assertIn("computer 1 of 1 · mini", value)
        self.assertIn("Waiting for Slurm to make ripper available", value)
        self.assertNotIn("make mini available", value)
        stage["resources"]["nodes"] = []
        value = summary(rows)["current"]
        self.assertIn(
            "Waiting for Slurm resources for: Prepare a private recording", value
        )
        self.assertNotIn("make mini available", value)

    def test_failed_test_explains_its_stage_without_using_other_stage_logs(self):
        saved = self.save()
        test_registry = self.root / "test-registry"
        test_registry.mkdir(mode=0o700)
        write_json(
            test_registry / "plan.json",
            {"source_identity": {"game_directory": str(self.root / "recordings/game")}},
        )
        prepared = {
            "revision": saved["revision"],
            "setup_features": runtime_setup.REQUIRED_FEATURES,
            "configuration": self.compile(),
            "tests": {"gpu/mini": {"registry": str(test_registry), "workflow": "test"}},
        }
        status = {
            "state": "failed",
            "owner_released": True,
            "nodes": [
                {"id": "baseline", "state": "succeeded", "attempts": [{"id": "old"}]},
                {
                    "id": "scan",
                    "state": "failed",
                    "reason": "Slurm stopped without a successful supervised native receipt: FAILED",
                    "attempts": [{"id": "current"}],
                },
                {"id": "complete", "state": "running", "attempts": [{"id": "cleanup"}]},
            ],
        }
        controller = Mock()
        controller.log.return_value = {
            "text": "ERROR from hmstitcher0: Video preparation failed: INTERNAL: Could not acquire an output buffer\n"
            "Cuda failure: status=2\nError(-1) in buffer allocation\n"
            "FATAL: Pipeline graceful stop did not finish within 13 s; shutdown is wedged.\n"
        }
        with patch.object(
            execution, "generation", return_value=(self.registry, prepared)
        ), patch.object(
            execution, "restore_test", return_value=(controller, status, None)
        ):
            result = execution.qualification_status(self.registry, tick=False)
            row = result["tests"][0]
            controller.log.assert_called_once_with("test", "scan")
            self.assertIn("Look for players in the video failed", row["next"])
            self.assertIn("GPU ran out of available memory", row["next"])
            self.assertIn("other GPU work", row["next"])
            self.assertIn(
                row["next"].splitlines()[0], result["test_progress"]["summary"]
            )
            self.assertFalse(row["passed"])
            self.assertFalse(result["tested"])

            # The process has failed but retirement has not completed yet.
            status.update(state="recovery", owner_released=False)
            row = execution.qualification_status(self.registry, tick=False)["tests"][0]
            self.assertIn("Wait for cleanup before testing again", row["next"])
            self.assertNotIn("then test again", row["next"])
            self.assertFalse(row["finished"])

            # An unreadable log must leave the known failed stage and scheduler cause visible.
            controller.log.side_effect = FileNotFoundError("No task log")
            row = execution.qualification_status(self.registry, tick=False)["tests"][0]
            self.assertIn("Look for players in the video failed", row["next"])
            self.assertIn("Slurm stopped", row["next"])
            self.assertNotIn("GPU ran out", row["next"])

            # Unresolved receipt/retirement is not itself proof that the native stage failed.
            status["nodes"][1].update(
                state="recovery", reason="Waiting for exact supervised receipt"
            )
            row = execution.qualification_status(self.registry, tick=False)["tests"][0]
            self.assertIn("Look for players in the video needs attention", row["next"])
            self.assertIn("Waiting for exact supervised receipt", row["next"])
            self.assertNotIn("failed:", row["next"])
            self.assertFalse(row["finished"])

    def test_failure_hints_ignore_recovered_errors_and_distinguish_host_memory(self):
        from hstream_workflow.setup_progress import failure_detail

        stage = {"id": "scan", "reason": "Slurm job failed"}
        recovered = (
            "CUDA error: out of memory\nFalling back to CPU\nCPU inference succeeded\n"
        )
        detail = failure_detail(
            stage,
            recovered
            + "ERROR from source0: Cannot open recording: Permission denied\n",
            finished=True,
        )
        self.assertIn("Permission denied", detail)
        self.assertNotIn("GPU", detail)
        self.assertNotIn("out of memory", detail)
        detail = failure_detail(stage, recovered, finished=True)
        self.assertIn("Slurm job failed", detail)
        self.assertNotIn("GPU", detail)
        detail = failure_detail(
            stage, '{"error":"Host allocator ran out of memory"}\n', finished=True
        )
        self.assertIn("Host allocator ran out of memory", detail)
        self.assertNotIn("GPU", detail)
        for error in ("CUDA error: out of memory", "hipErrorOutOfMemory"):
            self.assertIn(
                "GPU ran out of available memory",
                failure_detail(stage, json.dumps({"error": error}), finished=True),
            )
        for code in (200, 209):
            detail = failure_detail(
                stage,
                f"ERROR from hmstitcher0: CUDA kernel failed\nCuda failure: status={code}\n",
                finished=True,
            )
            self.assertIn("CUDA kernel failed", detail)
            self.assertNotIn("ran out of available memory", detail)
            self.assertNotIn("other GPU work", detail)
        detail = failure_detail(
            stage,
            "ERROR from hmstitcher0: Could not acquire an output buffer (GPU): not-negotiated (-4)\n",
            finished=True,
        )
        self.assertIn("not-negotiated", detail)
        self.assertIn("could not provide a video buffer", detail)
        self.assertNotIn("more available GPU memory", detail)

    def test_transport_errors_explain_legacy_profiles_without_nested_json(self):
        legacy = "Slurm profiles need a pinned runtime.worker; requalify legacy interpreter profiles"
        wrapped = json.dumps({"error": json.dumps({"error": legacy})})
        with self.assertRaises(WorkflowError) as raised:
            setup.run_readonly(
                [
                    sys.executable,
                    "-c",
                    "import sys; print(sys.argv[1], file=sys.stderr); sys.exit(2)",
                    wrapped,
                ],
                10,
            )
        message = str(raised.exception)
        self.assertIn("Prepare computers", message)
        self.assertIn("Test my computers", message)
        self.assertIn("Enable these computers", message)
        self.assertNotIn('{"error"', message)
        self.assertEqual(
            setup.readable_error('{"error": "Permission denied"}'), "Permission denied"
        )

    def test_start_before_apply_explains_required_steps_without_loading_legacy_config(
        self,
    ):
        self.save()
        config = self.compile()
        del config["profiles"]["gpu"]["runtime"]["worker"]
        write_json(self.registry / "config.json", config)
        with patch.object(execution, "run_readonly") as run:
            with self.assertRaisesRegex(WorkflowError, "Apply tested settings"):
                execution.start_service(self.registry, 30)
            run.assert_not_called()

    def test_missing_runtime_names_saved_folder_and_repair_action(self):
        old = self.root / "old-release"
        for cpu, action in (
            (True, "Use installed HStream for main server"),
            (False, "Advanced profile settings"),
        ):
            with self.assertRaises(WorkflowError) as raised:
                execution.inventory(str(old), cpu=cpu)
            self.assertIn(str(old), str(raised.exception))
            self.assertIn(action, str(raised.exception))
        old.mkdir()
        shutil.copyfile(sys.executable, old / "hstream-experiment-task")
        (old / "hstream-experiment-task").chmod(0o700)
        with self.assertRaises(WorkflowError) as raised:
            execution.inventory(str(old), cpu=True)
        self.assertIn("hstream-runtime-worker", str(raised.exception))
        self.assertIn("make deploy just succeeded", str(raised.exception))

    def test_discovery_resolves_installed_program_links_without_qualifying(self):
        binary = self.root / "commands"
        binary.mkdir()
        installation = self.root / "installed"
        (installation / "bin").mkdir(parents=True)
        for name in ("hstream-runtime-worker", "hstream-experiment-task"):
            program = installation / "bin" / name
            shutil.copyfile(sys.executable, program)
            program.chmod(0o700)
            (binary / name).symlink_to(program)
        for present in (True, False):
            if not present:
                (binary / "hstream-runtime-worker").unlink()
            output = subprocess.check_output(
                [sys.executable, "-c", setup.PROBE, "10"],
                env={**os.environ, "HOME": str(self.root), "PATH": str(binary)},
                text=True,
                timeout=15,
            )
            with patch.object(setup, "run_readonly", return_value=output):
                result = setup.discover("ripper", 10)
            self.assertEqual(
                result["installed_runtime"], str(installation) if present else None
            )
            self.assertFalse(result["ready"])

    def test_shared_storage_probe_needs_visible_marker_and_write_receipt(self):
        from hstream_workflow import setup_storage as storage

        self.save()

        def remote(argv, timeout):
            command = shlex.split(argv[-1])
            self.assertEqual(command[:2], ["python3", "-c"])
            if argv[-2] == "stubby":
                command[3] = str(self.root / "local-overlay/absent-marker")
            return subprocess.check_output(command, text=True, timeout=timeout)

        with patch.object(storage, "run_readonly", side_effect=remote):
            self.assertEqual(
                storage.check(self.registry, ["mini", "stubby"], 30, 2), ["stubby"]
            )
        with patch.object(storage, "run_readonly", return_value='{"shared":true}'):
            self.assertEqual(
                storage.check(self.registry, ["stubby"], 30, 1), ["stubby"]
            )
        self.assertFalse(list(self.registry.glob("setup-storage-*.json")))

    def storage_request(self):
        # Storage-only tests use simulated nodes. Never probe the local SSH config.
        helper = patch.object(execution, "check_setup_helper")
        self.addCleanup(helper.stop)
        helper.start()
        saved = self.save()
        target = self.root / "shared-registry"
        target.mkdir(mode=0o700)
        return {
            "action": "build",
            "registry": str(self.registry),
            **saved,
            "shared_registry": str(target),
            "timeout_seconds": 30,
            "defaults": self.defaults,
            "metadata_resources": self.cpu,
        }

    def test_unshared_registry_recovers_in_shared_storage_without_moving_history(self):
        from hstream_workflow import setup_storage as storage

        request = self.storage_request()
        write_json(self.registry / "retained-history.json", {"history": "unchanged"})

        stale = str(uuid4())
        game = self.root / "recordings/missing"
        entry = {
            "game": str(game),
            "directory": str(game / "_hockeymon/workflows" / stale),
            "plan_digest": "a" * 64,
        }
        write_json(
            self.registry / "registry.json",
            {
                "schema": 1,
                "workflows": {stale: entry},
                "reservations": {},
            },
        )

        def check(root, *args):
            return ["stubby"] if Path(root) == self.registry else []

        with patch.object(storage, "check", side_effect=check):
            moved, message = storage.prepare(request)
            repeated, _ = storage.prepare(request)
        self.assertEqual(moved, repeated)
        self.assertEqual(moved["registry"], request["shared_registry"])
        self.assertIn("Created shared settings", message)
        self.assertEqual(
            read_json(self.registry / ("unavailable-" + stale + ".json")), entry
        )
        self.assertEqual(read_json(self.registry / "registry.json")["workflows"], {})
        self.assertFalse(game.exists())
        self.assertEqual(setup.SetupStore(self.registry).read()["draft"], self.draft)
        self.assertEqual(
            read_json(self.registry / "retained-history.json"), {"history": "unchanged"}
        )
        loaded = setup.handle_request(
            {"action": "load", "registry": str(self.registry)}
        )
        self.assertEqual(loaded["draft"], moved["draft"])
        self.assertEqual(loaded["progress"]["revision"], moved["revision"])
        self.assertFalse(loaded["progress"]["installed"])
        # Editing the original choices supersedes the old relocation reference.
        changed = copy.deepcopy(self.draft)
        changed["profiles"]["gpu"]["label"] = "New original choices"
        setup.SetupStore(self.registry).save(changed, request["revision"])
        self.assertEqual(storage.recovered(self.registry)["draft"], changed)

    def test_truncated_relocated_draft_recovers_from_the_source(self):
        from hstream_workflow import setup_storage as storage

        request = self.storage_request()
        target = Path(request["shared_registry"])
        with patch.object(
            storage, "check", side_effect=lambda root, *args: ["mini"] if root == self.registry else []
        ):
            moved, _ = storage.prepare(request)
            (target / "setup.json").write_bytes(b"{")
            loaded = setup.handle_request({"action": "load", "registry": str(self.registry)})
            self.assertEqual(loaded["revision"], request["revision"])
            self.assertEqual(loaded["draft"], self.draft)
            self.assertEqual((target / "setup.json").read_bytes(), b"{")
            repaired, _ = storage.prepare(request)
        self.assertEqual(repaired["registry"], moved["registry"])
        self.assertEqual(storage.recovered(self.registry)["revision"], moved["revision"])
        (backup,) = target.glob("setup-before-*.json")
        self.assertEqual(backup.read_bytes(), b"{")

    def test_relocation_preserves_existing_destination_and_concurrent_edits(self):
        from hstream_workflow import setup_storage as storage

        request = self.storage_request()
        target = Path(request["shared_registry"])
        existing = {**self.draft, "registry": str(target), "server": "another-server"}
        setup.SetupStore(target).save(existing, None)

        def check(root, *args):
            return ["stubby"] if Path(root) == self.registry else []

        with patch.object(storage, "check", side_effect=check):
            moved, _ = storage.prepare(request)
        self.assertNotEqual(moved["registry"], str(target))
        self.assertEqual(setup.SetupStore(target).read()["draft"], existing)
        (self.registry / "setup-location.json").unlink()

        def changed(root, *args):
            if Path(root) != self.registry:
                draft = {**self.draft, "server": "edited"}
                setup.SetupStore(self.registry).save(draft, request["revision"])
            return check(root)

        with patch.object(storage, "check", side_effect=changed):
            with self.assertRaisesRegex(WorkflowError, "choices changed"):
                storage.prepare(request)
        self.assertFalse((self.registry / "setup-location.json").exists())

    def test_existing_shared_setup_resumes_without_adopting_broken_old_history(self):
        from hstream_workflow import setup_storage as storage

        request = self.storage_request()
        target = Path(request["shared_registry"])
        existing = setup.SetupStore(target).save(
            {**self.draft, "registry": str(target)}, None
        )
        ledger = {
            "schema": 1,
            "reservations": {},
            "workflows": {
                "old-run": {
                    "game": "/recordings/old-game",
                    "directory": "/missing/old-run",
                }
            },
        }
        write_json(self.registry / "registry.json", ledger)
        write_json(target / "retained-history.json", {"keep": True})
        with patch.object(storage, "check", side_effect=[["stubby"], []]), patch.object(
            execution, "idle", side_effect=AssertionError("Must not adopt old history")
        ), locked(self.registry / "controller-service.lock"):
            resumed, message = storage.prepare(request)
        self.assertEqual(resumed["registry"], str(target))
        self.assertEqual(resumed["revision"], existing["revision"])
        self.assertEqual(resumed["draft"], existing["draft"])
        self.assertIn("Recovered your existing shared setup", message)
        self.assertFalse((self.registry / "setup-location.json").exists())
        self.assertEqual(read_json(self.registry / "registry.json"), ledger)
        self.assertEqual(read_json(target / "retained-history.json"), {"keep": True})

    def test_setup_continues_past_missing_recording_history(self):
        from hstream_workflow.controller import Controller

        self.save()
        game = self.root / "recordings/old-game"
        workflow = str(uuid4())
        directory = game / "_hockeymon/workflows" / workflow
        entry = {
            "game": str(game),
            "directory": str(directory),
            "plan_digest": "a" * 64,
        }
        ledger = {"schema": 1, "reservations": {}, "workflows": {workflow: entry}}
        path = self.registry / "registry.json"
        write_json(path, ledger)
        # Historical rows alone do not keep this registry from being used.
        for pending in (None, False, True):
            if pending is not None:
                entry["ownership_pending"] = pending
            write_json(path, ledger)
            self.assertEqual(execution.idle(self.registry), [workflow])
        del entry["ownership_pending"]
        write_json(path, ledger)
        game.mkdir(parents=True)
        self.assertEqual(execution.idle(self.registry), [workflow])
        self.assertEqual(read_json(path), ledger)
        self.assertFalse(directory.exists())
        # A recording claim stays with its game. Archiving a missing reference
        # cannot clear it or publish anything on behalf of its former workflow.
        claim = game / "_hockeymon/game-operation.yaml"
        claim.parent.mkdir()
        claim.write_text("retained")
        with patch.object(
            Controller, "_native", side_effect=AssertionError("No game operation")
        ):
            self.assertEqual(execution.idle(self.registry), [workflow])
        self.assertEqual(claim.read_text(), "retained")
        claim.unlink()
        directory.mkdir(parents=True, mode=0o700)
        state = {
            "workflow_id": workflow,
            "plan_digest": entry["plan_digest"],
            "nodes": {"render": {"state": "ready"}},
        }
        write_json(directory / "state.json", state)
        self.assertEqual(execution.idle(self.registry), [workflow])
        write_json(directory / "state.json", {**state, "nodes": {}})
        self.assertEqual(execution.idle(self.registry), [workflow])
        state["nodes"]["render"]["state"] = "succeeded"
        write_json(directory / "state.json", state)
        execution.idle(self.registry)
        (directory / "state.json").unlink()
        entry["ownership_pending"] = True
        write_json(path, ledger)
        self.assertEqual(execution.idle(self.registry), [workflow])
        entry["ownership_pending"] = False
        write_json(path, ledger)
        execution.idle(self.registry)
        ledger["reservations"]["in-use"] = {"workflow_id": workflow}
        write_json(path, ledger)
        with self.assertRaisesRegex(WorkflowError, "running experiments"):
            execution.idle(self.registry)
        self.assertEqual(read_json(path), ledger)

    def test_setup_leaves_renamed_recordings_and_their_claims_in_place(self):
        self.save()
        workflow = str(uuid4())
        original = self.root / "recordings/old-spelling"
        directory = (
            self.root / "recordings/corrected-name/_hockeymon/workflows" / workflow
        )
        directory.mkdir(mode=0o700, parents=True)
        plan = {"workflow_id": workflow, "stages": [{"id": "render"}]}
        entry = {
            "game": str(original),
            "directory": str(original / "_hockeymon/workflows" / workflow),
            "plan_digest": digest(plan),
        }
        ledger = {"schema": 1, "reservations": {}, "workflows": {workflow: entry}}
        write_json(self.registry / "registry.json", ledger)
        owner = {"workflow_id": workflow, "game": str(original), "released": False}
        state = {
            "workflow_id": workflow,
            "plan_digest": digest(plan),
            "nodes": {"render": {"state": "succeeded"}},
        }
        write_json(directory / "owner.json", owner)
        write_json(directory / "state.json", state)
        write_json(directory / "plan.json", plan)
        self.assertEqual(execution.idle(self.registry), [workflow])
        # An empty replacement directory cannot reactivate the relocated run.
        original.mkdir()
        self.assertEqual(execution.idle(self.registry), [workflow])
        archive = self.root / "recordings/archive"
        archive.mkdir()
        recording = directory.parents[2]
        recording.rename(archive / "renamed")
        self.assertEqual(execution.idle(self.registry), [workflow])
        (archive / "renamed").rename(recording)
        original.rmdir()
        unrelated = self.root / "recordings/unrelated"
        unrelated.mkdir()
        (unrelated / "_hockeymon").touch()
        hidden = self.root / "recordings/private"
        hidden.mkdir(mode=0)
        self.addCleanup(hidden.chmod, 0o700)
        owner["released"] = True
        write_json(directory / "owner.json", owner)
        execution.idle(self.registry)
        claim = recording / "_hockeymon/game-operation.yaml"
        claim.write_text("retained")
        self.assertEqual(execution.idle(self.registry), [workflow])
        self.assertEqual(claim.read_text(), "retained")
        state["nodes"]["render"]["state"] = "failed"
        write_json(directory / "state.json", state)
        self.assertEqual(execution.idle(self.registry), [workflow])
        self.assertEqual(read_json(self.registry / "registry.json"), ledger)
        self.assertFalse(original.exists())

    def test_shared_recovery_rechecks_relocation_under_destination_lock(self):
        from hstream_workflow import setup_storage as storage

        request = self.storage_request()
        target = Path(request["shared_registry"])
        existing = setup.SetupStore(target).save(
            {**self.draft, "registry": str(target)}, None
        )

        @contextmanager
        def relocating_lock(path, **kwargs):
            if (
                Path(path) == target / "setup.lock"
                and not (target / "setup-location.json").exists()
            ):
                write_json(
                    target / "setup-location.json",
                    {
                        "source_revision": existing["revision"],
                        "registry": str(self.registry),
                    },
                )
            with locked(path, **kwargs):
                yield

        with patch.object(
            storage,
            "check",
            side_effect=lambda path, *args: ["stubby"] if path == self.registry else [],
        ), patch.object(storage, "locked", relocating_lock):
            resumed, _ = storage.prepare(request)
        self.assertNotEqual(resumed["registry"], str(target))
        self.assertTrue((target / "setup-location.json").exists())

    def test_remote_build_refuses_a_draft_relocated_after_recovery(self):
        request = self.storage_request()
        target = Path(request["shared_registry"])
        setup.SetupStore(target).save({**self.draft, "registry": str(target)}, None)
        write_json(
            self.registry / "setup-location.json",
            {"source_revision": request["revision"], "registry": str(target)},
        )
        with patch.object(runtime_setup, "prepare") as prepare:
            with self.assertRaisesRegex(WorkflowError, "setup moved"):
                execution.execute(
                    {**request, "on_server": True, "challenge": "fixture"}
                )
        prepare.assert_not_called()

    def test_relocation_keeps_active_controller_and_unfinished_test_state(self):
        from hstream_workflow import setup_storage as storage

        request = self.storage_request()
        with patch.object(storage, "check", side_effect=[["stubby"], []]):
            with locked(self.registry / "controller-service.lock"):
                with self.assertRaisesRegex(WorkflowError, "Stop the controller"):
                    storage.prepare(request)
        self.assertFalse((self.registry / "setup-location.json").exists())
        write_json(self.registry / "setup-build.json", {"generation": "fixture"})
        setup.SetupStore(Path(request["shared_registry"])).save(
            {**self.draft, "registry": request["shared_registry"]}, None
        )
        with patch.object(storage, "check", side_effect=[["stubby"], []]), patch.object(
            execution,
            "generation",
            return_value=(self.root, {"tests": {"gpu/stubby": {}}}),
        ), patch.object(
            execution, "remote", return_value={"tests": [{"finished": False}]}
        ) as remote:
            with self.assertRaisesRegex(WorkflowError, "unfinished sample"):
                storage.prepare(request)
        self.assertFalse(remote.call_args.args[0]["tick"])
        self.assertFalse((self.registry / "setup-location.json").exists())

    def test_delayed_relocation_cannot_replace_recovered_edits(self):
        from hstream_workflow import setup_storage as storage

        request = self.storage_request()
        target = Path(request["shared_registry"])

        def concurrent_move(root, *args):
            if root == self.registry:
                return ["stubby"]
            moved = setup.SetupStore(target).save(
                {**self.draft, "registry": str(target), "server": "edited-server"}, None
            )
            write_json(
                self.registry / "setup-location.json",
                {"source_revision": request["revision"], "registry": str(target)},
            )
            return []

        with patch.object(storage, "check", side_effect=concurrent_move):
            with self.assertRaisesRegex(WorkflowError, "Setup moved"):
                storage.prepare(request)
        self.assertEqual(
            storage.recovered(self.registry)["draft"]["server"], "edited-server"
        )
        self.assertEqual(list(self.root.glob("shared-registry-*")), [])

    def test_relocation_never_reuses_a_destination_that_redirects_back(self):
        from hstream_workflow import setup_storage as storage

        request = self.storage_request()
        target = Path(request["shared_registry"])
        existing = setup.SetupStore(target).save(
            {**self.draft, "registry": str(target)}, None
        )
        pointer = {
            "source_revision": existing["revision"],
            "registry": str(self.registry),
        }
        write_json(target / "setup-location.json", pointer)
        with patch.object(storage, "check", side_effect=[["stubby"], [], []]):
            moved, _ = storage.prepare(request)
        self.assertNotEqual(moved["registry"], str(target))
        self.assertEqual(storage.recovered(self.registry)["draft"], moved["draft"])
        self.assertEqual(setup.SetupStore(target).read(), existing)
        self.assertEqual(read_json(target / "setup-location.json"), pointer)

    def test_relocation_requires_legacy_controller_retirement_on_its_host(self):
        from hstream_workflow import setup_storage as storage
        from hstream_workflow.processes import host_identity, process_identity

        request = self.storage_request()
        identity = {**host_identity(), **process_identity(os.getpid())}
        heartbeat = self.registry / "heartbeat.json"

        def remote(argv, timeout):
            self.assertEqual(argv[-2], self.draft["server"])
            return subprocess.check_output(
                shlex.split(argv[-1]), text=True, timeout=timeout
            )

        for changed in ({}, {"host": "another-host"}):
            write_json(heartbeat, {**identity, **changed})
            with patch.object(
                storage, "check", side_effect=[["stubby"], []]
            ), patch.object(storage, "run_readonly", side_effect=remote):
                with self.assertRaisesRegex(WorkflowError, "Stop the previous"):
                    storage.prepare(request)
            self.assertFalse((self.registry / "setup-location.json").exists())
        write_json(heartbeat, {**identity, "boot_id": "retired-boot"})
        with patch.object(storage, "check", side_effect=[["stubby"], []]), patch.object(
            storage, "run_readonly", side_effect=remote
        ):
            moved, _ = storage.prepare(request)
        self.assertEqual(moved["registry"], request["shared_registry"])

    def test_recovered_setup_locations_reject_cycles(self):
        from hstream_workflow import setup_storage as storage

        request = self.storage_request()
        target = Path(request["shared_registry"])
        other = setup.SetupStore(target).save(
            {**self.draft, "registry": str(target)}, None
        )
        write_json(
            self.registry / "setup-location.json",
            {"source_revision": request["revision"], "registry": str(target)},
        )
        write_json(
            target / "setup-location.json",
            {"source_revision": other["revision"], "registry": str(self.registry)},
        )
        with self.assertRaisesRegex(WorkflowError, "loop"):
            storage.recovered(self.registry)

    def installed_fixture(self, name):
        root = self.root / name
        (root / "bin").mkdir(parents=True)
        header = bytearray(20)
        header[:4] = b"\x7fELF"
        header[5] = 1
        header[18:20] = (62).to_bytes(2, "little")
        for program in (
            "hstream-runtime-worker",
            "hstream-experiment-task",
            "hstream-cli",
            "hstream-job",
        ):
            target = root / "bin" / program
            target.write_bytes(header + name.encode())
            target.chmod(0o755)
        (root / "configs").mkdir()
        (root / "configs/ds_hockey_app_config.yaml").write_text("settings: {}")
        (root / "lib").mkdir()
        (root / "lib/library.so.1").write_bytes(b"library")
        (root / "lib/library.so").symlink_to("library.so.1")
        return root

    def test_package_inventory_includes_effective_scoreboard_layout(self):
        root = self.installed_fixture("layout-package")
        active = root / "configs/scoreboard-layouts"
        active.mkdir()
        (active / "vallco.json").write_bytes(b"local")
        (active / "backup.json").write_bytes(b"private")
        files = [
            root / "bin/hstream-runtime-worker",
            root / "share/scoreboard-layouts/vallco.json",
            root / "share/scoreboard-layouts/deleted.json",
        ]
        listing = Mock(returncode=0, stdout="\n".join(map(str, files)))
        with (
            patch.object(runtime_setup.shutil, "which", return_value="/usr/bin/dpkg-query"),
            patch.object(runtime_setup.subprocess, "run", return_value=listing),
        ):
            self.assertEqual(runtime_setup.payload_paths(root), files + [active / "vallco.json"])

    def test_prepare_uses_deployment_without_copying_or_retaining_old_bytes(self):
        installation = self.installed_fixture("installed")
        owned = list(installation.rglob("*"))
        paths = {
            name: str(installation / "bin" / name)
            for name in ("hstream-runtime-worker", "hstream-experiment-task")
        }
        with (
            patch.object(runtime_setup.shutil, "which", side_effect=paths.get),
            patch.object(runtime_setup, "payload_paths", return_value=owned),
        ):
            first = runtime_setup.snapshot(
                self.registry, str(self.root / "missing"), cpu=False
            )
            with Path(first["task"]).open("ab") as output:
                output.write(b"new deployment")
            second = runtime_setup.snapshot(self.registry, str(installation), cpu=False)
        self.assertEqual(first, second)
        self.assertEqual(first["runtime"]["root"], str(installation))
        self.assertEqual(first["runtime"]["files"], {})
        self.assertEqual(first["runtime"]["installation"], "deployed")
        self.assertEqual(first["runtime"]["architecture"], "native")
        self.assertFalse((self.registry / "setup-runtimes").exists())

    @unittest.skipUnless(shutil.which("cc"), "C compiler is unavailable")
    def test_prepared_task_and_admission_use_updated_deployment_libraries(self):
        from hstream_workflow import executor
        from hstream_workflow.controller import Controller

        installation = self.installed_fixture("installed")
        (installation / "lib/gst-plugins").mkdir()
        (installation / "lib/gst-plugins/plugin.so").write_bytes(b"plugin")
        library = self.root / "library.c"
        library.write_text("int value(void) { return 17; }")
        subprocess.run(
            [
                "cc",
                "-shared",
                "-fPIC",
                str(library),
                "-o",
                str(installation / "lib/libretained.so"),
            ],
            check=True,
        )
        external = self.root / "vendor"
        external.mkdir()
        library.write_text("int external(void) { return 0; }")
        subprocess.run(
            [
                "cc",
                "-shared",
                "-fPIC",
                str(library),
                "-o",
                str(external / "libexternal.so"),
            ],
            check=True,
        )
        program = self.root / "task.c"
        program.write_text(r"""#include <stdio.h>
#include <string.h>
#include <stdlib.h>
extern int value(void);
extern int external(void);
int main(int argc, char** argv) {
  if (argc > 1 && strcmp(argv[1], "--admission") == 0) {
    printf("{\"value\": %d, \"versioned_plugins\": %d}", value() + external(), getenv("GST_PLUGIN_PATH_1_0") != NULL);
    return 0;
  }
  return value() + external();
}
""")
        subprocess.run(
            [
                "cc",
                str(program),
                "-L" + str(installation / "lib"),
                "-lretained",
                "-L" + str(external),
                "-lexternal",
                "-Wl,-rpath," + str(installation / "lib"),
                "-o",
                str(installation / "bin/hstream-experiment-task"),
            ],
            check=True,
        )
        native_worker = os.environ.get("HSTREAM_RUNTIME_WORKER")
        if native_worker:
            shutil.copyfile(native_worker, installation / "bin/hstream-runtime-worker")
            (installation / "bin/hstream-runtime-worker").chmod(0o755)
            guard = Path(native_worker).parent / "hstream-process-guard"
            if guard.is_file():
                shutil.copyfile(guard, installation / "bin/hstream-process-guard")
                (installation / "bin/hstream-process-guard").chmod(0o755)
        prepared = runtime_setup.snapshot(self.registry, str(installation), cpu=False)
        # A subsequent deployment changes the absolute prefix embedded in ELF.
        library.write_text("int value(void) { return 23; }")
        subprocess.run(
            [
                "cc",
                "-shared",
                "-fPIC",
                str(library),
                "-o",
                str(installation / "lib/libretained.so"),
            ],
            check=True,
        )
        with patch.dict(
            os.environ,
            {
                "LD_LIBRARY_PATH": str(external) + ":" + str(installation / "lib"),
                "GST_PLUGIN_PATH_1_0": "/unrelated/plugins",
                "HSTREAM_SETUP_TEST_SECRET": "never write to a worker request",
            },
        ):
            self.assertEqual(
                subprocess.run([prepared["task"]], check=False).returncode, 23
            )
            profile = self.compile()["profiles"]["gpu"]
            profile.update(runtime=prepared["runtime"], task_command=[prepared["task"]])
            attempt = self.root / "attempt"
            attempt.mkdir(mode=0o700)
            for name in ("request.json", "profile.json", "settings.json"):
                write_json(attempt / name, {})
            request = {
                "attempt_id": "8fafb25a-9c58-48a2-827c-2f32e0e071a0",
                "workflow_id": "workflow",
                "epoch": 1,
                "runtime": {},
            }
            executor.prepare(
                attempt,
                request,
                profile,
                self.defaults,
                {"attempt_id": "8fafb25a-9c58-48a2-827c-2f32e0e071a0"},
            )
            spec = read_json(attempt / "worker/request.json")["batch"]["spec"]
            child_environment = dict(os.environ)
            for key in spec["unset_environment"]:
                child_environment.pop(key, None)
            child_environment.update(spec["environment"])
            result = subprocess.run(spec["argv"], env=child_environment, check=False)
            self.assertEqual(result.returncode, 23)
            admitted = read_json(attempt / "worker/request.json")
            self.assertNotIn("architecture", admitted)
            self.assertIn(prepared["task"], admitted["resolve_files"])
            self.assertEqual(
                set(admitted["files"]),
                {
                    str(attempt / name)
                    for name in ("request.json", "profile.json", "settings.json")
                },
            )
            if native_worker:
                completed = subprocess.run(
                    [
                        str(installation / "bin/hstream-runtime-worker"),
                        "--request",
                        str(attempt / "worker/request.json"),
                    ],
                    capture_output=True,
                    timeout=15,
                )
                result = read_json(attempt / "worker/result.json")
                self.assertTrue(result["stopped"], completed.stderr.decode())
                self.assertTrue(result["tasks"], result)
                self.assertEqual(
                    next(iter(result["tasks"].values()))["returncode"], 23, result
                )
            profile["executor"] = "local"
            profile["resources"]["gpus"] = 0
            profile["runtime"]["storage_namespace"] = "retained"
            controller = Controller.__new__(Controller)
            controller.config = {
                "admission_profile": "metadata",
                "profiles": {"metadata": profile},
            }
            controller.defaults = self.defaults
            self.assertIn("GST_PLUGIN_PATH_1_0", spec["unset_environment"])
            self.assertEqual(
                controller._native(attempt, "inspect", {}),
                {"value": 23, "versioned_plugins": 0},
            )
            self.assertNotIn("HSTREAM_SETUP_TEST_SECRET", spec["environment"])

    def test_prepare_does_not_copy_even_when_copying_is_unavailable(self):
        installation = self.installed_fixture("installed")
        with patch.object(
            runtime_setup.shutil, "copyfileobj", side_effect=OSError("copy forbidden")
        ):
            result = runtime_setup.snapshot(self.registry, str(installation), cpu=False)
        self.assertEqual(
            result["task"], str(installation / "bin/hstream-experiment-task")
        )
        self.assertFalse((self.registry / "setup-runtimes").exists())

    def test_slurm_requests_one_available_pool_node_instead_of_every_node(self):
        from types import SimpleNamespace
        from hstream_workflow import slurm
        profile = self.compile()["profiles"]["gpu"]
        profile["resources"]["gres"] = "gpu:1"
        root = self.root / "allocation"
        root.mkdir(mode=0o700)
        write_json(root / "submission.json", {"backend": "slurm", "name": "test-pool", "attempt_id": "attempt"})
        commands = []
        def execute(argv, timeout):
            commands.append(argv)
            if argv[0] == "scontrol":
                return SimpleNamespace(stdout="ClusterName = local\nProctrackType = proctrack/cgroup\nTaskPlugin = task/cgroup\n")
            if argv[0] == "sinfo":
                return SimpleNamespace(stdout="mini\nmeshy\nstubby\n")
            self.assertEqual(argv[0], "sbatch")
            return SimpleNamespace(stdout="41;local\n")
        with patch.object(slurm, "run_command", side_effect=execute):
            slurm.submit(root, profile, ["/installed/bin/hstream-runtime-worker"], 30)
        submitted = commands[-1]
        self.assertIn("--nodes=1", submitted)
        self.assertIn("--gres=gpu:1", submitted)
        self.assertIn("--exclude=stubby", submitted)
        self.assertFalse(any(arg.startswith("--nodelist=") for arg in submitted))

    def test_any_gpu_is_one_pool_across_deployed_architectures(self):
        self.draft["profiles"]["gpu"].update(
            gres="gpu:1", nodes=["mini", "monster", "stubby"]
        )

        def installed(cpu):
            task, runtime = self.inspect("/opt/hstream", cpu=cpu)
            runtime.update(
                installation="deployed",
                files={},
                architecture="x86_64" if cpu else "native",
            )
            return {
                "source": "/opt/hstream",
                "task": task,
                "runtime": runtime,
                "features": runtime_setup.REQUIRED_FEATURES,
                "gpu_supported": not cpu,
            }

        with (
            patch.object(runtime_setup, "snapshot", return_value=installed(True)),
            patch.object(
                runtime_setup, "from_node", side_effect=lambda *args: installed(False)
            ),
            patch.object(
                runtime_setup,
                "require_current_task",
                side_effect=lambda value, *args: value,
            ),
            patch.object(
                runtime_setup,
                "run_readonly",
                return_value="mini|gpu|gpu:rtx5090:1\nmonster|gpu|gpu:rtx4090:1\nstubby|gpu|gpu:orin:1\n",
            ),
        ):
            draft, prepared, _ = runtime_setup.prepare(self.registry, self.draft, 30, 3)
        config = execution.compile_configuration(
            draft, self.defaults, self.cpu, prepared=prepared
        )
        self.assertEqual(set(config["profiles"]), {"metadata", "gpu"})
        profile = config["profiles"]["gpu"]
        self.assertEqual(profile["resources"]["gres"], "gpu:1")
        self.assertEqual(profile["resources"]["nodes"], ["mini", "monster", "stubby"])
        self.assertEqual(profile["runtime"]["architecture"], "native")
        self.assertEqual(profile["runtime"]["files"], {})
        from hstream_workflow.schema import validate_profile

        validate_profile(profile)

    def test_preparation_groups_builds_and_preserves_logical_capacity(self):
        self.save()
        self.draft["profiles"]["all-gpus"] = copy.deepcopy(
            self.draft["profiles"]["gpu"]
        )
        self.draft["profiles"]["all-gpus"]["concurrency"] = 8
        self.draft["profiles"]["all-gpus"]["nodes"].append("monster")

        def installed(root, cpu):
            task, runtime = self.inspect(root, cpu=cpu)
            return {
                "source": "/opt/hstream",
                "task": task,
                "runtime": runtime,
                "features": runtime_setup.REQUIRED_FEATURES,
            }

        def node(registry, name, preferred, timeout, deployment_nodes):
            self.assertEqual(deployment_nodes, ["meshy", "mini", "monster", "ripper"])
            return installed(
                "/shared/old-os" if name == "monster" else "/shared/new-os", False
            )

        with patch.object(
            runtime_setup, "snapshot", return_value=installed("/shared/cpu", True)
        ), patch.object(runtime_setup, "from_node", side_effect=node), patch.object(
            runtime_setup,
            "run_readonly",
            return_value="mini|gpu|gpu:rtx5090:1\nmeshy|gpu|gpu:rtx5090:1\nmonster|gpu|gpu:rtx5090:1\n",
        ), patch.object(
            runtime_setup,
            "require_current_task",
            side_effect=lambda value, timeout, deployment_nodes: value,
        ):
            draft, prepared, messages = runtime_setup.prepare(
                self.registry, self.draft, 30, 3
            )
        self.assertEqual(self.draft["profiles"]["all-gpus"]["concurrency"], 8)
        self.assertEqual(draft["profiles"]["all-gpus"]["concurrency"], 3)
        self.assertEqual(draft["profiles"]["gpu"]["runtime_root"], "/opt/hstream")
        config = execution.compile_configuration(
            draft, self.defaults, self.cpu, prepared=prepared
        )
        profiles = [
            profile for key, profile in config["profiles"].items() if key != "metadata"
        ]
        self.assertEqual(len(profiles), 3)
        self.assertEqual(len({profile["pool"] for profile in profiles}), 1)
        self.assertEqual(
            {node for profile in profiles for node in profile["resources"]["nodes"]},
            {"mini", "meshy", "monster"},
        )
        for profile in profiles:
            for node in profile["resources"]["nodes"]:
                self.assertEqual(
                    profile["qualified_nodes"][node]["runtime_identity"],
                    profile["runtime"],
                )
                self.assertEqual(
                    profile["runtime"]["root"],
                    "/shared/old-os" if node == "monster" else "/shared/new-os",
                )
        self.assertTrue(messages)
        write_json(self.registry / "config.json", config)
        self.assertEqual(load_config(self.registry), config)

    def test_repaired_draft_commits_only_after_validated_build(self):
        saved = self.save()
        repaired = copy.deepcopy(self.draft)
        repaired["profiles"]["gpu"]["runtime_root"] = "/opt/hstream"
        request = {
            "revision": saved["revision"],
            "defaults": self.defaults,
            "metadata_resources": self.cpu,
        }
        with patch.object(
            execution,
            "compile_configuration",
            side_effect=WorkflowError("invalid configuration"),
        ):
            with self.assertRaisesRegex(WorkflowError, "invalid configuration"):
                execution.build(
                    self.registry, request, prepared={}, repaired_draft=repaired
                )
        self.assertEqual(setup.SetupStore(self.registry).read(), saved)
        with patch.object(
            execution, "compile_configuration", return_value=self.compile()
        ):
            result = execution.build(
                self.registry, request, prepared=self.verified, repaired_draft=repaired
            )
        self.assertEqual(result["draft"], repaired)
        self.assertEqual(result["revision"], digest(repaired))
        self.assertTrue(setup.progress(self.registry)["build_current"])

    def test_concurrent_edit_wins_over_runtime_preparation(self):
        saved = self.save()
        changed = copy.deepcopy(self.draft)
        changed["server"] = "another-server"
        configuration = self.compile()

        def compile_after_edit(*args, **kwargs):
            setup.SetupStore(self.registry).save(changed, saved["revision"])
            return configuration

        with patch.object(
            execution, "compile_configuration", side_effect=compile_after_edit
        ):
            with self.assertRaisesRegex(WorkflowError, "another window"):
                execution.build(
                    self.registry,
                    {
                        "revision": saved["revision"],
                        "defaults": self.defaults,
                        "metadata_resources": self.cpu,
                    },
                    prepared={},
                    repaired_draft=self.draft,
                )
        self.assertEqual(setup.SetupStore(self.registry).read()["draft"], changed)
        self.assertFalse((self.registry / "setup-build.json").exists())

    def test_build_error_identifies_the_profile_with_a_missing_compute_installation(
        self,
    ):
        self.draft["profiles"]["gpu"]["runtime_root"] = str(self.root / "missing-gpu")

        def inspect(root, *, cpu):
            return (
                self.inspect(root, cpu=True)
                if cpu
                else execution.inventory(root, cpu=False)
            )

        with self.assertRaises(WorkflowError) as raised:
            execution.compile_configuration(
                self.draft, self.defaults, self.cpu, inspect
            )
        self.assertIn("Fast computers:", str(raised.exception))
        self.assertIn("Advanced profile settings", str(raised.exception))

    def test_save_response_cannot_borrow_a_concurrent_writers_revision(self):
        second = copy.deepcopy(self.draft)
        second["profiles"]["gpu"]["label"] = "Another window"

        @contextmanager
        def competing_save(path):
            with locked(path):
                yield
            with locked(path):
                write_json(self.registry / "setup.json", second)

        with patch.object(setup, "locked", competing_save):
            first = self.save()
        self.assertEqual(first["draft"], self.draft)
        self.assertEqual(first["revision"], digest(self.draft))
        self.assertEqual(setup.SetupStore(self.registry).read()["draft"], second)
        with self.assertRaisesRegex(WorkflowError, "another window"):
            setup.SetupStore(self.registry).save(self.draft, first["revision"])

    def test_builder_produces_complete_native_configuration_and_aliases_share_capacity(
        self,
    ):
        self.save()
        self.draft["profiles"]["mini-only"] = copy.deepcopy(
            self.draft["profiles"]["gpu"]
        )
        self.draft["profiles"]["mini-only"]["nodes"] = ["mini"]
        config = self.compile()
        write_json(self.registry / "config.json", config)
        self.assertEqual(load_config(self.registry), config)
        self.assertEqual(
            config["profiles"]["gpu"]["pool"], config["profiles"]["mini-only"]["pool"]
        )
        self.draft["profiles"]["mini-only"]["concurrency"] = 5
        with self.assertRaisesRegex(WorkflowError, "same parallel"):
            self.compile()

    def test_drafts_cannot_supply_commands_or_fabricated_qualification(self):
        for mutate in (
            lambda d: d.update(server="ripper; touch /tmp/injected"),
            lambda d: d["profiles"]["gpu"].update(qualified_nodes={"mini": {}}),
            lambda d: d["profiles"]["gpu"].update(gres="gpu:1\n--wrap=bad"),
        ):
            draft = copy.deepcopy(self.draft)
            mutate(draft)
            with self.assertRaises(WorkflowError):
                setup.validate_draft(draft)

    def test_build_is_private_resumable_and_cannot_be_activated_before_tests(self):
        saved = self.save()
        config = self.compile()
        with patch.object(execution, "compile_configuration", return_value=config):
            result = execution.build(
                self.registry,
                {
                    "revision": saved["revision"],
                    "defaults": self.defaults,
                    "metadata_resources": self.cpu,
                },
                prepared=self.verified,
            )
        self.assertFalse((self.registry / "config.json").exists())
        status = execution.qualification_status(self.registry, tick=False)
        progress = setup.handle_request(
            {"action": "load", "registry": str(self.registry)}
        )["progress"]
        self.assertTrue(progress["has_build"])
        self.assertTrue(progress["build_current"])
        self.assertFalse(progress["applied"])
        self.assertFalse(progress["installed"])
        self.assertFalse(status["tested"])
        self.assertEqual([row["node"] for row in status["tests"]], ["mini", "meshy"])
        with self.assertRaisesRegex(WorkflowError, "Every computer"):
            execution.activate(self.registry)
        self.assertEqual(
            execution.generation(self.registry)[0].name, result["generation"]
        )
        changed = copy.deepcopy(self.draft)
        changed["profiles"]["gpu"]["label"] = "Edited after building"
        setup.SetupStore(self.registry).save(changed, saved["revision"])
        self.assertFalse(setup.progress(self.registry)["build_current"])

    def test_qualification_runs_only_a_bounded_native_probe_on_one_explicit_node(self):
        plan = execution.test_plan(
            self.compile(),
            "gpu",
            "mini",
            self.root / "game",
            {"schema": 1, "source_path": "", "values": {}},
            60,
        )
        self.assertEqual(plan["profiles"]["gpu"]["resources"]["nodes"], ["mini"])
        self.assertEqual(
            set(stage["kind"] for stage in plan["stages"]),
            {"experiment-probe"},
        )
        self.assertTrue(
            all("catalog_key" not in stage["inputs"] for stage in plan["stages"])
        )
        self.assertEqual(len(plan["stages"]), 1)
        self.assertEqual(plan["stages"][0]["inputs"], {})
        self.assertEqual(plan["profiles"]["gpu"]["resources"]["time_seconds"], 30)
        self.assertEqual(plan["limits"]["max_parallel"], 1)

    def test_copied_runtime_setup_requires_preparation_even_when_applied(self):
        saved = self.save()
        config = self.compile()
        built = {"revision": saved["revision"], "configuration": config,
                 "setup_features": runtime_setup.REQUIRED_FEATURES}
        write_json(self.registry / "config.json", config)
        write_json(self.registry / "setup-build.json", {})
        write_json(self.registry / "setup-active.json", {
            "controller_host": os.uname().nodename,
            "revision": saved["revision"], "configuration_revision": digest(config)})
        write_json(self.registry / "web-profiles.json", setup.web_profiles(config))
        with patch.object(execution, "generation", return_value=(self.registry, built)):
            self.assertTrue(setup.progress(self.registry)["applied"])
            for profile in config["profiles"].values():
                profile["runtime"]["root"] = str(self.registry / "setup-runtimes" / "old")
            write_json(self.registry / "config.json", config)
            write_json(self.registry / "setup-active.json", {
                "controller_host": os.uname().nodename,
                "revision": saved["revision"], "configuration_revision": digest(config)})
            write_json(self.registry / "web-profiles.json", setup.web_profiles(config))
            progress = setup.progress(self.registry)
            self.assertTrue(progress["installed"])
            self.assertFalse(progress["build_current"])
            self.assertFalse(progress["applied"])
            with self.assertRaisesRegex(WorkflowError, "Go back to Prepare"):
                execution.require_current_setup(built)

    def test_equivalent_choices_share_proof_but_distinct_requests_do_not(self):
        config = self.compile()
        alias = copy.deepcopy(config["profiles"]["gpu"])
        alias.update(
            label="Another name",
            pool="another-pool",
            limits={"concurrency": 1, "per_user": 1},
        )
        config["profiles"]["alias"] = alias
        saved = {
            "configuration": config,
            "setup_features": runtime_setup.REQUIRED_FEATURES,
        }
        self.assertEqual(
            execution.qualification_checks(saved),
            [("gpu", "mini", ["gpu", "alias"]), ("gpu", "meshy", ["gpu", "alias"])],
        )
        for field, value in (
            ("gres", "gpu:a100:1"),
            ("partition", "other"),
            ("memory_mb", 20000),
            ("account", "other"),
        ):
            with self.subTest(field=field):
                changed = copy.deepcopy(saved)
                changed["configuration"]["profiles"]["alias"]["resources"][
                    field
                ] = value
                self.assertEqual(len(execution.qualification_checks(changed)), 4)
        changed = copy.deepcopy(saved)
        changed["configuration"]["profiles"]["alias"]["runtime"]["files"]["/other"] = (
            "c" * 64
        )
        self.assertEqual(len(execution.qualification_checks(changed)), 4)
        saved["setup_features"] = []
        self.assertEqual(len(execution.qualification_checks(saved)), 4)

    def test_packaged_runtime_selects_only_the_setup_controller(self):
        from hstream_workflow.dispatch import installed_launcher
        from hstream_workflow.profiles import controller_files

        package = self.root / "installed"
        (package / "bin").mkdir(parents=True)
        for name in ("hstream-experiment-task", "hstream-runtime-worker"):
            shutil.copy2(shutil.which("true"), package / "bin" / name)
        (package / "scripts/hstream_workflow").mkdir(parents=True)
        (package / "scripts/hstream-workflow").write_text("old controller")
        (package / "scripts/hstream_workflow/cli.py").write_text("old module")
        self.draft["controller_runtime"] = str(package)
        config = execution.compile_configuration(
            self.draft,
            self.defaults,
            self.cpu,
            lambda root, cpu: (
                execution.inventory(root, cpu=True)
                if cpu
                else self.inspect(root, cpu=False)
            ),
        )
        self.assertEqual(installed_launcher(config), controller_files()[0])
        self.assertNotIn(
            str(package / "scripts/hstream-workflow"),
            config["profiles"]["metadata"]["runtime"]["files"],
        )

    def test_interrupted_generation_can_resume_without_erasing_inputs(self):
        saved = self.save()
        config = self.compile()
        request = {
            "revision": saved["revision"],
            "defaults": self.defaults,
            "metadata_resources": self.cpu,
        }

        def interrupted(path, value, **kwargs):
            if Path(path).name == "config.json":
                raise RuntimeError("interrupted")
            write_json(path, value, **kwargs)

        with patch.object(execution, "compile_configuration", return_value=config):
            with patch.object(execution, "write_json", side_effect=interrupted):
                with self.assertRaisesRegex(RuntimeError, "interrupted"):
                    execution.build(self.registry, request)
            execution.build(self.registry, request)
        self.assertEqual(
            execution.generation(self.registry)[1]["configuration"], config
        )

    def test_remote_uses_deployed_controller_without_copying_modules(self):
        self.save()

        def remote(argv, timeout):
            command = shlex.split(argv[-1])
            self.assertEqual(command[:3], ["hstream-workflow", "setup", "--request"])
            request = read_json(command[3])
            return json.dumps(
                {"challenge": request["challenge"], "message": "installed controller"}
            )

        with patch.object(execution, "run_readonly", side_effect=remote):
            result = execution.remote(
                {
                    "action": "test-status",
                    "registry": str(self.registry),
                    "timeout_seconds": 30,
                }
            )
        self.assertEqual(result["message"], "installed controller")
        self.assertFalse((self.registry / "setup-releases").exists())

    def prepare_recovery(self, saved):
        with patch.object(
            execution, "compile_configuration", return_value=self.compile()
        ):
            execution.build(
                self.registry,
                {
                    "revision": saved["revision"],
                    "defaults": self.defaults,
                    "metadata_resources": self.cpu,
                },
                prepared=self.verified,
            )

    def apply_recovery(self):
        with patch.object(
            execution, "qualification_status", return_value={"tested": True}
        ), patch("hstream_workflow.profiles.preflight_runtime"):
            execution.activate(self.registry)

    def test_rebuild_same_folder_after_only_a_foreign_heartbeat_and_lock_survive(self):
        from hstream_workflow.controller import serve

        self.registry.mkdir(mode=0o700)
        heartbeat = self.registry / "heartbeat.json"
        foreign = {
            "schema": 1,
            "host": "stubby",
            "boot_id": "other",
            "pid": 42,
            "start_time": 100,
            "time_ns": time.time_ns(),
            "configuration_digest": "a" * 64,
        }
        write_json(heartbeat, foreign)
        with locked(self.registry / "registry.lock"):
            pass
        saved = setup.handle_request(
            {
                "action": "save",
                "registry": str(self.registry),
                "draft": self.draft,
                "revision": None,
            }
        )
        self.assertFalse(saved["progress"]["installed"])
        self.prepare_recovery(saved)
        with self.assertRaisesRegex(WorkflowError, "Every computer"):
            execution.activate(self.registry)
        with locked(self.registry / "controller-service.lock"):
            with self.assertRaisesRegex(ValueError, "Stop the HStream controller"):
                self.apply_recovery()
        self.assertEqual(read_json(heartbeat), foreign)
        self.apply_recovery()
        self.assertFalse(heartbeat.exists())
        self.assertTrue(setup.progress(self.registry)["applied"])
        with patch(
            "hstream_workflow.controller.host_identity", return_value={"host": "stubby"}
        ):
            with self.assertRaisesRegex(WorkflowError, "Start this controller"):
                serve(self.registry, once=True)
        self.assertFalse(heartbeat.exists())
        serve(self.registry, once=True)
        self.assertTrue(setup.inspect_registry(self.registry, 30)["ready"])
        # An old manager can have cached the unrestricted unit even after a
        # successful activation. Its heartbeat must not count as readiness.
        write_json(heartbeat, {**read_json(heartbeat), "host": "stubby"})
        self.assertFalse(setup.inspect_registry(self.registry, 30)["ready"])
        self.assertEqual(
            setup.import_configuration(self.registry, "")["draft"]["server"],
            os.uname().nodename,
        )
        self.apply_recovery()
        self.assertFalse(heartbeat.exists())

    def test_recreate_damaged_settings_only_after_explicit_save_and_qualification(self):
        self.registry.mkdir(mode=0o700)
        for name in (
            "setup",
            "config",
            "setup-active",
            "setup-location",
            "setup-build",
            "heartbeat",
        ):
            (self.registry / (name + ".json")).write_bytes(b'{"truncated":')
        with self.assertRaisesRegex(WorkflowError, "Find my computers"):
            setup.handle_request({"action": "load", "registry": str(self.registry)})
        saved = self.save()
        self.assertFalse(setup.progress(self.registry)["has_build"])
        self.assertEqual((self.registry / "config.json").read_bytes(), b'{"truncated":')
        self.prepare_recovery(saved)
        self.assertTrue(setup.progress(self.registry)["build_current"])
        with self.assertRaisesRegex(WorkflowError, "Every computer"):
            execution.activate(self.registry)
        (self.registry / "config.json").write_bytes(b'{"changed":')
        with self.assertRaisesRegex(WorkflowError, "installed settings changed"):
            self.apply_recovery()
        self.assertFalse(setup.progress(self.registry)["build_current"])
        self.prepare_recovery(saved)
        self.apply_recovery()
        self.assertEqual(load_config(self.registry), self.compile())
        for key, old in (("setup", b'{"truncated":'), ("config", b'{"changed":')):
            (backup,) = self.registry.glob(key + "-before-*.json")
            self.assertEqual(backup.read_bytes(), old)

    def test_old_controller_stops_when_its_locked_folder_is_replaced(self):
        from hstream_workflow.controller import Controller, serve

        self.save()
        config = self.compile()
        config["defaults"]["poll_interval_ms"] = 20
        write_json(self.registry / "config.json", config)

        def replace():
            self.registry.rename(self.root / "removed")
            self.registry.mkdir(mode=0o700)
            write_json(self.registry / "config.json", config)
            with locked(self.registry / "controller-service.lock"):
                pass

        with patch.object(Controller, "tick_all", side_effect=replace) as tick:
            with self.assertRaises((WorkflowError, FileNotFoundError)):
                serve(self.registry)
        tick.assert_called_once()
        self.assertFalse((self.registry / "heartbeat.json").exists())

    def test_import_never_chooses_the_host_of_a_stray_heartbeat(self):
        self.registry.mkdir(mode=0o700)
        write_json(self.registry / "config.json", self.compile())
        write_json(self.registry / "heartbeat.json", {"host": "stubby"})
        request = {"action": "import", "registry": str(self.registry), "server": ""}
        with self.assertRaisesRegex(WorkflowError, "Enter the main server"):
            setup.handle_request(request)
        imported = setup.handle_request({**request, "server": "ripper"})
        self.assertEqual(imported["draft"]["server"], "ripper")
        revision = imported["configuration_revision"]
        write_json(self.registry / "heartbeat.json", {
            "host": "stubby", "configuration_digest": revision, "time_ns": time.time_ns()
        })
        draft = imported["draft"]
        self.assertFalse(setup.inspect_registry(self.registry, 30, draft)["ready"])
        write_json(self.registry / "setup-active.json", {
            "configuration_revision": revision, "controller_host": "stubby",
            "revision": digest({**draft, "server": "stubby"}),
        })
        self.assertFalse(setup.inspect_registry(self.registry, 30, draft)["ready"])

    def test_complete_legacy_controller_identity_requires_retirement_even_after_deletion(self):
        self.prepare_recovery(self.save())
        write_json(self.registry / "heartbeat.json", {
            "host": "old-controller", "boot_id": "old", "pid": 42, "start_time": 16,
        })
        with self.assertRaisesRegex(WorkflowError, "previous controller"):
            self.apply_recovery()
        self.assertFalse((self.registry / "config.json").exists())

    def test_recovery_does_not_treat_an_unsafe_path_as_damage(self):
        self.registry.mkdir(mode=0o700)
        other = self.root / "other"
        other.write_bytes(b"other")
        (self.registry / "setup.json").symlink_to(other)
        with self.assertRaises(OSError):
            self.save()
        self.assertEqual(other.read_bytes(), b"other")
        self.assertTrue((self.registry / "setup.json").is_symlink())

    def test_import_without_a_saved_draft_can_prepare_before_checking_progress(self):
        self.prepare_recovery(self.save())
        self.apply_recovery()
        (self.registry / "setup.json").unlink()
        request = {"registry": str(self.registry), "server": "ripper"}
        self.assertTrue(setup.handle_request({**request, "action": "load"})["progress"]["installed"])
        imported = setup.handle_request({**request, "action": "import"})
        self.assertFalse(imported["progress"]["has_build"])
        self.assertIsNone(imported["progress"]["revision"])
        self.assertTrue(imported["draft"]["profiles"])
        self.assertTrue(setup.handle_request({
            **request, "action": "save", "revision": None, "draft": imported["draft"]
        })["progress"]["has_build"])

    def test_enable_repairs_an_older_activation_and_lost_website_profiles(self):
        from hstream_workflow.controller import serve

        self.prepare_recovery(self.save())
        self.apply_recovery()
        marker = self.registry / "setup-active.json"
        active = read_json(marker)
        host = active.pop("controller_host")
        write_json(marker, active)
        self.assertFalse(setup.progress(self.registry)["applied"])
        with self.assertRaisesRegex(WorkflowError, "Apply the tested settings"):
            execution.start_service(self.registry, 30)
        self.apply_recovery()
        self.assertEqual(read_json(marker)["controller_host"], host)
        profiles = self.registry / "web-profiles.json"
        for damage in (None, b'{"profiles":{}}', b"{"):
            if damage is None:
                profiles.unlink()
            else:
                profiles.write_bytes(damage)
            self.assertFalse(setup.progress(self.registry)["applied"])
            self.apply_recovery()
            self.assertTrue(setup.progress(self.registry)["applied"])
        # A damaged activation receipt cannot strand a controller that needs
        # to drain outstanding work before the next activation.
        marker.write_bytes(b"{")
        self.assertFalse(setup.progress(self.registry)["applied"])
        serve(self.registry, once=True)
        self.assertTrue((self.registry / "heartbeat.json").is_file())

    def test_partial_generation_cannot_strand_prepare_or_hide_untracked_checks(self):
        saved = self.save()
        self.prepare_recovery(saved)
        directory, journal = execution.generation(self.registry)
        for damage in ("nodes", "runtime", "profile", "test"):
            broken = copy.deepcopy(journal)
            profile = broken["configuration"]["profiles"]["gpu"]
            if damage == "nodes":
                del profile["resources"]["nodes"]
            elif damage == "runtime":
                profile["runtime"] = None
            elif damage == "profile":
                del broken["configuration"]["profiles"]["gpu"]
            else:
                broken["tests"]["gpu/mini"] = {"profile": "gpu"}
            write_json(directory / "build.json", broken)
            self.assertFalse(setup.progress(self.registry)["has_build"])
            self.prepare_recovery(saved)
            self.assertEqual(execution.generation(self.registry)[1], journal)
        # A restored journal may predate an actual test. Known tests must
        # remain readable, but new work cannot ignore that orphaned attempt.
        test = directory / "tests" / str(uuid4())
        test.mkdir(mode=0o700, parents=True)
        self.assertTrue(setup.progress(self.registry)["has_build"])
        with self.assertRaisesRegex(WorkflowError, "test history"):
            self.prepare_recovery(saved)
        with self.assertRaisesRegex(WorkflowError, "test history"):
            self.apply_recovery()
        # A restored pointer to an older, intact generation must not hide a
        # newer attempt that has already reserved resources.
        orphan = directory.parent / ("b" * 64) / "tests" / test.name
        orphan.parent.mkdir(parents=True)
        test.rename(orphan)
        write_json(orphan / "registry.json", {
            "schema": 1, "workflows": {}, "reservations": {"gpu": {}}
        })
        self.assertTrue(setup.progress(self.registry)["build_current"])
        with self.assertRaisesRegex(WorkflowError, "test history"):
            self.prepare_recovery(saved)
        with self.assertRaisesRegex(WorkflowError, "test history"):
            self.apply_recovery()

    def test_an_old_sample_can_disappear_without_blocking_the_current_setup(self):
        from hstream_workflow.state import Registry

        saved = self.save()
        self.prepare_recovery(saved)
        current, _ = execution.generation(self.registry)
        old = current.parent / ("c" * 64) / "tests" / str(uuid4())
        old.mkdir(mode=0o700, parents=True)
        game = self.root / "old-sample"
        plan = {"workflow_id": old.name, "source_identity": {"game_directory": str(game)}}
        entry = {
            "game": str(game),
            "directory": str(game / "_hockeymon/workflows" / old.name),
            "plan_digest": digest(plan),
        }
        registry = Registry(old)
        write_json(old / "plan.json", plan)
        ledger = {"schema": 1, "workflows": {old.name: entry}, "reservations": {}}
        registry.write(ledger)
        with registry.admission_lock(old.name, shared=True):
            with self.assertRaisesRegex(ValueError, "ownership change"):
                self.prepare_recovery(saved)
        self.assertEqual(registry.read(), ledger)
        self.prepare_recovery(saved)
        self.assertEqual(read_json(registry.history_path(old.name)), entry)
        self.assertEqual(registry.read()["workflows"], {})
        self.apply_recovery()
        self.assertFalse(game.exists())
        with self.assertRaisesRegex(WorkflowError, "archived"):
            registry.require_available(old.name)
        write_json(registry.history_path(old.name), {**entry, "plan_digest": "wrong"})
        with self.assertRaisesRegex(WorkflowError, "test history"):
            self.apply_recovery()

    def test_missing_generation_can_be_prepared_again_without_losing_pending_checks(
        self,
    ):
        saved = self.save()
        self.prepare_recovery(saved)
        directory, _ = execution.generation(self.registry)
        shutil.rmtree(directory)
        self.assertFalse(setup.progress(self.registry)["has_build"])
        self.prepare_recovery(saved)
        (directory / "build.json").write_bytes(b"{")
        self.assertFalse(setup.progress(self.registry)["has_build"])
        self.prepare_recovery(saved)
        self.assertTrue(setup.progress(self.registry)["build_current"])
        partial = read_json(directory / "build.json")
        del partial["configuration_revision"]
        write_json(directory / "build.json", partial)
        self.assertFalse(setup.progress(self.registry)["has_build"])
        self.prepare_recovery(saved)
        self.assertIsNone(execution.generation(self.registry)[1]["configuration_revision"])
        write_json(directory / "build.json", {**partial, "configuration_revision": "a" * 64})
        self.prepare_recovery(saved)
        self.assertIsNone(execution.generation(self.registry)[1]["configuration_revision"])
        test = directory / "tests" / str(uuid4())
        test.mkdir(mode=0o700, parents=True)
        (directory / "build.json").unlink()
        with self.assertRaisesRegex(WorkflowError, "test history"):
            self.prepare_recovery(saved)
        ledger = {
            "schema": 1,
            "reservations": {},
            "workflows": {
                test.name: {"directory": str(test), "game": str(self.root / "sample")}
            },
        }
        write_json(test / "registry.json", ledger)
        for name in ("plan.json", "state.json"):
            write_json(test / name, {})
        write_json(test / "owner.json", {"workflow_id": test.name, "released": True})
        self.prepare_recovery(saved)
        self.assertTrue(setup.progress(self.registry)["build_current"])
        self.assertEqual(read_json(test / "registry.json"), ledger)

    def test_managed_service_upgrades_only_the_generated_unit_on_the_selected_host(
        self,
    ):
        from hstream_workflow.dispatch import installed_launcher

        self.prepare_recovery(self.save())
        self.apply_recovery()
        home = self.root / "shared-home"
        with patch.object(Path, "home", return_value=home), patch.object(
            execution, "run_readonly"
        ):
            result = execution.start_service(self.registry, 30)
            unit = home / ".config/systemd/user" / result["service"]
            bound = unit.read_bytes()
            self.assertIn(
                b"\nConditionHost=" + os.uname().nodename.encode() + b"\n", bound
            )
            launcher = installed_launcher(load_config(self.registry))
            for old in (None, "old-host"):
                unit.write_bytes(
                    execution.service_content(self.registry, launcher, old)
                )
                execution.start_service(self.registry, 30)
                self.assertEqual(unit.read_bytes(), bound)
            unit.write_bytes(b"# custom service")
            with self.assertRaisesRegex(WorkflowError, "local changes"):
                execution.start_service(self.registry, 30)
            with self.assertRaisesRegex(WorkflowError, "local changes"):
                execution.stop_service(self.registry, 30)
            self.assertEqual(unit.read_bytes(), b"# custom service")

    def test_interrupted_service_creation_can_retry_without_manual_removal(self):
        self.save()
        config = self.compile()
        write_json(self.registry / "config.json", config)
        write_json(
            self.registry / "setup-active.json",
            {"configuration_revision": digest(config), "controller_host": os.uname().nodename},
        )
        home = self.root / "service-home"
        with patch.object(Path, "home", return_value=home), patch.object(
            execution, "run_readonly"
        ):
            with patch.object(
                execution.os, "fsync", side_effect=OSError("interrupted unit")
            ):
                with self.assertRaisesRegex(OSError, "interrupted unit"):
                    execution.start_service(self.registry, 30)
            self.assertFalse(list(home.rglob("*.service")))
            result = execution.start_service(self.registry, 30)
            unit = home / ".config/systemd/user" / result["service"]
            self.assertIn("ExecStart=", unit.read_text())
            execution.stop_service(self.registry, 30)
            self.assertFalse(unit.exists())

    def test_definitely_rejected_test_can_be_stopped_corrected_and_rebuilt(self):
        self.draft["profiles"]["gpu"]["time_seconds"] = 30 * 24 * 3600
        saved = self.save()
        game = self.root / "recordings/sample"
        game.mkdir(parents=True)
        request = {
            "revision": saved["revision"],
            "defaults": self.defaults,
            "metadata_resources": self.cpu,
        }
        with patch.object(
            execution, "compile_configuration", return_value=self.compile()
        ):
            execution.build(self.registry, request)
        original_plan = execution.test_plan

        def rejected_plan(*args):
            plan = original_plan(*args)
            plan["profiles"]["gpu"]["resources"]["time_seconds"] = 30 * 24 * 3600
            return plan

        with patch.object(execution, "test_plan", side_effect=rejected_plan):
            result = execution.start_test(
                self.registry,
                {
                    "profile": "gpu",
                    "node": "mini",
                    "game": str(game),
                    "scan_seconds": 60,
                    "user_config_snapshot": {
                        "schema": 1,
                        "source_path": "",
                        "values": {},
                    },
                },
            )
        rejected = result["tests"][0]
        self.assertEqual(rejected["state"], "rejected")
        self.assertTrue(rejected["finished"])
        self.assertFalse(rejected["passed"])
        self.assertIn("30 days", rejected["log"])
        execution.execute(
            {
                "registry": str(self.registry),
                "action": "cancel-test",
                "challenge": "test",
            }
        )
        self.draft["profiles"]["gpu"]["time_seconds"] = 1800
        saved = setup.SetupStore(self.registry).save(self.draft, saved["revision"])
        request["revision"] = saved["revision"]
        (self.registry / "setup-build.json").unlink()
        (rejection,) = self.registry.rglob("rejected.json")
        record = read_json(rejection)
        write_json(rejection, {**record, "plan_digest": "a" * 64})
        with self.assertRaisesRegex(WorkflowError, "another plan"):
            execution.previous_build(self.registry)
        write_json(rejection, record)
        self.assertIsNone(execution.previous_build(self.registry))
        with patch.object(
            execution, "compile_configuration", return_value=self.compile()
        ):
            execution.build(self.registry, request)
        self.assertEqual(
            execution.qualification_status(self.registry, tick=False)["tests"][0][
                "state"
            ],
            "not-tested",
        )

    def test_ambiguous_registration_never_becomes_a_terminal_rejection(self):
        saved = self.save()
        game = self.root / "recordings/sample"
        game.mkdir(parents=True)
        with patch.object(
            execution, "compile_configuration", return_value=self.compile()
        ):
            execution.build(
                self.registry,
                {
                    "revision": saved["revision"],
                    "defaults": self.defaults,
                    "metadata_resources": self.cpu,
                },
            )
        with patch(
            "hstream_workflow.controller.Controller.register",
            side_effect=WorkflowError("Response lost"),
        ):
            with self.assertRaisesRegex(WorkflowError, "Response lost"):
                execution.start_test(
                    self.registry,
                    {
                        "profile": "gpu",
                        "node": "mini",
                        "game": str(game),
                        "scan_seconds": 60,
                        "user_config_snapshot": {
                            "schema": 1,
                            "source_path": "",
                            "values": {},
                        },
                    },
                )
            with self.assertRaisesRegex(WorkflowError, "Response lost"):
                execution.qualification_status(self.registry, tick=False)
        self.assertFalse(list(self.registry.rglob("rejected.json")))

    def test_a_client_opened_before_activation_cannot_admit_old_profiles(self):
        import hstream_workflow_controller_test as fixtures

        fixture = fixtures.ControllerTest()
        fixture.setUp()
        self.addCleanup(fixture.tearDown)
        config = read_json(fixture.registry / "config.json")
        config["profiles"]["cpu"]["label"] = "Changed after the client opened"
        write_json(fixture.registry / "config.json", config)
        with self.assertRaisesRegex(WorkflowError, "settings changed before admission"):
            fixture.controller.register(
                fixture.plan, fixture.game, defer_admission=True
            )
        self.assertEqual(fixture.controller.registry.read()["workflows"], {})
        self.assertFalse(
            (
                fixture.game / "_hockeymon/workflows" / fixture.plan["workflow_id"]
            ).exists()
        )

    def test_activation_publishes_one_choice_for_qualified_gpu_groups(self):
        self.draft["profiles"]["gpu"]["gres"] = "gpu:rtx:1"
        saved = self.save()
        config = self.compile()
        original = config["profiles"].pop("gpu")
        for node in original["resources"]["nodes"]:
            group = copy.deepcopy(original)
            group["resources"]["nodes"] = [node]
            group["resources"]["gres"] = "gpu:" + ("rtx5090" if node == "mini" else "rtx4090") + ":1"
            group["qualified_nodes"] = {node: original["qualified_nodes"][node]}
            config["profiles"]["gpu-" + digest([node])[:12]] = group
        with patch.object(execution, "compile_configuration", return_value=config):
            execution.build(self.registry, {
                "revision": saved["revision"], "defaults": self.defaults,
                "metadata_resources": self.cpu,
            }, prepared=self.verified)
        with patch.object(execution, "qualification_status", return_value={"tested": True}), \
                patch("hstream_workflow.profiles.preflight_runtime"):
            execution.activate(self.registry)
        installed = read_json(self.registry / "config.json")
        self.assertEqual(set(installed["profiles"]), {"metadata", "gpu"})
        self.assertEqual(installed["profiles"]["gpu"]["resources"]["nodes"], ["meshy", "mini"])
        self.assertEqual(len(installed["profiles"]["gpu"]["alternatives"]), 2)
        recovered = setup.import_configuration(self.registry, self.draft["server"])
        self.assertEqual(recovered["draft"]["profiles"]["gpu"]["gres"], self.draft["profiles"]["gpu"]["gres"])
        self.assertEqual(read_json(self.registry / "web-profiles.json")["profiles"]["gpu"],
                         installed["profiles"]["gpu"])

    def test_activation_requires_retired_controller_even_with_stale_heartbeat(self):
        from hstream_workflow.processes import host_identity, process_identity

        saved = self.save()
        config = self.compile()
        with patch.object(execution, "compile_configuration", return_value=config):
            execution.build(
                self.registry,
                {
                    "revision": saved["revision"],
                    "defaults": self.defaults,
                    "metadata_resources": self.cpu,
                },
                prepared=self.verified,
            )
        heartbeat = {**host_identity(), **process_identity(os.getpid()), "time_ns": 0}
        write_json(self.registry / "heartbeat.json", heartbeat)
        with patch.object(
            execution, "qualification_status", return_value={"tested": True}
        ), patch("hstream_workflow.profiles.preflight_runtime"):
            with self.assertRaisesRegex(WorkflowError, "stale heartbeat"):
                execution.activate(self.registry)
            self.assertFalse((self.registry / "config.json").exists())
            with locked(self.registry / "controller-service.lock"):
                with self.assertRaisesRegex(ValueError, "Stop the HStream controller"):
                    execution.activate(self.registry)
            child = subprocess.Popen(
                [sys.executable, "-c", "import time; time.sleep(30)"]
            )
            try:
                retired = {
                    **host_identity(),
                    **process_identity(child.pid),
                    "time_ns": 0,
                }
            finally:
                child.terminate()
                child.wait(timeout=5)
            write_json(self.registry / "heartbeat.json", retired)
            self.assertTrue(execution.activate(self.registry)["applied"])

    def test_rebuilding_changed_programs_at_the_same_paths_needs_apply_again(self):
        saved = self.save()
        original = self.compile()
        updated = copy.deepcopy(original)
        for profile in updated["profiles"].values():
            runtime = profile["runtime"]
            runtime["files"][runtime["worker"]] = "c" * 64
            for node in profile["qualified_nodes"].values():
                node["runtime_identity"] = copy.deepcopy(runtime)

        def build_config(config):
            with patch.object(execution, "compile_configuration", return_value=config):
                execution.build(
                    self.registry,
                    {
                        "revision": saved["revision"],
                        "defaults": self.defaults,
                        "metadata_resources": self.cpu,
                    },
                    prepared=self.verified,
                )

        with patch.object(
            execution,
            "qualification_status",
            return_value={"tested": True, "tests": []},
        ), patch("hstream_workflow.profiles.preflight_runtime"):
            build_config(original)
            execution.activate(self.registry)
            self.assertTrue(setup.progress(self.registry)["applied"])
            build_config(original)
            self.assertTrue(setup.progress(self.registry)["applied"])
            build_config(updated)
            progress = setup.progress(self.registry)
            self.assertEqual(progress["revision"], saved["revision"])
            self.assertTrue(progress["build_current"])
            self.assertFalse(progress["applied"])
            execution.activate(self.registry)
            self.assertTrue(setup.progress(self.registry)["applied"])

    def test_program_recheck_promotes_only_its_own_unchanged_activation(self):
        saved = self.save()
        config = self.compile()
        key, gpu = next(
            (key, profile)
            for key, profile in config["profiles"].items()
            if profile["executor"] == "slurm"
        )
        gpu["capabilities"].append("program-render")
        for proof in gpu["qualified_nodes"].values():
            proof["capabilities"] = list(gpu["capabilities"])
        checks = [
            {"node": node, "profiles": [key], "passed": False}
            for node in gpu["resources"]["nodes"]
        ]
        with patch.object(
            execution, "compile_configuration", return_value=config
        ), patch.object(
            execution,
            "qualification_status",
            return_value={"tested": True, "tests": checks},
        ), patch(
            "hstream_workflow.profiles.preflight_runtime"
        ):
            execution.build(
                self.registry,
                {
                    "revision": saved["revision"],
                    "defaults": self.defaults,
                    "metadata_resources": self.cpu,
                },
                prepared=self.verified,
            )
            execution.activate(self.registry)
            self.assertFalse(
                setup.has_program_pool(read_json(self.registry / "config.json"))
            )
            for row in checks:
                row.update(
                    passed=True,
                    status={
                        "nodes": [
                            {
                                "id": "probe",
                                "result": {
                                    "program_archive": True,
                                    "program_watch": True,
                                },
                            }
                        ]
                    },
                )
            execution.activate(self.registry)
            qualified = read_json(self.registry / "config.json")
            self.assertIn("program-watch", qualified["profiles"][key]["capabilities"])
            qualified["profiles"][key]["label"] = "external edit"
            write_json(self.registry / "config.json", qualified)
            with self.assertRaisesRegex(ValueError, "installed settings changed"):
                execution.activate(self.registry)

    def test_rebuilding_previous_choices_can_replace_a_newer_configuration(self):
        saved = self.save()
        original = copy.deepcopy(self.draft)

        def build_current(saved):
            with patch.object(
                execution, "compile_configuration", return_value=self.compile()
            ):
                return execution.build(
                    self.registry,
                    {
                        "revision": saved["revision"],
                        "defaults": self.defaults,
                        "metadata_resources": self.cpu,
                    },
                    prepared=self.verified,
                )

        with patch.object(
            execution,
            "qualification_status",
            return_value={"tested": True, "tests": []},
        ), patch("hstream_workflow.profiles.preflight_runtime"):
            first = build_current(saved)
            execution.activate(self.registry)
            self.draft["profiles"]["gpu"]["label"] = "Other computers"
            saved = setup.SetupStore(self.registry).save(self.draft, saved["revision"])
            build_current(saved)
            execution.activate(self.registry)
            installed = execution.current_revision(self.registry)
            self.draft = original
            saved = setup.SetupStore(self.registry).save(self.draft, saved["revision"])
            restored = build_current(saved)
            self.assertNotEqual(first["generation"], restored["generation"])
            self.assertEqual(
                execution.generation(self.registry)[1]["configuration_revision"],
                installed,
            )
            execution.activate(self.registry)
        self.assertEqual(
            read_json(self.registry / "config.json")["profiles"]["gpu"]["label"],
            original["profiles"]["gpu"]["label"],
        )

    def test_discovery_recovers_managed_service_registry_with_spaces(self):
        # Run the actual remote probe against fixed local command fixtures.
        binary = self.root / "commands"
        binary.mkdir()
        unit = "hstream-workflow-0123456789abcdef.service"
        units = self.root / ".config/systemd/user"
        units.mkdir(parents=True)
        registry = str(self.root / "custom cluster")
        (units / unit).write_text(
            "# HStream registry: " + json.dumps(registry) + "\n[Unit]\n"
        )
        launcher = binary / "hstream-workflow"
        launcher.write_text(
            "#!/usr/bin/python3\nimport sys\n"
            "assert sys.argv[1:] == ['setup', '--capabilities']\n"
            "print('{\"schema\":1,\"features\":[\"cluster-setup-recovery-v1\"]}')\n"
        )
        launcher.chmod(0o700)
        for name in ("systemctl", "scontrol", "sinfo", "squeue", "sacct"):
            path = binary / name
            path.write_text(
                "#!/usr/bin/python3\nimport sys\n"
                + "if 'list-unit-files' in sys.argv: print('"
                + unit
                + " enabled')\n"
                + "elif 'show' in sys.argv: print('ActiveState=active')\n"
            )
            path.chmod(0o700)
        output = subprocess.check_output(
            [sys.executable, "-c", setup.PROBE, "30"],
            env={**os.environ, "HOME": str(self.root), "PATH": str(binary)},
            text=True,
            timeout=10,
        )
        with patch.object(setup, "run_readonly", return_value=output):
            result = setup.discover("ripper", 30)
        self.assertEqual(result["service_registry"], registry)
        self.assertFalse(result["ready"])
        incompatible = json.loads(output)
        incompatible["setup_helper"] = {"ok": False, "code": 2, "text": "usage: setup --request REQUEST"}
        with patch.object(setup, "run_readonly", return_value=json.dumps(incompatible)):
            outdated = setup.discover("ripper", 30)
        self.assertIsNone(outdated["service_registry"])
        check = next(row for row in outdated["checks"] if row["name"] == "Cluster setup")
        self.assertFalse(check["ok"])
        self.assertIn("make deploy-light NODES=ripper", check["next"])
        self.assertIn("Find my computers", check["next"])
        # The browser auto-loads a single discovered setup. Returning an
        # unreadable draft or config there would trap Find my computers.
        Path(registry).mkdir(mode=0o700)
        for name in ("setup.json", "config.json"):
            path = Path(registry) / name
            path.write_bytes(b"{")
            with patch.object(setup, "run_readonly", return_value=output):
                result = setup.discover("ripper", 30)
            self.assertIsNone(result["service_registry"])
            self.assertEqual(result["service_registries"], [registry])
            self.assertEqual(path.read_bytes(), b"{")
            path.unlink()

    def test_helper_check_follows_relocated_server_before_probing_storage(self):
        saved = self.save()
        target = self.root / "relocated"
        setup.SetupStore(target).save({**self.draft, "registry": str(target), "server": "new-main"}, None)
        write_json(self.registry / "setup-location.json", {
            "source_revision": saved["revision"], "registry": str(target)
        })
        with patch.object(
            execution, "run_readonly", return_value=json.dumps({"ok": False, "code": 2})
        ) as probe, patch("hstream_workflow.setup_storage.check") as storage_check:
            with self.assertRaisesRegex(WorkflowError, "make deploy-light NODES=new-main"):
                execution.remote({
                    **saved, "action": "build", "registry": str(self.registry), "timeout_seconds": 30
                })
        probe.assert_called_once()
        self.assertEqual(probe.call_args.args[0][-2], "new-main")
        storage_check.assert_not_called()

    def test_outdated_server_is_reported_before_any_setup_changes(self):
        saved = self.save()
        self.prepare_recovery(saved)
        heartbeat = {"host": "stubby", "configuration_digest": "a" * 64}
        write_json(self.registry / "heartbeat.json", heartbeat)
        before = setup.progress(self.registry)
        binary = self.root / "commands"
        binary.mkdir()
        launcher = binary / "hstream-workflow"
        # The previous CLI rejected the capabilities query in argparse.
        launcher.write_text(
            "#!/usr/bin/python3\nimport argparse\n"
            "p = argparse.ArgumentParser()\n"
            "p.add_argument('command')\n"
            "p.add_argument('--request', required=True)\n"
            "p.parse_args()\n"
        )
        launcher.chmod(0o700)

        def probe(argv, timeout):
            self.assertEqual(argv[-2], "ripper")
            command = shlex.split(argv[-1])
            self.assertEqual(command[:2], ["python3", "-c"])
            return subprocess.check_output(
                [sys.executable, *command[1:]], timeout=timeout, text=True,
                env={**os.environ, "PATH": str(binary)},
            )

        request = {**saved, "registry": str(self.registry), "timeout_seconds": 30}
        for action, retry in (
            ("build", "Prepare computers"),
            ("start-test", "Continue the test"),
            ("stop-service", "Enable these computers"),
            ("activate", "Enable these computers"),
            ("start-service", "Finish setup"),
        ):
            with self.subTest(action=action), patch.object(
                execution, "run_readonly", side_effect=probe
            ) as invoke, patch("hstream_workflow.setup_storage.check") as storage_check:
                with self.assertRaises(WorkflowError) as error:
                    execution.remote({**request, "action": action})
                self.assertIn("HStream on ripper needs an update", str(error.exception))
                self.assertIn("make deploy-light NODES=ripper", str(error.exception))
                self.assertIn(retry, str(error.exception))
                if action == "build":
                    self.assertIn("Check saved progress if shown", str(error.exception))
                self.assertNotIn("stubby", str(error.exception))
                invoke.assert_called_once()
                storage_check.assert_not_called()
        self.assertEqual(setup.progress(self.registry), before)
        self.assertEqual(read_json(self.registry / "heartbeat.json"), heartbeat)
        self.assertFalse((self.registry / "config.json").exists())

    def test_setup_capabilities_allow_retry_without_a_registry_or_rebuild(self):
        capabilities = subprocess.check_output(
            [sys.executable, "-m", "hstream_workflow.cli", "setup", "--capabilities"],
            text=True, timeout=10,
        )
        self.assertIn("cluster-setup-recovery-v1", json.loads(capabilities)["features"])
        self.assertFalse(self.registry.exists())
        self.save()

        def invoke(argv, timeout):
            command = shlex.split(argv[-1])
            if command[:2] == ["python3", "-c"]:
                return json.dumps({"ok": True, "text": capabilities})
            self.assertEqual(command[:3], ["hstream-workflow", "setup", "--request"])
            pending = read_json(command[3])
            return json.dumps({"challenge": pending["challenge"], "message": "request received"})

        for action in ("activate", "cancel-test", "test-status"):
            with patch.object(execution, "run_readonly", side_effect=invoke) as run:
                result = execution.remote({
                    "registry": str(self.registry), "draft": self.draft,
                    "action": action, "timeout_seconds": 30,
                })
                self.assertEqual(result["message"], "request received")
                self.assertEqual(run.call_count, 2 if action == "activate" else 1)

    def test_setup_check_distinguishes_an_old_helper_from_connection_failure(self):
        self.save()
        with patch.object(execution, "run_readonly", side_effect=WorkflowError("Permission denied")):
            with self.assertRaisesRegex(WorkflowError, "^Permission denied$"):
                execution.remote({
                    "registry": str(self.registry), "draft": self.draft,
                    "action": "activate", "timeout_seconds": 30,
                })
        for features in ([], ["other-feature"], "cluster-setup-recovery-v1"):
            helper = {"ok": True, "text": json.dumps({"schema": 1, "features": features})}
            problem = setup.setup_helper_problem(helper, "main.example", "Enable these computers")
            self.assertIn("make deploy-light NODES=main.example", problem)

    def test_remote_rejects_unsaved_edits_before_ssh_or_code_deployment(self):
        self.save()
        changed = copy.deepcopy(self.draft)
        changed["server"] = "different"
        with patch.object(execution, "run_readonly") as deploy:
            with self.assertRaisesRegex(WorkflowError, "Save the edited"):
                execution.remote(
                    {
                        "action": "build",
                        "registry": str(self.registry),
                        "draft": changed,
                    }
                )
            deploy.assert_not_called()

    def test_discovery_connection_failure_has_next_step_and_never_qualifies(self):
        with patch.object(
            setup, "run_readonly", side_effect=WorkflowError("Permission denied")
        ):
            result = setup.discover("ripper", 30)
        self.assertFalse(result["ready"])
        self.assertIn("SSH", result["checks"][0]["next"])

    def test_setup_cli_works_without_an_installed_registry(self):
        request = self.root / "request.json"
        write_json(
            request,
            {
                "action": "save",
                "registry": str(self.registry),
                "revision": None,
                "draft": self.draft,
            },
        )
        process = subprocess.run(
            [
                sys.executable,
                "-m",
                "hstream_workflow.cli",
                "setup",
                "--request",
                str(request),
            ],
            capture_output=True,
            text=True,
            timeout=10,
        )
        self.assertEqual(process.returncode, 0, process.stderr)
        self.assertEqual(json.loads(process.stdout)["revision"], digest(self.draft))

    def test_unreachable_named_cluster_never_records_submission_intent(self):
        self.save()
        configuration = "ClusterName = local\nProctrackType = proctrack/cgroup\nTaskPlugin = task/cgroup\n"
        with patch.object(
            execution,
            "run_readonly",
            side_effect=[configuration, WorkflowError("Connection failed")],
        ) as command, patch.object(execution, "start_test") as start, patch.object(
            execution,
            "generation",
            return_value=(
                self.registry,
                {"setup_features": runtime_setup.REQUIRED_FEATURES},
            ),
        ):
            with self.assertRaisesRegex(ValueError, "main submission server"):
                execution.execute(
                    {
                        "action": "start-test",
                        "registry": str(self.registry),
                        "draft": self.draft,
                        "timeout_seconds": 30,
                        "challenge": "test",
                    }
                )
            self.assertIn("--clusters=local", command.call_args.args[0])
            start.assert_not_called()
        self.assertFalse((self.registry / "setup-build.json").exists())

    def test_scheduler_preflight_requires_containment_and_accounting(self):
        with patch.object(
            execution,
            "run_readonly",
            return_value="ClusterName = local\nProctrackType = proctrack/linuxproc\n",
        ):
            with self.assertRaisesRegex(WorkflowError, "cgroup"):
                execution.check_scheduler(30)
        configuration = "ClusterName = local\nProctrackType = proctrack/cgroup\nTaskPlugin = task/cgroup,task/affinity\n"
        with patch.object(
            execution, "run_readonly", side_effect=[configuration, "", ""]
        ) as command:
            execution.check_scheduler(30)
        self.assertEqual(command.call_count, 3)
        self.assertEqual(command.call_args.args[0][0], "sacct")
        self.assertIn("--clusters=local", command.call_args.args[0])

    def test_readiness_requires_the_controller_to_load_this_configuration(self):
        self.save()
        write_json(self.registry / "config.json", self.compile())
        write_json(
            self.registry / "heartbeat.json",
            {
                "time_ns": time.time_ns(),
                "host": "another-host",
                "configuration_digest": "old",
            },
        )
        with patch("hstream_workflow.dispatch.installed_launcher"):
            result = setup.inspect_registry(self.registry, 30)
        self.assertFalse(result["ready"])
        self.assertIn("not loaded", result["checks"][-1]["message"])

    def test_readiness_preserves_qualified_installation_aliases(self):
        self.save()
        config = self.compile()
        write_json(self.registry / "config.json", config)
        write_json(
            self.registry / "heartbeat.json",
            {
                "host": self.draft["server"],
                "time_ns": time.time_ns(),
                "configuration_digest": digest(config),
            },
        )
        for path in ("/installed/cpu/", "/installation-alias"):
            draft = copy.deepcopy(self.draft)
            draft["controller_runtime"] = path
            draft["profiles"]["gpu"]["runtime_root"] = "/installed/gpu/"
            if path.endswith("/"):
                self.assertTrue(
                    setup.inspect_registry(self.registry, 30, draft)["ready"]
                )
            write_json(
                self.registry / "setup-active.json",
                {"revision": digest(draft), "configuration_revision": digest(config),
                 "controller_host": "ripper.example"},
            )
            write_json(self.registry / "heartbeat.json", {
                "host": "ripper.example", "time_ns": time.time_ns(),
                "configuration_digest": digest(config),
            })
            self.assertTrue(setup.inspect_registry(self.registry, 30, draft)["ready"])
            draft["profiles"]["gpu"]["cpus"] += 1
            self.assertFalse(setup.inspect_registry(self.registry, 30, draft)["ready"])

    def test_parallel_checks_use_separate_owners_and_keep_shared_pool_limits(self):
        import hstream_workflow_controller_test as fixtures

        fixture = fixtures.ControllerTest()
        fixture.setUp()
        self.addCleanup(fixture.tearDown)
        self.draft["game_roots"] = [str(fixture.root)]
        self.draft["profiles"]["gpu"]["nodes"] = ["mini", "meshy", "monster"]
        saved = self.save()
        config = self.compile()
        for key in ("metadata", "gpu"):
            profile = copy.deepcopy(fixture.profile)
            profile["capabilities"] = execution.CPU + execution.GPU
            profile["resources"]["nodes"] = (
                self.draft["profiles"]["gpu"]["nodes"] if key == "gpu" else []
            )
            profile["pool"] = key
            profile["limits"] = {"concurrency": 2, "per_user": 2}
            config["profiles"][key] = profile
        with patch.object(execution, "compile_configuration", return_value=config):
            execution.build(
                self.registry,
                {
                    "revision": saved["revision"],
                    "defaults": self.defaults,
                    "metadata_resources": self.cpu,
                },
                prepared=self.verified,
            )
        request = {
            "profile": "gpu",
            "node": "mini",
            "game": str(fixture.game),
            "scan_seconds": 60,
            "all_computers": True,
            "user_config_snapshot": {"schema": 1, "source_path": "", "values": {}},
        }
        original = execution.test_plan

        def slow_probe(*args):
            plan = original(*args)
            plan["stages"][0]["inputs"] = {"delay": 2}
            return plan

        with patch.object(execution, "test_plan", side_effect=slow_probe):
            first = execution.start_test(self.registry, request)
        self.assertEqual(sum(bool(row.get("status")) for row in first["tests"]), 2)
        directory, built = execution.generation(self.registry)
        initial_tests = copy.deepcopy(built["tests"])
        execution.start_test(self.registry, request)
        self.assertEqual(execution.generation(self.registry)[1]["tests"], initial_tests)
        deadline = time.monotonic() + 30
        while time.monotonic() < deadline:
            status = execution.qualification_status(self.registry, tick=True)
            if sum(row["passed"] for row in status["tests"]) == 2:
                break
            time.sleep(0.02)
        self.assertEqual(sum(row["passed"] for row in status["tests"]), 2, status)
        windows = []
        for test in initial_tests.values():
            plan = read_json(Path(test["registry"]) / "plan.json")
            game = Path(plan["source_identity"]["game_directory"])
            self.assertNotEqual(game, fixture.game)
            self.assertEqual(test["sample"], str(fixture.game))
            attempt = next(
                (
                    game / "_hockeymon/workflows" / test["workflow"] / "attempts"
                ).iterdir()
            )
            worker = read_json(attempt / "worker/state.json")
            windows.append((worker["started_ms"], worker["time_ms"]))
        self.assertLess(
            max(start for start, _ in windows), min(end for _, end in windows)
        )
        execution.start_test(self.registry, request)
        final = execution.generation(self.registry)[1]["tests"]
        self.assertEqual(len(final), 3)
        for key, test in initial_tests.items():
            self.assertEqual(final[key], test)

    def test_qualification_resumes_real_native_workers_before_releasing_sample(self):
        import hstream_workflow_controller_test as fixtures

        fixture = fixtures.ControllerTest()
        fixture.setUp()
        self.addCleanup(fixture.tearDown)
        self.draft["game_roots"] = [str(fixture.root)]
        self.draft["profiles"]["gpu"]["nodes"] = ["mini"]
        saved = self.save()
        config = self.compile()
        # Execute the real controller/native worker protocol with CPU fixtures;
        # Slurm command acceptance/retirement has its separate scheduler suite.
        for key in ("metadata", "gpu"):
            profile = copy.deepcopy(fixture.profile)
            profile["capabilities"] = execution.CPU + execution.GPU
            profile["resources"]["nodes"] = ["mini"] if key == "gpu" else []
            profile["pool"] = key
            config["profiles"][key] = profile
        config["profiles"]["alias"] = copy.deepcopy(config["profiles"]["gpu"])
        config["profiles"]["alias"]["label"] = "Another GPU choice"
        with patch.object(execution, "compile_configuration", return_value=config):
            execution.build(
                self.registry,
                {
                    "revision": saved["revision"],
                    "defaults": self.defaults,
                    "metadata_resources": self.cpu,
                },
                prepared=self.verified,
            )
        request = {
            "profile": "gpu",
            "node": "mini",
            "game": str(fixture.game),
            "scan_seconds": 60,
            "user_config_snapshot": {"schema": 1, "source_path": "", "values": {}},
        }
        first = execution.start_test(self.registry, request)
        self.assertFalse(first["tested"])
        self.assertEqual(len(first["tests"]), 1)
        self.assertEqual(set(first["tests"][0]["profiles"]), {"gpu", "alias"})
        self.assertEqual(first["tests"][0]["game"], str(fixture.game))
        with self.assertRaisesRegex(WorkflowError, "previous test"):
            execution.start_test(self.registry, request)
        deadline = time.monotonic() + 45
        while time.monotonic() < deadline:
            status = execution.qualification_status(self.registry, tick=True)
            if status["tested"]:
                break
            time.sleep(0.02)
        self.assertTrue(status["tested"], status)
        self.assertFalse((fixture.game / "_hockeymon/test-owner.json").exists())
        self.assertEqual(len(status["tests"][0]["status"]["nodes"]), 1)
        self.assertTrue(
            all(
                len(stage["attempts"]) == 1
                for stage in status["tests"][0]["status"]["nodes"]
            )
        )
        self.assertTrue(
            execution.qualification_status(self.registry, tick=False)["tested"]
        )


if __name__ == "__main__":
    unittest.main()
