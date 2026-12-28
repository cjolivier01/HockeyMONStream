#!/usr/bin/env python3
"""`make -j N <target>` reaches Bazel as --jobs=N, with the host's own GNU make.

GNU make before 4.4 leaves -j out of MAKEFLAGS while it reads the makefile, so a
makefile that reads the flag there forwards nothing on those hosts. Each case
runs the real Makefile from an empty directory: a dry run for the recipe's text,
and a benchmark target with a stand-in `python3` for what the recipe's own
environment holds.
"""

import os
import re
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

MAKEFILE = Path(__file__).resolve().parents[1] / "Makefile"

# What the caller's own make, or an earlier case, would otherwise hand down.
INHERITED = ("MAKEFLAGS", "MFLAGS", "MAKELEVEL", "MAKEOVERRIDES", "BAZEL", "BAZEL_JOBS", "GAME_ID", "BENCHMARK_ARGS")


@unittest.skipUnless(shutil.which("make"), "needs GNU make")
class MakefileJobsTest(unittest.TestCase):
    def setUp(self):
        scratch = tempfile.TemporaryDirectory()
        self.addCleanup(scratch.cleanup)
        self.directory = Path(scratch.name)
        self.environment = {name: value for name, value in os.environ.items() if name not in INHERITED}

    def make(self, *arguments, environment=None):
        command = ["make", "--no-print-directory", "-f", str(MAKEFILE), *arguments]
        result = subprocess.run(command, cwd=self.directory, env=environment or self.environment,
                                capture_output=True, text=True, timeout=120)
        self.assertEqual(result.returncode, 0, f"{command}\n{result.stdout}{result.stderr}")
        return result.stdout

    def recipe_jobs(self, *arguments):
        """The --jobs options in the command the hstream-cli recipe would run."""
        command = self.make("-n", *arguments, "hstream-cli")
        self.assertIn("//src/apps/hstream-cli:hstream-cli", command)
        return re.findall(r"--jobs=\S*", command)

    def exported_jobs(self, target, *arguments):
        """BAZEL_JOBS as the benchmark script of `target` is started with it."""
        tools = self.directory / "tools"
        tools.mkdir(exist_ok=True)
        stand_in = tools / "python3"
        stand_in.write_text('#!/bin/sh\nprintf \'script=%s jobs=[%s]\\n\' "$1" "$BAZEL_JOBS"\n')
        stand_in.chmod(0o755)
        environment = dict(self.environment, PATH=f"{tools}{os.pathsep}{self.environment['PATH']}")
        output = self.make(*arguments, target, "GAME_ID=probe", environment=environment)
        match = re.fullmatch(r"script=(\S+) jobs=\[(.*)\]\n", output)
        self.assertIsNotNone(match, output)
        return match.group(1), match.group(2)

    def test_a_job_count_is_forwarded_however_it_is_spelled(self):
        for arguments, expected in (
            (("-j", "1"), "1"),  # make starts no job server for one job
            (("-j1",), "1"),
            (("-j", "3"), "3"),
            (("-j3",), "3"),
            (("--jobs=3",), "3"),
            (("-k", "-j", "4"), "4"),
            (("-j", "2", "BENCHMARK_ARGS=--seconds 20"), "2"),
        ):
            with self.subTest(arguments=arguments):
                self.assertEqual(self.recipe_jobs(*arguments), [f"--jobs={expected}"])

    def test_unlimited_jobs_ask_bazel_for_its_own_choice(self):
        self.assertEqual(self.recipe_jobs("-j"), ["--jobs=auto"])

    def test_no_job_option_leaves_bazel_its_default(self):
        self.assertEqual(self.recipe_jobs(), [])

    def test_an_explicit_count_wins(self):
        self.assertEqual(self.recipe_jobs("BAZEL_JOBS=7"), ["--jobs=7"])
        self.assertEqual(self.recipe_jobs("-j", "3", "BAZEL_JOBS=7"), ["--jobs=7"])

    def test_the_benchmark_scripts_are_started_with_the_count(self):
        for target in ("benchmark-stitching", "benchmark-decode", "benchmark-detection"):
            script = f"scripts/{target.replace('-', '_')}.py"
            for arguments, expected in ((("-j", "1"), "1"), (("-j", "2"), "2"), (("-j",), "auto"), ((), ""),
                                        (("BAZEL_JOBS=5",), "5"), (("-j", "3", "BAZEL_JOBS=5"), "5")):
                with self.subTest(target=target, arguments=arguments):
                    self.assertEqual(self.exported_jobs(target, *arguments), (script, expected))


if __name__ == "__main__":
    unittest.main()
