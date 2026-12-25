"""Exercise the installed native protocol using real Linux descendants."""

import base64
import hashlib
import json
import os
import shutil
import subprocess
import tempfile
import threading
import time
import unittest
import uuid
from pathlib import Path

SCHEMA = "hstream-runtime-worker-v1"
WORKER = Path(
    os.environ.get(
        "HSTREAM_RUNTIME_WORKER",
        "src/apps/hstream-runtime-worker/hstream-runtime-worker",
    )
).resolve()
# Makes reads of one file fail with ESTALE: see StaleReadShim.c.
STALE_READ_SHIM = Path(
    os.environ.get(
        "HSTREAM_STALE_READ_SHIM",
        "src/libs/runtime_worker/stale_read_shim.so",
    )
).resolve()


class WorkerTest(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.workspace = Path(self.temporary.name)
        self.root = self.workspace / "worker"
        self.root.mkdir(mode=0o700)
        self.python = str(Path(shutil.which("python3")).resolve())
        self.request = {
            "schema": SCHEMA,
            "id": "test",
            "token": uuid.uuid4().hex,
            "workspace": str(self.workspace),
            "files": {
                self.python: hashlib.sha256(Path(self.python).read_bytes()).hexdigest()
            },
            "limits": {
                "poll_ms": 10,
                "retire_ms": 150,
                "timeout_ms": 20000,
                "client_timeout_ms": 0,
                "max_bytes": 0,
                "max_log_bytes": 1024 * 1024,
                "max_tasks": 8,
            },
        }
        self.sequence = 0
        self.process = None

    def tearDown(self):
        if self.process is not None:
            if self.process.poll() is None:
                self.process.terminate()
            self.process.communicate(timeout=5)
        self.temporary.cleanup()

    def write(self, path, value):
        temporary = path.with_suffix(".tmp")
        temporary.write_text(json.dumps(value))
        temporary.chmod(0o600)
        temporary.replace(path)

    def until(self, predicate, seconds=5):
        deadline = time.monotonic() + seconds
        while time.monotonic() < deadline:
            value = predicate()
            if value:
                return value
            time.sleep(0.01)
        self.fail("Native runtime operation timed out")

    def start(self, *, environment=None):
        self.write(self.root / "request.json", self.request)
        self.process = subprocess.Popen(
            [str(WORKER), "--request", str(self.root / "request.json")],
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            env=environment,
        )
        self.until(
            lambda: (self.root / "state.json").exists()
            or self.process.poll() is not None
        )
        if not (self.root / "state.json").exists():
            self.fail(self.process.communicate()[1].decode())

    def batch(self, script, timeout=5000):
        task = uuid.uuid4().hex
        self.request["limits"]["max_tasks"] = 1
        self.request["batch"] = {
            "spec": {
                "id": task,
                "argv": [self.python, "-c", script],
                "cwd": str(self.workspace),
                "stdout": str(self.workspace / "task.log"),
                "stderr": str(self.workspace / "task.log"),
                "environment": {},
                "rotate_log": True,
                "timeout_ms": timeout,
            },
            "artifacts": [],
        }
        return task

    def batch_result(self):
        self.process.communicate(timeout=10)
        result = json.loads((self.root / "result.json").read_text())
        self.assertTrue(result["stopped"])
        self.assertEqual(
            result["request_sha256"],
            hashlib.sha256((self.root / "request.json").read_bytes()).hexdigest(),
        )
        return result

    def test_batch_finishes_without_controller_and_hashes_after_retirement(self):
        task = self.batch(
            "from pathlib import Path; Path('output').write_text('native evidence'); print('done')"
        )
        self.request["batch"]["artifacts"] = [
            {"path": str(self.workspace / "output"), "maximum": 100}
        ]
        self.start()
        result = self.batch_result()
        self.assertTrue(result["ok"], result)
        self.assertEqual(result["tasks"][task]["returncode"], 0)
        self.assertEqual(
            result["artifacts"][str(self.workspace / "output")]["sha256"],
            hashlib.sha256(b"native evidence").hexdigest(),
        )
        self.assertEqual((self.workspace / "task.log").read_text(), "done\n")

    def session_time(self, script):
        self.batch(script)
        began = time.monotonic()
        self.start()
        result = self.batch_result()
        ceiling = (time.monotonic() - began) * 1000
        # The task alone accounts for 300 ms, and the session cannot outlast
        # the process this test started and waited for.
        self.assertIs(type(result["elapsed_ms"]), int)
        self.assertGreaterEqual(result["elapsed_ms"], 300)
        self.assertLessEqual(result["elapsed_ms"], ceiling)
        return result

    def test_batch_reports_how_long_the_session_ran(self):
        self.assertTrue(self.session_time("import time; time.sleep(0.3)")["ok"])

    def test_failed_batch_still_reports_how_long_it_ran(self):
        result = self.session_time("import sys, time; time.sleep(0.3); sys.exit(3)")
        self.assertFalse(result["ok"])

    def test_batch_rotates_noisy_output_and_preserves_final_diagnostic(self):
        self.request["limits"].update(max_log_bytes=4096, poll_ms=1000, retire_ms=1000)
        self.batch("import sys; sys.stdout.write('x'*10000000+'final diagnostic\\n')")
        self.start()
        result = self.batch_result()
        self.assertTrue(result["ok"], result)
        logs = list(self.workspace.glob("task.log*"))
        self.assertEqual(len(logs), 2)
        self.assertLessEqual(sum(p.stat().st_size for p in logs), 8192)
        self.assertTrue(
            (self.workspace / "task.log").read_bytes().endswith(b"final diagnostic\n")
        )

    def test_cursor_tracks_rotations_and_committed_tail_after_exit(self):
        limit = 1024 * 1024
        self.request["limits"]["max_log_bytes"] = limit
        task = self.batch(
            "from pathlib import Path; import os,time\n"
            "while not Path('resume').exists(): time.sleep(.01)\n"
            f"os.write(1, b'x' * {3 * limit - 5}); os.write(2, b'error'); "
            "os.write(1, b'actual stdout\\n'); os.write(2, b'actual stderr\\n')"
        )
        self.request["batch"]["spec"]["report_log_cursor"] = True
        self.start()
        cursor_path = self.root / "tasks" / task / "log.json"
        self.until(cursor_path.is_file)
        first = json.loads(cursor_path.read_text())
        self.assertEqual(
            (first["generation"], first["previous_inode"], first["end"]), (0, "", 0)
        )
        self.assertRegex(first["stream"], r"^[0-9a-f]{32}$")
        (self.workspace / "resume").touch()
        self.assertTrue(self.batch_result()["ok"])
        log = self.workspace / "task.log"
        previous = self.workspace / "task.log.1"
        self.assertEqual(log.read_bytes(), b"actual stdout\nactual stderr\n")
        self.assertEqual(previous.stat().st_size, limit)
        self.assertTrue(previous.read_bytes().endswith(b"error"))
        self.assertEqual(set(self.workspace.glob("task.log*")), {log, previous})
        self.assertEqual(
            json.loads(cursor_path.read_text()),
            {
                "stream": first["stream"],
                "segment_bytes": limit,
                "generation": 3,
                "inode": str(log.stat().st_ino),
                "end": log.stat().st_size,
                "previous_inode": str(previous.stat().st_ino),
            },
        )

    def test_unavailable_live_cursor_preserves_task_result(self):
        task = self.batch(
            "from pathlib import Path; import time\n"
            "while not Path('resume').exists(): time.sleep(.01)\n"
            "print('pipeline completed', flush=True)"
        )
        self.request["batch"]["spec"]["report_log_cursor"] = True
        self.start()
        cursor = self.root / "tasks" / task / "log.json"
        self.until(cursor.is_file)
        cursor.unlink()
        cursor.mkdir()
        (self.workspace / "resume").touch()
        self.assertTrue(self.batch_result()["ok"])
        self.assertEqual(
            (self.workspace / "task.log").read_text(), "pipeline completed\n"
        )

    def test_batch_cancel_is_bound_to_current_epoch_and_retires_detached_child(self):
        task = self.batch(
            "import subprocess,sys,time; from pathlib import Path; p=subprocess.Popen([sys.executable,'-c','import os,time; os.setsid(); time.sleep(60)']); Path('child.new').write_text(str(p.pid)); Path('child.new').rename('child'); time.sleep(60)"
        )
        cancel = self.workspace / "intent.json"
        self.write(cancel, {"id": "owner", "epoch": 1})
        self.request["cancel_files"] = [
            {"path": str(cancel), "match": {"id": "owner", "epoch": 2}}
        ]
        self.start()
        self.until((self.workspace / "child").exists)
        child = int((self.workspace / "child").read_text())
        self.assertIsNone(self.process.poll())
        self.write(cancel, {"id": "owner", "epoch": 2})
        result = self.batch_result()
        self.assertTrue(result["cancelled"])
        self.assertTrue(result["tasks"][task]["stopped"])
        self.assertFalse(Path(f"/proc/{child}").exists())

    def test_batch_artifact_failure_discards_partial_receipts(self):
        self.batch("from pathlib import Path; Path('output').write_text('complete')")
        self.request["batch"]["artifacts"] = [
            {"path": str(self.workspace / "output"), "maximum": 100},
            {"path": str(self.workspace / "missing"), "maximum": 100},
        ]
        self.start()
        result = self.batch_result()
        self.assertFalse(result["ok"])
        self.assertEqual(result["artifacts"], {})

    def test_batch_cancel_before_launch_has_exact_empty_retirement(self):
        self.batch("raise AssertionError('must not launch')")
        cancel = self.workspace / "intent.json"
        self.write(cancel, {"token": "current"})
        self.request["cancel_files"] = [
            {"path": str(cancel), "match": {"token": "current"}}
        ]
        self.start()
        result = self.batch_result()
        self.assertTrue(result["cancelled"])
        self.assertEqual(result["tasks"], {})

    def test_batch_deadline_does_not_publish_success_artifacts(self):
        task = self.batch(
            "import time; from pathlib import Path; Path('output').write_text('partial'); time.sleep(60)",
            timeout=100,
        )
        self.request["batch"]["artifacts"] = [
            {"path": str(self.workspace / "output"), "maximum": 100}
        ]
        self.start()
        result = self.batch_result()
        self.assertFalse(result["ok"])
        self.assertTrue(result["tasks"][task]["timed_out"])
        self.assertEqual(result["artifacts"], {})

    def test_batch_unsets_inherited_environment_and_keeps_managed_snapshot(self):
        self.batch(
            "import os; assert 'HSTREAM_ARCHIVE_RUN_ID' not in os.environ; assert os.environ['HSTREAM_USER_CONFIG_SNAPSHOT']=='frozen'"
        )
        self.request["batch"]["spec"].update(
            unset_environment=[
                "HSTREAM_ARCHIVE_RUN_ID",
                "HSTREAM_USER_CONFIG_SNAPSHOT",
            ],
            environment={"HSTREAM_USER_CONFIG_SNAPSHOT": "frozen"},
        )
        self.start(
            environment={
                **os.environ,
                "HSTREAM_ARCHIVE_RUN_ID": "old",
                "HSTREAM_USER_CONFIG_SNAPSHOT": "old",
            }
        )
        self.assertTrue(self.batch_result()["ok"])

    def call(self, operation, **payload):
        self.sequence += 1
        name = f"{self.sequence:020d}.json"
        self.write(
            self.root / "commands" / name,
            {
                "schema": SCHEMA,
                "token": self.request["token"],
                "sequence": self.sequence,
                "operation": operation,
                **payload,
            },
        )
        path = self.root / "replies" / name
        self.until(path.exists)
        value = json.loads(path.read_text())
        self.assertEqual(value["sequence"], self.sequence)
        self.assertEqual(value["token"], self.request["token"])
        path.unlink()
        return value

    def launch(self, program, timeout=10000):
        task = uuid.uuid4().hex
        response = self.call(
            "launch",
            spec={
                "id": task,
                "argv": [self.python, "-c", program],
                "cwd": str(self.workspace),
                "environment": {},
                "timeout_ms": timeout,
                "stdout": str(self.workspace / (task + ".log")),
                "stderr": str(self.workspace / (task + ".log")),
            },
        )
        self.assertTrue(response["ok"], response)
        return task

    def completed(self, task):
        def poll():
            response = self.call("poll", task=task)
            self.assertTrue(response["ok"], response)
            return response["result"] if response["result"]["stopped"] else None

        return self.until(poll)

    def finish(self):
        self.assertTrue(self.call("finish")["ok"])
        self.assertEqual(self.process.wait(timeout=5), 0)
        result = json.loads((self.root / "result.json").read_text())
        self.assertTrue(result["stopped"])

    def test_independent_stdin_and_preview_retirement(self):
        self.start()
        main = self.launch("import sys; print(sys.stdin.readline(), end='')")
        preview = self.launch("import time; time.sleep(100)")
        retired = self.call("retire-task", task=preview)
        self.assertTrue(retired["result"]["stopped"])
        self.assertIsNone(self.call("poll", task=main)["result"]["returncode"])
        data = base64.b64encode(b"seek 42\n").decode()
        self.assertEqual(
            self.call("stdin", task=main, data=data)["result"]["accepted"], 8
        )
        self.assertEqual(self.completed(main)["returncode"], 0)
        self.assertEqual((self.workspace / (main + ".log")).read_text(), "seek 42\n")
        self.finish()

    def test_live_protocol_output_is_synchronous_before_task_exit(self):
        self.start()
        task = self.launch("""import fcntl, os, sys
for descriptor in (1, 2):
    assert fcntl.fcntl(descriptor, fcntl.F_GETFL) & os.O_DSYNC
os.write(1, b'ready\\n')
os.write(2, b'diagnostic\\n')
sys.stdin.readline()
os.write(1, b'ack\\n')
""")
        log = self.workspace / (task + ".log")
        self.until(lambda: log.exists() and log.read_bytes() == b"ready\ndiagnostic\n")
        self.assertIsNone(self.call("poll", task=task)["result"]["returncode"])
        self.assertTrue(
            self.call("stdin", task=task, data=base64.b64encode(b"stop\n").decode())[
                "ok"
            ]
        )
        self.assertEqual(self.completed(task)["returncode"], 0)
        self.assertEqual(log.read_bytes(), b"ready\ndiagnostic\nack\n")
        self.finish()

    def test_batch_capture_does_not_synchronize_inside_supervisor(self):
        self.batch("import time; print('ready', flush=True); time.sleep(1)")
        self.start()
        log = self.workspace / "task.log"
        self.until(lambda: log.exists() and log.read_bytes() == b"ready\n")
        descriptors = Path(f"/proc/{self.process.pid}/fd")
        captures = [fd for fd in descriptors.iterdir() if fd.resolve() == log]
        self.assertTrue(captures)
        for fd in captures:
            info = (descriptors.parent / "fdinfo" / fd.name).read_text()
            fields = dict(line.split(":", 1) for line in info.splitlines())
            self.assertFalse(int(fields["flags"], 8) & os.O_DSYNC)
        self.assertTrue(self.batch_result()["ok"])

    def test_detached_resistant_descendant_is_reaped(self):
        self.start()
        task = self.launch("""import os, signal, time
pid = os.fork()
if pid == 0:
    os.setsid()
    signal.signal(signal.SIGTERM, signal.SIG_IGN)
    # The name appears with the pid in it. Written in place, the file is
    # there and empty first, and the test can read it then. Here the task
    # would also end at that moment, and the descendant be retired before
    # it writes.
    open('descendant.new', 'w').write(str(os.getpid()))
    os.rename('descendant.new', 'descendant')
    while True: time.sleep(1)
while not os.path.exists('descendant'): time.sleep(.01)
""")
        self.until(lambda: (self.workspace / "descendant").exists())
        descendant = int((self.workspace / "descendant").read_text())
        self.assertEqual(self.completed(task)["returncode"], 0)
        self.assertFalse(Path(f"/proc/{descendant}").exists())
        self.finish()

    def test_client_loss_retires_compute(self):
        self.request["limits"]["client_timeout_ms"] = 250
        self.start()
        self.launch("import time; time.sleep(100)")
        self.assertEqual(self.process.wait(timeout=5), 1)
        result = json.loads((self.root / "result.json").read_text())
        self.assertTrue(result["stopped"])
        self.assertIn("lease expired", result["error"])

    def test_atomic_heartbeat_replacement_preserves_the_session(self):
        self.request["limits"]["client_timeout_ms"] = 1000
        done = threading.Event()

        def heartbeat():
            sequence = 0
            while not done.is_set():
                sequence += 1
                self.write(
                    self.root / "client.json",
                    {"token": self.request["token"], "sequence": sequence},
                )
                done.wait(0.0005)

        thread = threading.Thread(target=heartbeat)
        thread.start()
        try:
            self.start()
            task = self.launch("import time; time.sleep(1.5)")
            self.assertEqual(self.completed(task)["returncode"], 0)
            self.finish()
        finally:
            done.set()
            thread.join(timeout=2)

    def stale(self, name, **every):
        """An environment in which every Nth open, fstat or read of `name` is stale."""
        return {
            **os.environ,
            "LD_PRELOAD": str(STALE_READ_SHIM),
            "HSTREAM_STALE_FILE": name,
            **{f"HSTREAM_STALE_{call.upper()}": str(n) for call, n in every.items()},
        }

    def heartbeat(self, done):
        sequence = 0
        while not done.is_set():
            sequence += 1
            self.write(
                self.root / "client.json",
                {"token": self.request["token"], "sequence": sequence},
            )
            done.wait(0.0005)

    def lease_survives_stale(self, call):
        # Over NFS the lease a read opened can be gone from the server by the
        # time it is examined; the call that examines it fails with ESTALE.
        self.request["limits"]["client_timeout_ms"] = 1000
        done = threading.Event()
        thread = threading.Thread(target=self.heartbeat, args=(done,))
        thread.start()
        try:
            self.start(environment=self.stale("client.json", **{call: 3}))
            task = self.launch("import time; time.sleep(1.5)")
            self.assertEqual(self.completed(task)["returncode"], 0)
            self.finish()
        finally:
            done.set()
            thread.join(timeout=2)

    def test_lease_whose_open_is_stale_is_read_again(self):
        self.lease_survives_stale("open")

    def test_lease_whose_fstat_is_stale_is_read_again(self):
        self.lease_survives_stale("fstat")

    def test_lease_whose_read_is_stale_is_read_again(self):
        self.lease_survives_stale("read")

    def test_lease_that_can_never_be_read_still_expires(self):
        # Skipping a stale read must not keep a session whose controller it
        # cannot hear from: the lease runs out as if nothing were written.
        self.request["limits"]["client_timeout_ms"] = 250
        done = threading.Event()
        thread = threading.Thread(target=self.heartbeat, args=(done,))
        thread.start()
        try:
            self.start(environment=self.stale("client.json", fstat=1))
            self.launch("import time; time.sleep(100)")
            self.assertEqual(self.process.wait(timeout=5), 1)
        finally:
            done.set()
            thread.join(timeout=2)
        result = json.loads((self.root / "result.json").read_text())
        self.assertTrue(result["stopped"])
        self.assertIn("lease expired", result["error"])

    def test_cancellation_watch_replaced_under_its_read_is_read_again(self):
        task = self.batch("import time; time.sleep(60)")
        cancel = self.workspace / "intent.json"
        self.write(cancel, {"id": "owner", "epoch": 1})
        self.request["cancel_files"] = [
            {"path": str(cancel), "match": {"id": "owner", "epoch": 2}}
        ]
        # One read of a document makes two fstat calls and two read calls, so
        # an even interval would fail every read; these fail a share of them.
        self.start(environment=self.stale("intent.json", fstat=3, read=5))
        # Many polls, a share of them stale, and the session is still there.
        time.sleep(0.5)
        self.assertIsNone(self.process.poll())
        self.write(cancel, {"id": "owner", "epoch": 2})
        result = self.batch_result()
        self.assertTrue(result["cancelled"])
        self.assertTrue(result["tasks"][task]["stopped"])

    def test_task_deadline_is_distinct_from_exit_success(self):
        self.start()
        task = self.launch("import time; time.sleep(100)", timeout=100)
        state = self.completed(task)
        self.assertTrue(state["timed_out"])
        self.assertNotEqual(state["returncode"], 0)
        self.finish()

    def test_compute_identity_and_hash_are_checked_together(self):
        self.start()
        path = self.workspace / "artifact"
        path.write_bytes(b"original")
        info = path.stat()
        value = self.call(
            "inspect",
            path=str(path),
            maximum=8,
            expected={"device": info.st_dev, "inode": info.st_ino},
        )
        self.assertTrue(value["ok"])
        self.assertEqual(
            value["result"]["sha256"], hashlib.sha256(b"original").hexdigest()
        )
        path.write_bytes(b"modified")
        self.assertFalse(
            self.call(
                "inspect",
                path=str(path),
                maximum=8,
                expected={"sha256": value["result"]["sha256"]},
            )["ok"]
        )
        self.finish()

    def test_symlink_escape_is_rejected(self):
        self.start()
        (self.workspace / "escaped").symlink_to("/etc/passwd")
        self.assertFalse(
            self.call("inspect", path=str(self.workspace / "escaped"), maximum=10000)[
                "ok"
            ]
        )
        self.finish()

    def test_fifo_reads_and_logs_cannot_block_supervision(self):
        fifo = self.workspace / "fifo"
        os.mkfifo(fifo)
        self.start()
        response = self.call("inspect", path=str(fifo), maximum=1024)
        self.assertFalse(response["ok"], response)
        response = self.call(
            "launch",
            spec={
                "id": uuid.uuid4().hex,
                "argv": [self.python, "-c", "print('must not run')"],
                "cwd": str(self.workspace),
                "environment": {},
                "timeout_ms": 1000,
                "stdout": str(fifo),
                "stderr": str(self.workspace / "err"),
            },
        )
        self.assertFalse(response["ok"], response)
        self.finish()
        result = subprocess.run(
            [str(WORKER), "--request", str(fifo)],
            capture_output=True,
            timeout=2,
            check=False,
        )
        self.assertEqual(result.returncode, 125)

    def test_missing_retirement_receipt_never_establishes_success(self):
        self.start()
        task = self.launch("import time; time.sleep(100)")
        (self.root / "tasks" / task / "retirement").unlink()
        self.process.terminate()
        self.assertEqual(self.process.wait(timeout=5), 1)
        result = json.loads((self.root / "result.json").read_text())
        self.assertFalse(result["ok"])

    def test_log_limit_cancels_producer(self):
        self.request["limits"]["max_log_bytes"] = 1024
        self.start()
        self.launch("import time; print('x'*4096, flush=True); time.sleep(100)")
        self.assertEqual(self.process.wait(timeout=5), 1)
        result = json.loads((self.root / "result.json").read_text())
        self.assertTrue(result["stopped"])
        self.assertIn("log allowance", result["error"])

    def test_session_cannot_replay(self):
        self.start()
        self.finish()
        replay = subprocess.run(
            [str(WORKER), "--request", str(self.root / "request.json")],
            check=False,
            capture_output=True,
        )
        self.assertNotEqual(replay.returncode, 0)
        self.assertIn(b"cannot be replayed", replay.stderr)

    def test_stale_command_token_retires_the_session(self):
        self.start()
        task = self.launch("import time; time.sleep(100)")
        self.write(
            self.root / "commands" / "00000000000000000002.json",
            {
                "schema": SCHEMA,
                "token": "c" * 32,
                "sequence": 2,
                "operation": "poll",
                "task": task,
            },
        )
        self.assertEqual(self.process.wait(timeout=5), 1)
        result = json.loads((self.root / "result.json").read_text())
        self.assertTrue(result["stopped"])
        self.assertIn("binding changed", result["error"])

    def test_changed_executable_is_rejected_before_launch(self):
        executable = self.workspace / "executable"
        shutil.copyfile("/bin/true", executable)
        executable.chmod(0o700)
        self.request["files"][str(executable)] = hashlib.sha256(
            executable.read_bytes()
        ).hexdigest()
        self.start()
        self.until(
            lambda: json.loads((self.root / "state.json").read_text())["status"]
            == "ready"
        )
        shutil.copyfile("/bin/false", executable)
        response = self.call(
            "launch",
            spec={
                "id": uuid.uuid4().hex,
                "argv": [str(executable)],
                "cwd": str(self.workspace),
                "environment": {},
                "timeout_ms": 1000,
                "stdout": str(self.workspace / "out"),
                "stderr": str(self.workspace / "err"),
            },
        )
        self.assertFalse(response["ok"])
        self.assertIn("executable changed", response["error"])
        self.finish()

    def test_invalid_protocol_is_rejected(self):
        for document in ("", "null", '{"schema":"old"}'):
            with self.subTest(document=document):
                path = self.root / "bad.json"
                path.write_text(document)
                result = subprocess.run(
                    [str(WORKER), "--request", str(path)],
                    check=False,
                    capture_output=True,
                )
                self.assertEqual(result.returncode, 125, result.stderr.decode())

    def test_read_grants_are_exact_and_content_bound(self):
        with tempfile.TemporaryDirectory() as outside:
            granted = Path(outside) / "baseline"
            granted.write_bytes(b"native defaults")
            other = Path(outside) / "ungranted"
            other.write_bytes(b"unrelated")
            self.request["read_files"] = [str(granted)]
            self.start()
            response = self.call("read", path=str(granted), maximum=1024)
            self.assertTrue(response["ok"], response)
            value = response["result"]
            self.assertEqual(base64.b64decode(value["data"]), b"native defaults")
            self.assertEqual(
                value["sha256"], hashlib.sha256(b"native defaults").hexdigest()
            )
            self.assertFalse(self.call("read", path=str(other), maximum=1024)["ok"])
            self.finish()

    def test_controller_loss_interrupts_long_file_inspection(self):
        self.request["limits"]["client_timeout_ms"] = 100
        path = self.workspace / "sparse-artifact"
        with path.open("wb") as output:
            output.truncate(1024**3)
        self.start()
        response = self.call("inspect", path=str(path), maximum=1024**3)
        self.assertFalse(response["ok"])
        self.assertIn("lease expired", response["error"])
        self.assertEqual(self.process.wait(timeout=5), 1)
        self.assertTrue(json.loads((self.root / "result.json").read_text())["stopped"])

    def test_inspection_keeps_enforcing_task_deadlines(self):
        path = self.workspace / "sparse-artifact"
        with path.open("wb") as output:
            output.truncate(512 * 1024**2)
        self.start()
        task = self.launch(
            "import time; time.sleep(.5); print('too late')", timeout=150
        )
        self.assertTrue(self.call("inspect", path=str(path), maximum=1024**3)["ok"])
        state = self.completed(task)
        self.assertTrue(state["timed_out"], state)
        self.assertNotEqual(state["returncode"], 0)
        self.assertNotIn("too late", (self.workspace / (task + ".log")).read_text())
        self.finish()

    def test_http_keeps_enforcing_other_task_deadlines(self):
        self.start()
        server = self.launch(
            """from http.server import BaseHTTPRequestHandler, HTTPServer
from pathlib import Path
import time
class Slow(BaseHTTPRequestHandler):
    def do_GET(self):
        time.sleep(1)
        self.send_response(200)
        self.end_headers()
        self.wfile.write(b'ok')
http = HTTPServer(('127.0.0.1', 0), Slow)
Path('port.new').write_text(str(http.server_port))
Path('port.new').rename('port')
http.handle_request()
http.server_close()
"""
        )
        self.until(lambda: (self.workspace / "port").exists())
        port = int((self.workspace / "port").read_text())
        task = self.launch(
            "import time; time.sleep(.5); print('too late')", timeout=150
        )
        response = self.call("http", port=port, path="/", method="GET", timeout_ms=3000)
        self.assertTrue(response["ok"], response)
        state = self.completed(task)
        self.assertTrue(state["timed_out"], state)
        self.assertNotEqual(state["returncode"], 0)
        self.assertEqual(self.completed(server)["returncode"], 0)
        self.finish()

    def test_accounting_tolerates_concurrent_directory_cleanup(self):
        self.request["limits"]["max_bytes"] = 1024**3
        self.start()
        task = self.launch("""from pathlib import Path
import time
root = Path('transient')
root.mkdir()
deadline = time.monotonic() + 2.5
while time.monotonic() < deadline:
    for i in range(250): (root / str(i)).mkdir()
    for i in range(250): (root / str(i)).rmdir()
root.rmdir()
""")
        self.assertEqual(self.completed(task)["returncode"], 0)
        self.finish()

    def test_compute_tool_alias_executes_pinned_shebang_and_rejects_replacement(self):
        binaries = self.workspace / "compute-bin"
        binaries.mkdir()
        script = binaries / "test-tool"
        script.write_text("#!/bin/sh\nprintf 'compute utility\\n'\n")
        script.chmod(0o700)
        self.request["tools"] = ["test-tool"]
        self.start(environment={**os.environ, "PATH": str(binaries)})
        self.until(
            lambda: json.loads((self.root / "state.json").read_text())["status"]
            == "ready"
        )

        def launch():
            return self.call(
                "launch",
                spec={
                    "id": uuid.uuid4().hex,
                    "argv": ["test-tool"],
                    "cwd": str(self.workspace),
                    "environment": {},
                    "timeout_ms": 1000,
                    "stdout": str(self.workspace / "out"),
                    "stderr": str(self.workspace / "err"),
                },
            )

        response = launch()
        self.assertTrue(response["ok"], response)
        self.assertEqual(self.completed(response["result"]["id"])["returncode"], 0)
        self.assertEqual((self.workspace / "out").read_text(), "compute utility\n")
        script.write_text("#!/bin/sh\nprintf 'changed\\n'\n")
        response = launch()
        self.assertFalse(response["ok"], response)
        self.assertIn("executable changed", response["error"])
        self.finish()

    def test_compute_file_resolution_pins_exact_bytes_and_aliases(self):
        alias = self.workspace / "python-alias"
        alias.symlink_to(self.python)
        self.request["files"] = {}
        self.request["resolve_files"] = [str(alias)]
        self.start()
        self.until(
            lambda: json.loads((self.root / "state.json").read_text())["status"]
            == "ready"
        )
        state = json.loads((self.root / "state.json").read_text())
        self.assertEqual(state["tools"][str(alias)], self.python)
        self.assertEqual(
            state["files"][self.python],
            hashlib.sha256(Path(self.python).read_bytes()).hexdigest(),
        )
        self.python = str(alias)
        task = self.launch("print('compute binary')")
        self.assertEqual(self.completed(task)["returncode"], 0)
        self.finish()

    def test_compute_resolution_does_not_override_qualified_hashes(self):
        self.request["files"][self.python] = "0" * 64
        self.request["resolve_files"] = [self.python]
        self.start()
        self.assertEqual(self.process.wait(timeout=5), 1)
        state = json.loads((self.root / "state.json").read_text())
        self.assertIn("Pinned runtime file changed", state["error"])
        self.assertTrue(state["stopped"])

    def test_compute_resolution_rejects_relative_paths(self):
        self.request["resolve_files"] = ["relative/python"]
        self.start()
        self.assertEqual(self.process.wait(timeout=5), 1)
        state = json.loads((self.root / "state.json").read_text())
        self.assertIn("must be absolute", state["error"])

    def test_qualified_runtime_alias_resolves_on_compute(self):
        alias = self.workspace / "qualified-python"
        alias.symlink_to(self.python)
        digest = self.request["files"].pop(self.python)
        self.request["files"][str(alias)] = digest
        self.python = str(alias)
        self.start()
        task = self.launch("print('qualified compute alias')")
        self.assertEqual(self.completed(task)["returncode"], 0)
        inspected = self.call(
            "inspect", path=str(alias), maximum=1024**3, expected={"sha256": digest}
        )
        self.assertTrue(inspected["ok"], inspected)
        self.finish()


if __name__ == "__main__":
    unittest.main()
