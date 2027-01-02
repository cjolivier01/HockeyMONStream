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
import re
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
        # A retirement is proved from this computer's process table within
        # twice this limit and two polling intervals. The harness's 150 ms
        # leave 0.4 s, and on a busy computer the proof took longer now and
        # then: the worker then answers that the retirement is unproved. A
        # retirement that is proved sooner ends sooner, and no test here is
        # about how long one may take.
        limits = self.request["limits"]
        limits["retire_ms"] = max(limits["retire_ms"], 5000)
        # The harness ends a session after twenty seconds. Several tests here
        # wait for a pass over a slow directory or for a few passes, which a
        # busy computer stretches past that: the session then ends on its
        # deadline, and the test fails on the wrong error.
        limits["timeout_ms"] = max(limits["timeout_ms"], 120000)
        super().start(environment=environment)
        if environment and "LD_PRELOAD" in environment:
            # The loader ignores a preload it cannot find, and every test
            # here would then pass over a directory that is not slow.
            maps = Path(f"/proc/{self.process.pid}/maps").read_text()
            self.assertIn(str(SLOW_DIRECTORY_SHIM), maps, "The shim is not loaded")

    def test_unopenable_scratch_is_removed_and_the_task_can_run(self):
        self.request["local_scratch"] = True
        asked = self.workspace / "asked"
        self.start(
            environment={
                **os.environ,
                "LD_PRELOAD": str(SLOW_DIRECTORY_SHIM),
                "HSTREAM_DENY_SCRATCH_OPEN": "1",
                "HSTREAM_ASKED_LOG": str(asked),
            }
        )
        task = self.launch("import os; assert not os.getenv('HSTREAM_WORKER_SCRATCH_DIR')")
        self.assertEqual(self.completed(task)["returncode"], 0)
        self.finish()
        [path] = [
            line.removeprefix("denied:")
            for line in asked.read_text().splitlines()
            if line.startswith("denied:")
        ]
        self.assertFalse(Path(path).exists())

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

    def record(self, asked):
        """The shim's record in `asked`: every question that writes a file
        out, and every name read beneath the workspace."""
        return {
            "HSTREAM_ASKED_LOG": str(asked),
            "HSTREAM_ASKED_BENEATH": str(self.workspace.resolve()),
        }

    def patient(self):
        """Give this test's operations a minute each.

        The harness gives one five seconds, and the worker publishes each
        answer through a file it synchronizes with its directory: on a
        computer whose disk is busy an answer takes longer now and then. The
        tests that call this count what a pass does or wait for passes; none
        of them is about how fast an operation is.
        """
        harness = WorkerTest.until
        self.until = lambda predicate, seconds=5: harness(self, predicate, max(seconds, 60))

    def ended(self):
        result = json.loads((self.root / "result.json").read_text())
        self.assertTrue(result["stopped"])
        return result

    def finish(self):
        # The harness's own, with a minute for the session to end where it
        # gives five seconds: a session publishes its result through files it
        # synchronizes, and proves its tasks gone first.
        self.assertTrue(self.call("finish")["ok"])
        try:
            self.assertEqual(self.process.wait(timeout=60), 0)
        except subprocess.TimeoutExpired:
            self.fail("The session did not end within a minute of being told to")
        self.ended()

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
        # before the loop went on would answer no command meanwhile. Commands
        # are sent one after another until a pass has read every name of the
        # directory, and each answer is noted in the shim's record of what
        # the pass read: several answers lie between the first name and the
        # last of that pass. No answer is timed. Between two looks for a
        # command lie the loop's wait and one slice, under three polling
        # intervals, but a busy computer makes a single answer a second late
        # now and then, and a bound on the slowest one failed there.
        asked = Path(self.temporary.name + ".asked")
        self.addCleanup(lambda: asked.unlink(missing_ok=True))
        entries = 200
        environment = {**self.slow(entries), **self.record(asked)}
        # The session and its task are given two minutes: a pass over this
        # directory takes seven seconds on an idle computer and several times
        # that on a busy one, and the harness's ten seconds for a task ended
        # the task first there.
        self.request["limits"]["timeout_ms"] = 120000
        # This test sends some seventy commands, and on a computer whose
        # disk was busy one answer in a run took longer than the harness's
        # five seconds.
        self.patient()
        self.start(environment=environment)
        task = self.launch("import time; time.sleep(200)", timeout=120000)

        def reads():
            # The record's whole lines, and where the pass read a name of the
            # slow directory (its files have five digits for a name).
            lines = asked.read_text().split("\n")[:-1] if asked.exists() else []
            return lines, [
                index for index, line in enumerate(lines) if re.fullmatch(r"read:[0-9]{5}", line)
            ]

        deadline = time.monotonic() + 100
        while len(reads()[1]) < entries and time.monotonic() < deadline:
            state = self.call("poll", task=task)["result"]
            self.assertIsNone(state["returncode"])
            with asked.open("a") as record:
                record.write("answered\n")
        lines, read = reads()
        self.assertGreaterEqual(len(read), entries, "No storage pass read the directory")
        first, last = read[0], read[entries - 1]
        self.assertEqual(
            len({lines[index] for index in read[:entries]}),
            entries,
            "The first reads are not one pass over the directory",
        )
        self.assertGreaterEqual(
            lines[first:last].count("answered"),
            5,
            "A storage pass kept commands waiting until it had ended",
        )
        self.assertTrue(self.call("retire-task", task=task)["result"]["stopped"])
        self.finish()
        # The record holds the names read beneath the workspace and no other:
        # the retirement above read this computer's process table with the
        # shim loaded, and a note for each of its thousand names made
        # retirements late.
        self.assertNotIn(
            "read:self",
            asked.read_text().split("\n"),
            "The shim noted names read outside the workspace",
        )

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
            self.assertEqual(self.process.wait(timeout=30), 1)
        except subprocess.TimeoutExpired:
            self.fail("The session went on half a minute after its lease ran out")
        self.assertIn("lease expired", self.ended()["error"])
        retired = float((self.workspace / "retired").read_text())
        began, written = renewed[-1]
        # The last lease was read within one iteration of being written and
        # found expired within one iteration of its timeout; an iteration is
        # two polling intervals and one read, and the task's guard looks for
        # its signal once a polling interval: six in all, a third of a second.
        # Twenty seconds allow a busy computer, where the task's own answer
        # to its signal is late too. A pass that did not return to the loop
        # would take a minute.
        self.assertGreaterEqual(retired - began, timeout)
        self.assertLess(retired - written, timeout + 20)

    def test_storage_over_its_bound_ends_the_session(self):
        self.request["limits"]["max_bytes"] = 1024 * 1024
        self.start()
        task = self.launch("import time; time.sleep(100)")
        (self.workspace / "oversized").write_bytes(b"x" * (2 * 1024 * 1024))
        # A pass begins a second after the last one ended, and this one is
        # over in a slice. The wait is the bound, a minute: a separate one of
        # five seconds was passed at 6.9 s on a busy computer.
        self.assertEqual(self.process.wait(timeout=60), 1)
        result = self.ended()
        self.assertIn("storage allowance", result["error"])
        self.assertTrue(result["tasks"][task]["stopped"])

    def test_storage_over_its_bound_ends_the_session_during_a_slow_pass(self):
        # 100 reads of 20 ms, three of them a slice: a pass spends two seconds
        # in the slow directory. The file that takes the workspace over its
        # bound is written once the shim's record shows a pass reading that
        # directory, so the pass under way or the next finds it: the session
        # ends on its bound while its passes are slow. Written before the
        # session had made a pass, the file was found in a slice on a file
        # system that gives its name before the slow directory's, and no
        # slow pass ran.
        asked = Path(self.temporary.name + ".asked")
        self.addCleanup(lambda: asked.unlink(missing_ok=True))
        environment = {**self.slow(100), **self.record(asked)}
        self.request["limits"]["max_bytes"] = 1024 * 1024
        self.patient()
        self.start(environment=environment)
        # Two minutes for the task: ended at the harness's ten seconds it
        # would be stopped before the session ends, whatever the bound did.
        task = self.launch("import time; time.sleep(200)", timeout=120000)
        self.until(
            lambda: asked.exists()
            and re.search(r"^read:[0-9]{5}$", asked.read_text(), re.MULTILINE)
        )
        (self.workspace / "oversized").write_bytes(b"x" * (2 * 1024 * 1024))
        # This pass and the next, with the second between them, at most. The
        # wait is the bound.
        self.assertEqual(self.process.wait(timeout=100), 1)
        result = self.ended()
        self.assertIn("storage allowance", result["error"])
        self.assertTrue(result["tasks"][task]["stopped"])

    def test_storage_pass_counts_across_its_slices(self):
        # No file is over the bound and no slice's three files are: forty
        # files of 64 kB exceed one megabyte only when a pass adds them all.
        environment = self.slow(40, size=64 * 1024)
        self.request["limits"]["max_bytes"] = 1024 * 1024
        self.start(environment=environment)
        self.assertEqual(self.process.wait(timeout=100), 1)
        self.assertIn("storage allowance", self.ended()["error"])

    def test_no_pass_asks_for_what_writes_a_file_out(self):
        # A pass asks for a file's type and size, which are all it uses, and
        # not for its times. Asked for those, an NFS client first writes out
        # what a task has written to the file and waits for all of it: about
        # a 10 GiB file that a job wrote from its file cache, faster than
        # the file server took it, one such answer took over three minutes,
        # to the end of the write, and the worker looks for no command while
        # it waits. Asked for the type and the size alone during such a
        # write, a file of that size answered in 69 ms at the longest. One
        # computer's page cache hides the write-out, so this checks the
        # question a pass asks; the wait itself takes a file server.
        asked = Path(self.temporary.name + ".asked")
        self.addCleanup(lambda: asked.unlink(missing_ok=True))
        (self.workspace / "written").write_bytes(b"x" * 4096)
        # The session and its task are given two minutes, since the wait
        # below can take half of one: a task ended at the harness's ten
        # seconds cannot be retired at the end.
        self.request["limits"].update(
            poll_ms=int(self.POLL * 1000), max_bytes=1024**3, timeout_ms=120000
        )
        environment = {
            **os.environ,
            "LD_PRELOAD": str(SLOW_DIRECTORY_SHIM),
            **self.record(asked),
        }
        self.patient()
        self.start(environment=environment)
        task = self.launch("import time; time.sleep(200)", timeout=120000)

        def noted():
            # Whole lines only: the worker may be writing the last one.
            return asked.read_text().split("\n")[:-1] if asked.exists() else []

        # The shim notes every name a read of a directory beneath the
        # workspace returns ("read:NAME") and every question that asks for a
        # file's times ("NAME"). A pass reads the name once, and the next pass
        # begins a second after it ended. The fourth reading is waited for,
        # however long a busy computer or a slow file system takes over it,
        # and none of the three passes before it may have asked: nothing is
        # counted after a fixed time.
        deadline = time.monotonic() + 30
        while noted().count("read:written") < 4 and time.monotonic() < deadline:
            time.sleep(0.05)
        lines = noted()
        readings = [index for index, line in enumerate(lines) if line == "read:written"]
        self.assertGreaterEqual(len(readings), 4, "The passes do not go on reading the workspace")
        for number, (reading, following) in enumerate(zip(readings, readings[1:4]), 1):
            self.assertNotIn(
                "written",
                lines[reading:following],
                f"Pass {number} asks for a file's times",
            )
        self.assertTrue(self.call("retire-task", task=task)["result"]["stopped"])
        self.finish()

    def test_only_a_question_that_writes_out_is_noted(self):
        # The shim's own record: a statx for the size alone, and one that
        # asks for the times but tells the client not to synchronize, write
        # nothing out, so neither is the question the test above looks for;
        # a statx for the times without that flag is.
        asked = Path(self.temporary.name + ".asked")
        self.addCleanup(lambda: asked.unlink(missing_ok=True))
        (self.workspace / "written").write_bytes(b"x" * 4096)
        program = (
            "import ctypes, os\n"
            "libc = ctypes.CDLL(None, use_errno=True)\n"
            "buffer = ctypes.create_string_buffer(256)\n"
            "times, size, dont_sync = 0x40 | 0x80, 0x200, 0x4000\n"
            "for name, flags, mask in ((b'cached', dont_sync, times), (b'sized', 0, size), (b'written', 0, times)):\n"
            "    os.link('written', name) if name != b'written' else None\n"
            "    assert libc.statx(-100, name, flags, mask, buffer) == 0, ctypes.get_errno()\n"
        )
        subprocess.run(
            [sys.executable, "-c", program],
            cwd=self.workspace,
            env={
                **os.environ,
                "LD_PRELOAD": str(SLOW_DIRECTORY_SHIM),
                "HSTREAM_ASKED_LOG": str(asked),
            },
            check=True,
        )
        self.assertEqual(
            [
                line
                for line in asked.read_text().split("\n")
                if line in ("cached", "sized", "written")
            ],
            ["written"],
        )

    def writing(self, size, bound):
        """A session bound to `bound` bytes whose task writes `size` bytes,
        synchronizes none of them and keeps the file open."""
        # Two minutes for the session and its task, and a minute for an
        # operation: the task writes eight megabytes and the test waits for
        # passes, and on a busy computer the harness's ten seconds ended the
        # task before the test retired it.
        self.request["limits"].update(
            poll_ms=int(self.POLL * 1000), max_bytes=bound, timeout_ms=120000
        )
        self.patient()
        self.start()
        return self.launch(
            "import time\n"
            "handle = open('growing', 'wb', buffering=0)\n"
            f"for _ in range({size} // 65536):\n"
            "    handle.write(b'x' * 65536)\n"
            "open('written', 'w').close()\n"
            "time.sleep(200)\n",
            timeout=120000,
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
            self.assertEqual(self.process.wait(timeout=60), 1)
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
