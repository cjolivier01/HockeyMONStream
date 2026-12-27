"""Storage accounting over a workspace whose directories are slow to read.

On shared storage every read of a directory can wait on the file server. The
worker takes a storage pass in slices of its session loop, so that a slow pass
keeps neither a command nor the lease waiting, and the bound still ends a
session. SlowDirectoryShim.c makes one directory slow on a local filesystem
and records what a pass asks about its entries.
"""

import errno
import json
import os
import subprocess
import sys
import threading
import time
import unittest
from pathlib import Path

# The harness is the worker test's, in this directory.
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from WorkerTest import WorkerTest

# Makes the directories of one name slow: see SlowDirectoryShim.c.
SLOW_DIRECTORY_SHIM = Path(
    os.environ.get(
        "HSTREAM_SLOW_DIRECTORY_SHIM",
        "src/libs/runtime_worker/slow_directory_shim.so",
    )
).resolve()


class WorkerStorageTest(WorkerTest):
    POLL = 0.05  # these sessions' polling interval, in seconds
    READ = 0.02  # how long each read of the slow directory waits

    def start(self, *, environment=None):
        super().start(environment=environment)
        if environment and "LD_PRELOAD" in environment:
            # The loader ignores a preload it cannot find, and every test
            # here would then pass over a directory that is not slow.
            maps = Path(f"/proc/{self.process.pid}/maps").read_text()
            self.assertIn(str(SLOW_DIRECTORY_SHIM), maps, "The shim is not loaded")

    def slow(self, entries, size=0):
        """A directory of `entries` files whose every read waits READ seconds."""
        directory = self.workspace / "slow"
        directory.mkdir()
        for index in range(entries):
            (directory / f"{index:05d}").write_bytes(b"x" * size)
        self.request["limits"].update(poll_ms=int(self.POLL * 1000), max_bytes=1024**3)
        return {
            **os.environ,
            "LD_PRELOAD": str(SLOW_DIRECTORY_SHIM),
            "HSTREAM_SLOW_DIRECTORY": "slow",
            "HSTREAM_SLOW_READDIR_MS": str(int(self.READ * 1000)),
        }

    def ended(self):
        result = json.loads((self.root / "result.json").read_text())
        self.assertTrue(result["stopped"])
        return result

    def directory_error(
        self, directory, error, *, remove=False, opening=False, delay=0
    ):
        self.request["limits"]["max_bytes"] = 1024 * 1024
        environment = {
            **os.environ,
            "LD_PRELOAD": str(SLOW_DIRECTORY_SHIM),
            "HSTREAM_SLOW_DIRECTORY": directory.name,
            "HSTREAM_SLOW_READDIR_MS": str(delay),
        }
        key = "HSTREAM_FDOPENDIR_ERROR" if opening else "HSTREAM_READDIR_ERROR"
        environment[key] = str(error)
        if remove:
            environment["HSTREAM_REMOVE_ON_ERROR"] = str(directory)
        # A failure on the first read can exit before /proc is inspected.
        # Each test checks a visible effect of the shim instead.
        super().start(environment=environment)

    def test_removed_open_directory_does_not_stop_the_task_or_accounting(self):
        preview = self.workspace / "preview"
        self.directory_error(preview, errno.ESTALE, remove=True)
        task = self.launch("import time; time.sleep(100)")
        preview.mkdir()
        self.until(lambda: not preview.exists())
        self.assertIsNone(self.call("poll", task=task)["result"]["returncode"])
        (self.workspace / "oversized").write_bytes(b"x" * (2 * 1024 * 1024))
        self.assertEqual(self.process.wait(timeout=10), 1)
        result = self.ended()
        self.assertIn("storage allowance", result["error"])
        self.assertTrue(result["tasks"][task]["stopped"])

    def test_cleanup_between_openat_and_fdopendir(self):
        preview = self.workspace / "preview"
        preview.mkdir()
        self.directory_error(preview, errno.ESTALE, opening=True, remove=True)
        self.until(lambda: not preview.exists())
        self.finish()

    def test_batch_finishing_during_a_stale_read_still_checks_removal(self):
        preview = self.workspace / "preview"
        preview.mkdir()
        # Let the task finish during a read longer than the entire slice.
        task = self.batch("import time; time.sleep(0.15)")
        self.directory_error(preview, errno.ESTALE, delay=500)
        result = self.batch_result()
        self.assertEqual(result["tasks"][task]["returncode"], 0)
        self.assertFalse(result["ok"])
        self.assertIn("stale entry still present", result["error"])

    def test_stale_directory_still_present_ends_the_session(self):
        preview = self.workspace / "preview"
        preview.mkdir()
        self.directory_error(preview, errno.ESTALE)
        self.assertEqual(self.process.wait(timeout=5), 1)
        self.assertIn("Cannot enumerate workspace directory", self.ended()["error"])

    def test_stale_workspace_root_ends_the_session(self):
        self.directory_error(self.workspace, errno.ESTALE)
        self.assertEqual(self.process.wait(timeout=5), 1)
        self.assertIn("Cannot enumerate workspace directory", self.ended()["error"])

    def test_other_read_error_is_fatal_even_if_the_directory_disappears(self):
        preview = self.workspace / "preview"
        preview.mkdir()
        self.directory_error(preview, errno.EIO, remove=True)
        self.assertEqual(self.process.wait(timeout=5), 1)
        self.assertFalse(preview.exists())
        self.assertIn(os.strerror(errno.EIO), self.ended()["error"])

    def test_commands_are_answered_while_a_storage_pass_is_slow(self):
        # 200 reads of 20 ms: one pass needs four seconds of the directory,
        # and the next begins a second after it. A pass that ran to its end
        # before the loop went on would keep a command waiting that long.
        environment = self.slow(200)
        self.start(environment=environment)
        task = self.launch("import time; time.sleep(100)")
        slowest = 0.0
        deadline = time.monotonic() + 3
        while time.monotonic() < deadline:
            began = time.monotonic()
            state = self.call("poll", task=task)["result"]
            slowest = max(slowest, time.monotonic() - began)
            self.assertIsNone(state["returncode"])
        # Between two looks for a command lie the loop's wait and one slice of
        # the pass: two polling intervals and one read, under three in all.
        # Twenty allow a busy host, and are a quarter of one such pass.
        self.assertLess(slowest, 20 * self.POLL)
        self.assertTrue(self.call("retire-task", task=task)["result"]["stopped"])
        self.finish()

    def test_lease_lost_during_a_slow_storage_pass_ends_the_session_at_once(self):
        # The pass does not read the lease between two entries: the loop does
        # between two slices. 3000 reads of 20 ms keep one pass under way for
        # the whole test, so every lease read here is one the loop made.
        timeout = 0.5
        environment = self.slow(3000)
        self.request["limits"]["client_timeout_ms"] = int(timeout * 1000)
        done = threading.Event()
        renewed = []

        def heartbeat():
            sequence = 0
            while not done.is_set():
                sequence += 1
                began = time.monotonic()
                self.write(
                    self.root / "client.json",
                    {"token": self.request["token"], "sequence": sequence},
                )
                renewed.append((began, time.monotonic()))
                done.wait(0.02)

        thread = threading.Thread(target=heartbeat)
        thread.start()
        try:
            self.start(environment=environment)
            # The task notes when the session's retirement reaches it; the two
            # processes share the monotonic clock.
            self.launch(
                "import os, signal, sys, time\n"
                "def retired(*_):\n"
                "    open('retired.new', 'w').write(str(time.monotonic()))\n"
                "    os.rename('retired.new', 'retired')\n"
                "    sys.exit(0)\n"
                "signal.signal(signal.SIGTERM, retired)\n"
                "time.sleep(100)\n"
            )
            time.sleep(0.5)
        finally:
            done.set()
            thread.join(timeout=2)
        try:
            self.assertEqual(self.process.wait(timeout=10), 1)
        except subprocess.TimeoutExpired:
            self.fail("The session went on ten seconds after its lease ran out")
        self.assertIn("lease expired", self.ended()["error"])
        retired = float((self.workspace / "retired").read_text())
        began, written = renewed[-1]
        # The last lease was read within one iteration of being written and
        # found expired within one iteration of its timeout; an iteration is
        # two polling intervals and one read, and the task's guard looks for
        # its signal once a polling interval: six in all. Twenty allow a busy
        # host. A pass that did not return to the loop would take a minute.
        self.assertGreaterEqual(retired - began, timeout)
        self.assertLess(retired - written, timeout + 20 * self.POLL)

    def test_storage_over_its_bound_ends_the_session(self):
        self.request["limits"]["max_bytes"] = 1024 * 1024
        self.start()
        task = self.launch("import time; time.sleep(100)")
        began = time.monotonic()
        (self.workspace / "oversized").write_bytes(b"x" * (2 * 1024 * 1024))
        self.assertEqual(self.process.wait(timeout=10), 1)
        # A pass begins a second after the last one ended, and this one is
        # over in a slice.
        self.assertLess(time.monotonic() - began, 5)
        result = self.ended()
        self.assertIn("storage allowance", result["error"])
        self.assertTrue(result["tasks"][task]["stopped"])

    def test_storage_over_its_bound_ends_the_session_during_a_slow_pass(self):
        # 100 reads of 20 ms, three of them a slice: a pass lasts about four
        # seconds. The file that takes the workspace over its bound is found
        # by the pass that reaches it, the one under way or the next.
        environment = self.slow(100)
        self.request["limits"]["max_bytes"] = 1024 * 1024
        self.start(environment=environment)
        task = self.launch("import time; time.sleep(100)")
        began = time.monotonic()
        (self.workspace / "oversized").write_bytes(b"x" * (2 * 1024 * 1024))
        self.assertEqual(self.process.wait(timeout=30), 1)
        # Two passes and the second between them, at most: nine seconds.
        self.assertLess(time.monotonic() - began, 15)
        result = self.ended()
        self.assertIn("storage allowance", result["error"])
        self.assertTrue(result["tasks"][task]["stopped"])

    def test_storage_pass_counts_across_its_slices(self):
        # No file is over the bound and no slice's three files are: forty
        # files of 64 kB exceed one megabyte only when a pass adds them all.
        environment = self.slow(40, size=64 * 1024)
        self.request["limits"]["max_bytes"] = 1024 * 1024
        self.start(environment=environment)
        self.assertEqual(self.process.wait(timeout=30), 1)
        self.assertIn("storage allowance", self.ended()["error"])

    def test_every_pass_asks_for_what_writes_a_file_out(self):
        # A pass asks for everything a stat holds about a file, its times
        # among them. On NFS the client first writes out what a task has
        # written to the file, so that one answer is as late as that takes;
        # it is also what puts those bytes on the file server once a pass,
        # and a reader on another computer depends on it for a file its
        # writer never synchronizes (a managed run's pipeline log). Asked for
        # the type and the size alone the pass did not wait, and that log
        # reached the other computer half a minute late. One computer's page
        # cache hides the write-out, so this checks the question; that
        # another NFS client then reads the bytes takes two computers.
        asked = Path(self.temporary.name + ".asked")
        self.addCleanup(lambda: asked.unlink(missing_ok=True))
        (self.workspace / "written").write_bytes(b"x" * 4096)
        # The session is given a minute, since the wait below can take half
        # of one.
        self.request["limits"].update(
            poll_ms=int(self.POLL * 1000), max_bytes=1024**3, timeout_ms=60000
        )
        environment = {
            **os.environ,
            "LD_PRELOAD": str(SLOW_DIRECTORY_SHIM),
            "HSTREAM_ASKED_LOG": str(asked),
        }
        self.start(environment=environment)
        task = self.launch("import time; time.sleep(100)")
        # A pass begins a second after the last one ended, so the third
        # question comes after two or three seconds. It is waited for, up to
        # half a minute: counted after a fixed time, the passes of a busy
        # computer, or of a workspace on a slow file system, came out one
        # short now and then.
        questions = 0
        deadline = time.monotonic() + 30
        while questions < 3 and time.monotonic() < deadline:
            time.sleep(0.1)
            if asked.exists():
                questions = asked.read_text().split("\n").count("written")
        self.assertGreaterEqual(questions, 3, "The pass does not ask for a file's times")
        self.assertTrue(self.call("retire-task", task=task)["result"]["stopped"])
        self.finish()

    def writing(self, size, bound):
        """A session bound to `bound` bytes whose task writes `size` bytes,
        synchronizes none of them and keeps the file open."""
        self.request["limits"].update(poll_ms=int(self.POLL * 1000), max_bytes=bound)
        self.start()
        return self.launch(
            "import time\n"
            "handle = open('growing', 'wb', buffering=0)\n"
            f"for _ in range({size} // 65536):\n"
            "    handle.write(b'x' * 65536)\n"
            "open('written', 'w').close()\n"
            "time.sleep(100)\n"
        )

    def stored(self, *, without=()):
        """What a full stat of every regular file of the workspace adds up to."""
        return sum(
            (Path(directory) / name).lstat().st_size
            for directory, _, names in os.walk(self.workspace)
            for name in names
            if name not in without and not (Path(directory) / name).is_symlink()
        )

    def test_a_file_being_written_is_counted_whole(self):
        # The bound is the file's own size, so the session's few small files
        # take the workspace over it only when the file counts for all that
        # the task wrote, synchronized or not.
        size = 8 * 1024 * 1024
        task = self.writing(size, size)
        try:
            self.assertEqual(self.process.wait(timeout=10), 1)
        except subprocess.TimeoutExpired:
            self.fail("The session went on with a file of its bound's size")
        result = self.ended()
        self.assertIn("storage allowance", result["error"])
        self.assertTrue(result["tasks"][task]["stopped"])
        self.assertLess(self.stored(without=("growing",)), 65536)

    def test_a_file_being_written_is_not_counted_for_more(self):
        # 64 kB of room for the session's own files: the workspace stays in
        # its bound through three passes, as a full stat of every file taken
        # after the task's writes were synchronized says it is.
        size = 8 * 1024 * 1024
        task = self.writing(size, size + 65536)
        self.until(lambda: (self.workspace / "written").exists())
        time.sleep(3.5)
        self.assertIsNone(self.process.poll(), "The session ended within its bound")
        descriptor = os.open(self.workspace / "growing", os.O_RDONLY)
        try:
            os.fsync(descriptor)
        finally:
            os.close(descriptor)
        stored = self.stored()
        self.assertGreaterEqual(stored, size)
        self.assertLessEqual(stored, size + 65536)
        self.assertTrue(self.call("retire-task", task=task)["result"]["stopped"])
        self.finish()


def load_tests(loader, standard, pattern):
    # The harness is WorkerTest's; its own cases run in runtime_worker_test.
    return unittest.TestSuite(
        WorkerStorageTest(name)
        for name in loader.getTestCaseNames(WorkerStorageTest)
        if name in vars(WorkerStorageTest)
    )


if __name__ == "__main__":
    unittest.main()
