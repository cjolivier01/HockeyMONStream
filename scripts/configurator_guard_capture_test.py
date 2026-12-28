#!/usr/bin/env python3
"""The configurator guard as a whole against a stand-in for the capture program, a script of this test's that
answers as either backend's does: which launches the guard makes for a backend, what it pins and expects of
each, and what it refuses. No launch of an application and no GPU.

configurator_guard_test.py holds what the comparison keeps of a launch's records. These cases run the guard's
own main, which reads the reference run's user configuration from beside the script: the rule names that
file."""
import contextlib
import io
import os
import pathlib
import stat
import sys
import tempfile
import unittest
from unittest import mock

import configurator_guard as guard

# A stand-in for a capture program. It answers `--benchmark-backend` with its backend's word. Any other
# launch is the guard's: it writes the document and the status where the guard's variable says, the records
# the guard looks for, the game's tracker file and, as NVIDIA's model preparation does, a runtime inference
# file for a launch that plays Program. NVIDIA's ends an accepted launch with OK; AMD's with its refusal,
# which exits with the status's number. FAULT changes one thing of that, for the guard to refuse.
STAND_IN = r'''#!/usr/bin/env python3
import os, pathlib, sys
BACKEND, FAULT = "@BACKEND@", "@FAULT@"
REFUSAL = "UNIMPLEMENTED: The stand-in prepares no model"
if sys.argv[1:] == ["--benchmark-backend"]:
    print("neither" if FAULT == "backend" else BACKEND)
    sys.exit(1 if FAULT == "backend-exit" else 0)
arguments = sys.argv[1:]
option = lambda name: next(word.split("=", 1)[1] for word in arguments if word.startswith(name + "="))
stitching = "--stitching-calibration-only" in arguments
profile = next(word.rsplit("=", 1)[1] for word in arguments if word.startswith("--options=runtime.gpu_memory_profile="))
converter = pathlib.Path(option("--settings-overlay")).read_text().split("video_converter: ")[1].strip()
application = pathlib.Path(arguments[arguments.index("-c") + 1])
application.read_text()  # the application file the launch is given is one the guard made
parser = next(line.strip() for line in (application.parent / "config_infer_yolov8_hockey.yaml").read_text().splitlines()
              if "custom-lib-path" in line)
capture = pathlib.Path(os.environ["HSTREAM_CONFIGURATOR_GUARD_OUTPUT"])
game = pathlib.Path(os.environ["HM_GAME_DIR"]) / arguments[arguments.index("-g") + 1]
print("HSTREAM_TIMING scope=startup step=process ms=1.5")
print("HSTREAM_STARTUP stage=stitching message=Discovering source chapters")
print(f"launched with: {' '.join(arguments[4:])}")
status, code = "OK", 0
if converter not in ("nvvideoconvert", "dsxvideoconvert"):
    status, code = "INVALID_ARGUMENT: runtime.video_converter must be nvvideoconvert or dsxvideoconvert", 3
else:
    if (not stitching and FAULT != "no-tracker") or FAULT == "tracker":
        (game / "_hockeymon/hstream-runtime").mkdir(exist_ok=True)
        (game / "_hockeymon/hstream-runtime/play_tracker_config-1.yaml").write_text("tracker: 1\n")
    if (BACKEND == "nvidia" and not stitching) != (FAULT == "inference"):
        engines = pathlib.Path(os.environ["HSTREAM_TENSORRT_CACHE_DIR"]) / "inference"
        engines.mkdir()
        (engines / "detector.runtime.yaml").write_text("property: {}\n")
    if BACKEND == "amd" and not stitching and FAULT != "prepared":
        status, code = REFUSAL, 12
    if FAULT == "exit":
        code = 0
    if FAULT == "words" and code:
        status = "UNIMPLEMENTED: The stand-in says it otherwise"
    if FAULT == "profile":
        profile = "another"
    if FAULT == "stitching" and stitching:
        status, code = REFUSAL, 12
(capture / "stage-0-0.yaml").write_text(
    f"runtime:\n  resolved_gpu_memory_profile: {profile}\npipeline:\n  application:\n    video-converter: {converter}\n"
    f"  primary-gie:\n    {parser}\n")
(capture / "stage-0.status").write_text(status + "\n")
sys.exit(code)
'''
REFUSAL = "UNIMPLEMENTED: The stand-in prepares no model"


class StandInTest(unittest.TestCase):
    """The guard's own run, against the stand-in."""

    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.directory = pathlib.Path(directory.name)
        self.state = self.directory / "state"
        (self.state / "hstream-runtime").mkdir(parents=True)
        (self.state / "config.yaml").write_text("game: {}\n")
        self.chapter = self.directory / "GX010106.MP4"
        self.chapter.write_text("a chapter\n")
        self.configs = self.directory / "configs"
        self.configs.mkdir()
        (self.configs / "ds_hockey_app_config.yaml").write_text("application: {}\n")
        for name in ("config_infer_yolov8_hockey.yaml", "config_infer_yolov8_hockey_fp16.yaml"):
            (self.configs / name).write_text("property:\n  custom-lib-path: libnvdsinfer_custom_impl_Yolo.so\n")
        self.programs = 0

    def program(self, backend, fault=""):
        self.programs += 1
        program = self.directory / f"program-{self.programs}" / "configurator_guard"
        program.parent.mkdir()
        program.write_text(STAND_IN.replace("@BACKEND@", backend).replace("@FAULT@", fault))
        program.chmod(program.stat().st_mode | stat.S_IXUSR)
        parser = program.with_name(program.name + ".runfiles") / "_main/src/libs/nvdsinfer_custom_impl_Yolo"
        parser.mkdir(parents=True)
        (parser / "libnvdsinfer_custom_impl_Yolo.so").write_text("the parser\n")
        return program

    def run_guard(self, program, *more, candidate=None):
        """The guard's exit, what it printed and its report directory. A failure it raises is the exit."""
        report = self.directory / f"report-{self.programs}-{len(list(self.directory.glob('report-*')))}"
        arguments = ["configurator_guard.py", "--base", str(program), "--base-config", str(self.configs), "--state",
                     str(self.state), "--chapters", str(self.chapter), "--report", str(report), *more]
        if candidate:
            arguments += ["--candidate", str(candidate), "--candidate-config", str(self.configs)]
        out = io.StringIO()
        environment = {"PATH": os.environ.get("PATH", "/usr/bin:/bin"), "TMPDIR": str(self.directory)}
        with mock.patch.object(sys, "argv", arguments), mock.patch.dict(os.environ, environment, clear=True), \
                contextlib.redirect_stdout(out), contextlib.redirect_stderr(io.StringIO()), \
                mock.patch.object(tempfile, "tempdir", str(self.directory)):
            try:
                guard.main()
                failure = None
            except (RuntimeError, ValueError, SystemExit) as error:
                failure = error
        return failure, out.getvalue(), report

    def test_status_names_are_exit_statuses(self):
        self.assertEqual(guard.status_exit("OK"), 0)
        self.assertEqual(guard.status_exit("UNIMPLEMENTED: The AMD application does not yet support models"), 12)
        self.assertEqual(guard.status_exit("INVALID_ARGUMENT: a: b"), 3)
        for text in ("", "ok", "OK: but", "SOMETHING: else", "UNIMPLEMENTED"[:-1] + ": x"):
            with self.subTest(text=text), self.assertRaises(ValueError):
                guard.status_exit(text)
        self.assertEqual(guard.status_exit("UNIMPLEMENTED"), 12)
        # The codes are the canonical ones, each under the name a status is printed with.
        self.assertEqual(
            guard.STATUS_CODES,
            {"OK": 0, "CANCELLED": 1, "UNKNOWN": 2, "INVALID_ARGUMENT": 3, "DEADLINE_EXCEEDED": 4, "NOT_FOUND": 5,
             "ALREADY_EXISTS": 6, "PERMISSION_DENIED": 7, "RESOURCE_EXHAUSTED": 8, "FAILED_PRECONDITION": 9,
             "ABORTED": 10, "OUT_OF_RANGE": 11, "UNIMPLEMENTED": 12, "INTERNAL": 13, "UNAVAILABLE": 14,
             "DATA_LOSS": 15, "UNAUTHENTICATED": 16})

    def test_the_launches_of_a_profile(self):
        accepted = guard.launch_arguments("program", "guard", "app.yaml", "low", "accepted")
        self.assertEqual(
            accepted,
            ["program", "-g", "guard", "-c", "app.yaml", "--enable-sources=URI-MULTIPLE",
             "--enable-sinks=ENCODE_PROGRAM_4K_FILE", "--start-time=60", "--options=telemetry.enabled=0",
             "--options=runtime.gpu_memory_profile=low"])
        self.assertEqual(guard.launch_arguments("program", "guard", "app.yaml", "low", "rejected"), accepted)
        self.assertEqual(
            guard.launch_arguments("program", "guard", "app.yaml", "standard", "stitching"),
            ["program", "-g", "guard", "-c", "app.yaml", "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE",
             "--stitching-calibration-only", "--start-time=60", "--options=telemetry.enabled=0",
             "--options=runtime.gpu_memory_profile=standard"])

    def test_nvidia_is_captured_as_before(self):
        failure, out, report = self.run_guard(self.program("nvidia"))
        self.assertIsNone(failure)
        cases = ["standard-accepted", "standard-rejected", "low-accepted", "low-rejected"]
        self.assertEqual(out.splitlines(), [f"{run} {case} passed" for run in ("base", "base-repeat") for case in cases])
        self.assertEqual((report / "backend").read_text(), "nvidia\n")
        work = pathlib.Path((report / "work").read_text().strip())
        self.assertTrue(work.name.startswith(guard.WORK_PREFIX) and not work.exists(), work)
        # The parser is the base program's, copied and pinned in the two inference files of every launch.
        self.assertEqual((report / "parser.sha256").read_text().split()[1], "libnvdsinfer_custom_impl_Yolo.so")
        case = report / "base/standard-accepted"
        self.assertIn(f"    custom-lib-path: {work}/libnvdsinfer_custom_impl_Yolo.so\n",
                      (case / "configuration/stage-0-0.yaml").read_text())
        self.assertEqual(sorted(path.name for path in case.iterdir()),
                         ["cli.log", "configuration", "exit", "game.json", "inference", "output.json",
                          "play_tracker_config-1.yaml", "protocol"])
        self.assertEqual((case / "inference/inference/detector.runtime.yaml").read_text(), "property: {}\n")
        self.assertEqual(((case / "exit").read_text(), (case / "configuration/stage-0.status").read_text()), ("0\n", "OK\n"))
        self.assertEqual((report / "base/low-rejected/exit").read_text(), "3\n")
        self.assertIn("--enable-sinks=ENCODE_PROGRAM_4K_FILE", (case / "cli.log").read_text())

    def test_amd_pins_no_parser_and_expects_no_inference_file(self):
        failure, out, report = self.run_guard(self.program("amd"), "--accepted-status", REFUSAL)
        self.assertIsNone(failure)
        self.assertEqual(len(out.splitlines()), 8)
        self.assertEqual((report / "backend").read_text(), "amd\n")
        self.assertFalse((report / "parser.sha256").exists())
        case = report / "base/low-accepted"
        self.assertIn("    custom-lib-path: libnvdsinfer_custom_impl_Yolo.so\n",
                      (case / "configuration/stage-0-0.yaml").read_text())
        self.assertEqual(sorted(path.name for path in case.iterdir()),
                         ["cli.log", "configuration", "exit", "game.json", "output.json", "play_tracker_config-1.yaml",
                          "protocol"])
        self.assertEqual(((case / "exit").read_text(), (case / "configuration/stage-0.status").read_text()),
                         ("12\n", REFUSAL + "\n"))
        # Without the status an accepted AMD launch ends with, the guard takes the refusal for a failure.
        failure, _, _ = self.run_guard(self.program("amd"))
        self.assertIn(f"Expected the standard launch to configure with OK: {REFUSAL}", str(failure))
        # And an AMD program that ends an accepted launch with OK is not the one the caller described.
        failure, _, _ = self.run_guard(self.program("amd", "prepared"), "--accepted-status", REFUSAL)
        self.assertIn(f"Expected the standard launch to configure with {REFUSAL}: OK", str(failure))

    def test_a_stitching_launch_runs_no_model_on_either_backend(self):
        for backend, more in (("nvidia", []), ("amd", ["--accepted-status", REFUSAL])):
            with self.subTest(backend=backend):
                failure, out, report = self.run_guard(self.program(backend), "--stitching-only", *more)
                self.assertIsNone(failure)
                self.assertEqual(
                    out.splitlines()[:6],
                    [f"base {profile}-{kind} passed" for profile in ("standard", "low")
                     for kind in ("accepted", "rejected", "stitching")])
                case = report / "base/standard-stitching"
                self.assertEqual(sorted(path.name for path in case.iterdir()),
                                 ["cli.log", "configuration", "exit", "game.json", "output.json", "protocol"])
                self.assertEqual(((case / "exit").read_text(), (case / "configuration/stage-0.status").read_text()),
                                 ("0\n", "OK\n"))
                self.assertIn("--enable-sinks=FAKE --stitching-calibration-only", (case / "cli.log").read_text())
        # A stitching launch ends with OK whatever an accepted one ends with.
        failure, _, _ = self.run_guard(self.program("amd", "stitching"), "--stitching-only", "--accepted-status", REFUSAL)
        self.assertIn(f"Expected the standard launch to configure with OK: {REFUSAL}", str(failure))
        # A tracker file a stitching launch generates is kept with its report.
        failure, _, report = self.run_guard(self.program("amd", "tracker"), "--stitching-only", "--accepted-status", REFUSAL)
        self.assertIsNone(failure)
        self.assertTrue((report / "base/low-stitching/play_tracker_config-1.yaml").is_file())

    def test_what_a_backend_generates_is_held(self):
        # An AMD launch that writes a runtime inference file, and an NVIDIA launch that writes none.
        for backend, more in (("amd", ["--accepted-status", REFUSAL]), ("nvidia", [])):
            with self.subTest(backend=backend):
                failure, _, _ = self.run_guard(self.program(backend, "inference"), *more)
                expected = 1 if backend == "nvidia" else 0
                self.assertIn(f"Expected one generated tracker configuration and {expected} generated inference "
                              "configurations", str(failure))
        # A refusal that exits as a success.
        failure, _, _ = self.run_guard(self.program("amd", "exit"), "--accepted-status", REFUSAL)
        self.assertIn(f"Expected the standard launch to configure with {REFUSAL}: {REFUSAL}", str(failure))
        # A refusal with the right exit status and other words is another refusal.
        failure, _, _ = self.run_guard(self.program("amd", "words"), "--accepted-status", REFUSAL)
        self.assertIn(f"Expected the standard launch to configure with {REFUSAL}: UNIMPLEMENTED: The stand-in says "
                      "it otherwise", str(failure))
        # A launch that resolves another profile than the one it was given.
        failure, _, _ = self.run_guard(self.program("nvidia", "profile"))
        self.assertIn("Expected the standard launch to configure with OK: OK", str(failure))
        # A launch that plays Program and generates no tracker configuration.
        failure, _, _ = self.run_guard(self.program("nvidia", "no-tracker"))
        self.assertIn("Expected one generated tracker configuration and 1 generated inference configurations",
                      str(failure))

    def test_the_programs_of_one_run_are_of_one_backend(self):
        failure, _, _ = self.run_guard(self.program("nvidia"), candidate=self.program("amd"))
        self.assertIsInstance(failure, SystemExit)
        failure, _, _ = self.run_guard(self.program("amd", "backend"))
        self.assertIn("does not say which backend it is built for: 'neither\\n'", str(failure))
        # A program that says a backend's word and fails has not said it.
        failure, _, _ = self.run_guard(self.program("amd", "backend-exit"))
        self.assertIn("does not say which backend it is built for: 'amd\\n'", str(failure))
        failure, _, _ = self.run_guard(self.program("amd"), "--accepted-status", "refused")
        self.assertIsInstance(failure, SystemExit)
        # Two programs of one backend are compared as a base and its candidate.
        failure, out, _ = self.run_guard(self.program("amd"), "--accepted-status", REFUSAL, candidate=self.program("amd"))
        self.assertIsNone(failure)
        self.assertEqual(out.splitlines()[-1], "candidate low-rejected passed")



if __name__ == "__main__":
    unittest.main()
