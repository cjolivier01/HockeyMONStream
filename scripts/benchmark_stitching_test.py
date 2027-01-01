#!/usr/bin/env python3
import argparse
import json
import io
import itertools
import os
from pathlib import Path
import re
import signal
import subprocess
import struct
import sys
import tempfile
import textwrap
import threading
import time
import unittest
from types import SimpleNamespace
from unittest import mock

import yaml

import benchmark_stitching as bench

# Stands in for run.sh and hstream-cli in a whole suite: it checks what every launch is
# given and prints what a stitching-only run prints.
SUITE_RUNTIME = '''#!/usr/bin/env python3
import os, signal, sys, time
args = sys.argv[1:]
if args == ["--benchmark-backend"]:
    print(os.environ["GPU_TYPE"]); sys.exit(0)
# Every launch runs on the suite's private copy, leaves the end of the run to the runner
# and may not create the account's preferences.
assert os.environ["HM_GAME_DIR"] == os.environ["FIXTURE_GAMES"], os.environ["HM_GAME_DIR"]
assert os.environ["HSTREAM_JOB_MANAGED_RUNTIME"] == "1"
repeat = "--benchmark-stitching-only" in args
assert ("--stitching-calibration-only" in args) != repeat and "--time-limit=86400" in args, args
if repeat:
    assert os.path.samefile("/proc/self/fd/0", os.devnull)
    stopped = False
    def stop(*_):
        global stopped
        stopped = True
    signal.signal(signal.SIGINT, stop)
    amd = os.environ["GPU_TYPE"] == "amd"
    if amd:
        assert sys.argv[0].endswith("/hstream-cli-one") and "--enable-sources=URI-MULTIPLE" in args
        assert "--options=runtime.amd.gpu_id=0" in args
    key = "--options=stitching.blend_mode=" if amd else "--stitcher-blend-mode="
    mode = next(arg[len(key):] for arg in args if arg.startswith(key))
    if mode != "laplacian":
        print("hmstitcher: blend mode " + mode)
with open(os.environ["FIXTURE_LOG"], "a") as log:
    log.write(" ".join(args) + "\\n")
if os.environ.get("FIXTURE_CREATE_PREFERENCES"):
    # What a first run on an account does without the managed-runtime marker.
    os.makedirs(os.path.join(os.environ["HOME"], ".hstream"), exist_ok=True)
    open(os.path.join(os.environ["HOME"], ".hstream/hstream.yaml"), "w").write("paths: {}\\n")
decode = "--options=stitching.enabled=false" in args
stitched = not decode or os.environ.get("FIXTURE_MISREPORT")
print("HSTREAM_PIPELINE_MODE mode=stitching-calibration-only downstream-video-stages=disabled")
print("Enabled bins: \\n%s  sink0\\n  source0\\n  source1" % ("  hmstitcher\\n" if stitched else ""))
if not decode:
    # The stitcher element says which hm-cupano class it built, from the option of the launch.
    n = "--options=stitching.use_cuda_pano_n=true" in args
    assert n or "--options=stitching.use_cuda_pano_n=false" in args, args
    said = {"other": [not n], "none": [], "both": [n, not n]}.get(os.environ.get("FIXTURE_STITCHER"), [n])
    for built in said:
        print("HSTREAM_STITCHER class=%s cameras=2" % ("CudaStitchPanoN" if built else "CudaStitchPano"))
rate = 100 if decode else 60
for value in (rate, rate + 1, rate + 2, rate + 3, 1):
    columns = "%d.00 (%d.00)" % (value, rate)
    print("**PERF: " + (columns + " " + columns if decode else columns), flush=True)
    time.sleep(0.03)
if repeat:
    if not os.environ.get("FIXTURE_EARLY_EOS"):
        while not stopped:
            time.sleep(0.01)
    print("HSTREAM_BATCH_REPEAT inputs=1 sources=2 outputs=42", flush=True)
    if os.environ.get("FIXTURE_EARLY_EOS") == "linger":
        while not stopped:
            time.sleep(0.01)
print("App run successful", flush=True)
'''


# What the colour sequences on the driver's terminal look like.
COLOURS = {'1': 'bold', '1;39': 'bold default', '2': 'dim', '3': 'italic', '32': 'green', '33': 'yellow',
           '36': 'cyan', '1;32': 'bold green', '1;36': 'bold cyan', '1;31': 'bold red', '1;33': 'bold yellow',
           '1;35': 'bold magenta', '1;2;36': 'bold dim cyan'}
COLOUR = re.compile(r'(\033\[[0-9;]*m)')
# The width of the terminal the live panel's test draws on.
TERMINAL_COLUMNS = 120


def terminal_lines(text):
    """What a terminal shows once `text` is written to it: its lines down to the one the cursor is on, each with
    its colour sequences. Rich redraws its live panel in place: it goes to the start of the panel's last line,
    erases the panel's lines from that one up and writes them again, under whatever was printed since. This
    follows a newline, a carriage return, a step up, the erasing of a line, and printable text or a colour
    sequence that begins where its line's text ends. It passes over the two sequences that hide the cursor and
    show it. It fails on anything else, on a line wider than the terminal, which would take two of the
    terminal's lines there, and when a line under the cursor's is not empty."""
    lines, row, column = [''], 0, 0
    for part in re.split(r'(\033\[[0-9;?]*[A-Za-z]|\r|\n)', text):
        if part == '\n':
            row, column = row + 1, 0
            if row == len(lines):
                lines.append('')
        elif part == '\r':
            column = 0
        elif part == '\033[1A':
            assert row, 'A step up from the first line'
            row -= 1
        elif part == '\033[2K':
            lines[row] = ''
        elif part and part not in ('\033[?25l', '\033[?25h'):  # Those two hide the cursor and show it.
            assert COLOUR.fullmatch(part) or part.isprintable(), part
            assert column == len(COLOUR.sub('', lines[row])), (part, column, lines[row])
            lines[row] += part
            column += 0 if part.startswith('\033') else len(part)
            assert column <= TERMINAL_COLUMNS, lines[row]
    assert not any(lines[row + 1:]), lines[row + 1:]
    return lines[:row + 1]


def shown(line):
    """A line of the terminal as its words, which are what its spaces separate. Words in a colour are in brackets
    behind the colour's name, as in `Alpha [green 60.50 1/2] [bold cyan — 0/2 running]`. A word whose colour changes
    inside it is given by its parts with `+` between them, as in `[green 101.25]+FPS`."""
    cells, now = [], ''
    for part in COLOUR.split(line):
        if COLOUR.fullmatch(part):
            # Rich ends a colour before it begins the next one.
            assert part == '\033[0m' or not now, line
            now = '' if part == '\033[0m' else COLOURS.get(part[2:-1], part[2:-1])
        else:
            cells += [(now, character) for character in part]
    words = []
    for space, word in itertools.groupby(cells, lambda cell: cell[1] == ' '):
        if not space:
            parts = [(colour, ''.join(character for _, character in part))
                     for colour, part in itertools.groupby(word, lambda cell: cell[0])]
            words.append(parts[0] if len(parts) == 1 else
                         (None, '+'.join(f'[{colour} {text}]' if colour else text for colour, text in parts)))
    return ' '.join(f'[{colour} {text}]' if colour else text
                    for colour, text in ((colour, ' '.join(text for _, text in group))
                                         for colour, group in itertools.groupby(words, lambda word: word[0])))


class BenchmarkTest(unittest.TestCase):
    def test_gpu_selection(self):
        with tempfile.TemporaryDirectory() as directory:
            pci = Path(directory)
            tegra = pci / "tegra"
            def device(index, vendor, cls):
                slot = pci / str(index)
                slot.mkdir()
                (slot / "class").write_text(cls)
                (slot / "vendor").write_text(vendor)
            device(0, "0x10de", "0x040300")
            with self.assertRaisesRegex(ValueError, "No NVIDIA or AMD"):
                bench.gpu_type(None, pci, tegra)
            device(1, "0x1002", "0x030000")
            self.assertEqual(bench.gpu_type(None, pci, tegra), "amd")
            device(2, "0x10de", "0x030200")
            self.assertEqual(bench.gpu_type(None, pci, tegra), "nvidia")
            self.assertEqual(bench.gpu_type("amd", pci, tegra), "amd")
            self.assertEqual(bench.gpu_type("nvidia", pci, tegra), "nvidia")
            with self.assertRaisesRegex(ValueError, "GPU_TYPE"):
                bench.gpu_type("cuda", pci, tegra)
            tegra.touch()
            self.assertEqual(bench.gpu_type(None, pci / "empty", tegra), "nvidia")

    def test_amd_cases(self):
        args = SimpleNamespace(gpu_type="amd", binary="/build/hstream-cli", game_id="game", seconds=60,
                               gpu_id=1, perf_interval=2, start_time="00:05")
        for case in bench.cases():
            argv = bench.command(args, case, None)
            self.assertIn("--benchmark-stitching", argv)
            # The runner ends the run by the wall clock; the video limit is out of reach.
            self.assertIn("--time-limit=86400", argv)
            self.assertIn("--options=runtime.amd.gpu_id=1", argv)
            self.assertIn("--start-time=00:05", argv)
            stitcher = ""
            if case.mode != "decode":
                self.assertIn("--options=stitching.blend_mode=" + case.mode, argv)
                self.assertIn("--options=stitching.use_cuda_pano_n=" + str(case.blend_n).lower(), argv)
                stitcher = f"HSTREAM_STITCHER class={case.stitcher} cameras=2\n"
            else:
                # The baseline runs no stitcher, so there is none to choose.
                self.assertFalse(any("use_cuda_pano_n" in option or "blend_mode" in option for option in argv))
            text = (f"HSTREAM_STITCH_BENCHMARK backend=amd source=va-stereo mode={case.mode} sink=discard\n{stitcher}"
                    "HSTREAM_STITCH_BENCHMARK_COMPLETE frames=30")
            bench.validate_log(text, case, "amd")
            with self.assertRaises(ValueError):
                bench.validate_log(text.replace("source=va-stereo", "source=wrong"), case, "amd")
            with self.assertRaises(ValueError):
                bench.validate_log(text.replace("frames=30", "frames=0"), case, "amd")
            if case.mode != "decode":
                # The same record of the stitcher as the NVIDIA runtime prints.
                other = bench.Case(case.mode, not case.blend_n)
                with self.assertRaisesRegex(ValueError, f"^Runtime built {other.stitcher} for 2 cameras, not "
                                                        f"{case.stitcher} for 2 cameras$"):
                    bench.validate_log(text.replace(case.stitcher + " ", other.stitcher + " "), case, "amd")
                with self.assertRaisesRegex(ValueError, "^Runtime built no stitcher, not "):
                    bench.validate_log(text.replace(stitcher, ""), case, "amd")
                bench.validate_graph(text.replace(stitcher, ""), case, "amd")

    def test_perf_columns_and_warmup(self):
        self.assertEqual(bench.parse_perf('**PERF:  17.50 (16.00) 17.25 (15.00) | Video 00:01'), [17.5, 17.25])
        self.assertEqual(bench.parse_perf('**PERF: Output FPS (Avg)'), [])
        self.assertEqual(bench.parse_perf('decoder 17.50 (16.00)'), [])
        def stamps(counted):
            return [sample['elapsed'] for sample in counted]

        # A sample reports the frames since the one before it, so the sample that ends the
        # warmup still reports warmup. Here the first frames are seen at 10 and the warmup is 5:
        # the sample at 15 covers 11 to 15, and the last one is cut short by the end of the run.
        samples = [{'elapsed': t, 'fps': [fps]}
                   for t, fps in ((0, 0), (10, 80), (11, 70), (15, 60), (16, 61), (17, 62), (18, 20))]
        self.assertEqual(stamps(bench.steady_samples(samples, 5)), [16, 17])
        self.assertEqual(bench.steady_samples(samples[:4], 5), [])
        # A run eight seconds long that is slow for its first quarter: none of the slow samples
        # is counted, and the sample that ends the run is, because the runner asked for the end.
        slow = [{'elapsed': t, 'fps': [10 if t <= 2 else 60]} for t in range(9)]
        self.assertEqual(stamps(bench.steady_samples(slow, 2, 8.1)), [3, 4, 5, 6, 7, 8])
        self.assertEqual(stamps(bench.steady_samples(slow, 2)), [3, 4, 5, 6, 7])
        # With a sample every five seconds, the one stamped at the end of a ten-second warmup
        # reports its second half.
        coarse = [{'elapsed': t, 'fps': [60]} for t in range(0, 45, 5)]
        self.assertEqual(stamps(bench.steady_samples(coarse, 10, 40.1)), [15, 20, 25, 30, 35, 40])
        # What arrives after the runner asked the runtime to finish is its shutdown.
        samples = [{'elapsed': t, 'fps': [fps]}
                   for t, fps in ((0, 0), (10, 80), (30, 70), (50, 60), (70, 61), (71, 9), (72, 9))]
        self.assertEqual(stamps(bench.steady_samples(samples, 20)), [50, 70, 71])
        self.assertEqual(stamps(bench.steady_samples(samples, 20, 70)), [50, 70])
        self.assertEqual(stamps(bench.steady_samples(samples, 20, 70.5)), [50, 70])
        self.assertEqual(bench.steady_samples(samples[:1], 0), [])
        # A run is over its length after its first sample with frames, and a tenth of a second,
        # so that the sample that ends it is read before the runtime is asked to finish.
        self.assertEqual(bench.run_end(8.25, 60), 68.35)
        self.assertEqual(stamps(bench.steady_samples(slow, 2, bench.run_end(0, 7))), [3, 4, 5, 6, 7])
        # The stamps are the runner's own: one a few hundredths early still ends the warmup,
        # one further off does not.
        self.assertEqual(bench.STAMP_SLACK_SECONDS, 0.1)
        jitter = [{'elapsed': t, 'fps': [60]} for t in (0, 14.95, 16, 17, 18)]
        self.assertEqual(stamps(bench.steady_samples(jitter, 15, 18.1)), [16, 17, 18])
        jitter[1]['elapsed'] = 14.85
        self.assertEqual(stamps(bench.steady_samples(jitter, 15, 18.1)), [17, 18])
        # Three counted samples are the least a run is measured on.
        three = [{'elapsed': t, 'fps': [60.0]} for t in (1, 2, 3)]
        self.assertEqual(bench.measured_rates(three, 1, 1), [60.0])
        with self.assertRaisesRegex(ValueError, 'Fewer than three steady FPS samples'):
            bench.measured_rates(three[:2], 1, 1)
        # A run's clock starts at the first sample in which every camera has frames.
        self.assertFalse(bench.first_frame({'fps': [60, 0]}))
        self.assertFalse(bench.first_frame({'fps': []}))
        self.assertTrue(bench.first_frame({'fps': [60, 59.5]}))

    def test_a_bad_exit_says_what_ended_the_runtime(self):
        log = ('starting\n**PERF: 60.00 (60.00)\nFAILED_PRECONDITION: Game is owned by pipeline 3820\n\n'
               '**PERF: 1.00 (1.00)\n')
        self.assertEqual(bench.exit_reason(9, log),
                         'Runtime exited with status 9: FAILED_PRECONDITION: Game is owned by pipeline 3820')
        # A launcher reports the signal that ended its child as 128 plus its number.
        self.assertEqual(bench.exit_reason(134, 'run.sh: line 1138: 1672624 Aborted (core dumped)\n'),
                         'Runtime exited with status 134 (SIGABRT): run.sh: line 1138: 1672624 Aborted (core dumped)')
        self.assertEqual(bench.exit_reason(-11, ''), 'Runtime was ended by signal 11 (SIGSEGV)')
        self.assertEqual(bench.exit_reason(255, '**PERF: 60.00 (60.00)\n'), 'Runtime exited with status 255')
        self.assertEqual(bench.exit_reason(1, 'x' * 400), 'Runtime exited with status 1: ' + 'x' * 300)

    def test_midrun_stalls_remain_in_measurement(self):
        samples = [{'elapsed': i, 'fps': [fps]} for i, fps in enumerate((0, 60, 60, 60, 0, 0, 20, 60, 60, 60))]
        measured = bench.steady_samples(samples, 0)
        self.assertEqual([sample['fps'][0] for sample in measured], [60, 60, 0, 0, 20, 60, 60])
        # Native rates after a zero span the stall. Neither excluding the zero
        # nor averaging it with the recovery rate reconstructs wall throughput.
        native = [{'elapsed': i, 'fps': [rate]} for i, rate in enumerate((60, 0, 30, 60))]
        with self.assertRaisesRegex(ValueError, 'Stalled FPS window'):
            bench.measured_rates(native, 1, 1)
        with self.assertRaisesRegex(ValueError, 'Sampling gap'):
            bench.measured_rates([{'elapsed': i, 'fps': [60]} for i in (1, 2, 6, 7)], 1, 1)

    def test_amd_throughput_uses_measured_pair_counts_and_wall_time(self):
        samples = [bench.perf_sample(f"**PERF: {fps:.3f} (50.000) | pairs={pairs} interval-ns={ns}", i, "amd")
                   for i, (fps, pairs, ns) in enumerate([(100, 100, 10**9), (10, 19, 1900000000), (100, 100, 10**9)])]
        self.assertAlmostEqual(bench.measured_rates(samples, 1, 1, "amd")[0], 219 / 3.9)
        samples[1]["interval_ns"] = 2100000000
        with self.assertRaisesRegex(ValueError, "Sampling gap"):
            bench.measured_rates(samples, 1, 1, "amd")

    def test_rotated_and_reflected_source_geometry(self):
        fmt = {'width': 3840, 'height': 2160, 'r_frame_rate': '30/1', 'side_data_list': [{'rotation': -90}]}
        self.assertEqual(bench.display_size(fmt), (2160, 3840))
        overlay = bench.decode_config(Path('/private/game'), [[Path('left.mp4')], [Path('right.mp4')]], [fmt, fmt])
        self.assertEqual(overlay['pipeline']['source0']['stitch-input-width'], 0)
        self.assertEqual(overlay['pipeline']['streammux']['height'], 3840)
        fmt['side_data_list'] = [{'displaymatrix': '\n00000000: 0 65536 0\n00000001: 65536 0 0\n00000002: 0 0 1073741824\n'}]
        self.assertEqual(bench.display_size(fmt), (2160, 3840))
        fmt['side_data_list'] = [{'rotation': 180}]
        self.assertEqual(bench.display_size(fmt), (3840, 2160))

    def test_jetson_discovery_fallback(self):
        discovery = '''
Missing plugins
 (metadata decoder)
  video #1: video/x-h265, width=(int)3840, height=(int)2160
    Tags:
      image orientation: rotate-90
    Width: 3840
    Height: 2160
    Frame rate: 60000/1001
  audio #2: audio/mpeg
    Width: 99
'''
        with mock.patch.object(bench, 'query', side_effect=[None, discovery]):
            info = bench.video_info(Path('/private/game/left.mp4'))
        self.assertEqual(info['metadata_probe'], 'gst-discoverer-1.0')
        self.assertEqual(info['r_frame_rate'], '60000/1001')
        self.assertEqual(bench.display_size(info), (2160, 3840))

    # Lines are wrapped at this width, whatever terminal the test itself runs in.
    @mock.patch.dict(os.environ, {'TERM': 'xterm', 'COLUMNS': '120', 'LINES': '40'}, clear=True)
    def test_terminal_grouping_and_plain_redirects(self):
        class Terminal(io.StringIO):
            def isatty(self):
                return True

        for stream, color in ((Terminal(), True), (io.StringIO(), False)):
            console = bench.Console(stream)
            console.case(bench.Case('decode'), 1, 3)
            console.case(bench.Case('alpha'), 1, 3)
            console.case(bench.Case('alpha', True), 1, 3)
            console.case(bench.Case('laplacian'), 1, 3)
            # The next round runs the cases in reverse, so it begins with the seam this one ended on.
            console.case(bench.Case('laplacian', True), 2, 3)
            lines = stream.getvalue().splitlines()
            self.assertEqual(any('\033[' in line for line in lines), color)
            # A round is headed under a blank line and a seam once in a round, and each run is announced under
            # its seam, a stitching run with its stitcher.
            self.assertEqual([COLOUR.sub('', line) for line in lines],
                             ['', 'Round 1 of 3', '  Source baseline', '    Measuring source/decode baseline...',
                              '  Alpha', '    Measuring 2-camera...', '    Measuring BlendN...',
                              '  Laplacian', '    Measuring 2-camera...',
                              '', 'Round 2 of 3', '  Laplacian', '    Measuring BlendN...'])
            # On a terminal a round's heading is bold cyan and a seam's is bold.
            self.assertEqual([shown(line) for line in lines if '\033[' in line],
                             ['[bold cyan Round 1 of 3]', '[bold Source baseline]', '[bold Alpha]', '[bold Laplacian]',
                              '[bold cyan Round 2 of 3]', '[bold Laplacian]'] if color else [])
        with mock.patch.dict(os.environ, {'NO_COLOR': '', 'TERM': 'xterm'}):
            self.assertFalse(bench.Console(Terminal()).color)

    def test_amd_stitching_build_prepares_va_runtime_or_honors_explicit_prefix(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            args = SimpleNamespace(build_root=root, bazel="bazelisk", gpu_type="amd")
            env = {"AMD_GSTREAMER_CACHE_ROOT": "relative-cache", "AMD_GSTREAMER_RECIPE_REVISION": "9",
                   "PATH": os.defpath, "ROCM_PATH": "/opt/rocm-versioned"}
            with mock.patch.dict(os.environ, env, clear=True), \
                 mock.patch.object(bench.shutil, "copy2"), mock.patch.object(bench, "run_build_command") as run:
                bench.build_runtime(args, prepare_stitching=True)
                self.assertEqual(run.call_args_list[0].args[0][-1], "private-amd-gstreamer")
                self.assertIn("--repo_env=ROCM_PATH=/opt/rocm-versioned", run.call_args.args[0])
                prefix = Path(os.environ["HSTREAM_AMD_VA_RUNTIME"])
                self.assertEqual(prefix.parent, bench.REPO / "relative-cache")
                self.assertRegex(prefix.name, r"^gstva-\d+\.\d+-r9$")
                self.assertIn("AMD_GSTREAMER_PREFIX=" + os.environ["HSTREAM_AMD_VA_RUNTIME"],
                              run.call_args_list[0].args[0])
                run.reset_mock()
                os.environ["HSTREAM_AMD_VA_RUNTIME"] = "/pinned"
                bench.build_runtime(args, prepare_stitching=True)
                run.assert_called_once()
                self.assertIn("--config=rocm", run.call_args.args[0])
                self.assertEqual(os.environ["HSTREAM_AMD_VA_RUNTIME"], "/pinned")

    def test_build_obeys_color_policy(self):
        for color in (False, True):
            with self.subTest(color=color), tempfile.TemporaryDirectory() as directory:
                args = SimpleNamespace(build_root=Path(directory), bazel='bazelisk', gpu_type='nvidia')
                process = SimpleNamespace(returncode=0, poll=lambda: 0)
                with mock.patch.object(bench.CONSOLE, 'color', color), \
                     mock.patch.object(bench.subprocess, 'Popen', return_value=process) as launch, \
                     mock.patch.object(bench, 'stop_group'), mock.patch.object(bench.shutil, 'copy2'):
                    bench.build_runtime(args)
                argv = launch.call_args.args[0]
                self.assertIn('--color=' + ('yes' if color else 'no'), argv)
                self.assertIn('--curses=' + ('yes' if color else 'no'), argv)

    def test_build_takes_its_job_count_from_the_environment(self):
        # The Makefile's benchmark targets export BAZEL_JOBS; without one, Bazel keeps its own default.
        for jobs, expected in (('2', ['--jobs=2']), ('auto', ['--jobs=auto']), ('', []), (None, [])):
            with self.subTest(jobs=jobs), tempfile.TemporaryDirectory() as directory:
                args = SimpleNamespace(build_root=Path(directory), bazel='bazelisk', gpu_type='nvidia')
                process = SimpleNamespace(returncode=0, poll=lambda: 0)
                with mock.patch.dict(os.environ), \
                     mock.patch.object(bench.subprocess, 'Popen', return_value=process) as launch, \
                     mock.patch.object(bench, 'stop_group'), mock.patch.object(bench.shutil, 'copy2'):
                    os.environ.pop('BAZEL_JOBS', None)
                    if jobs is not None:
                        os.environ['BAZEL_JOBS'] = jobs
                    bench.build_runtime(args)
                argv = launch.call_args.args[0]
                self.assertEqual([word for word in argv if word.startswith('--jobs')], expected)

    # The panel is drawn at this size, whatever terminal the test itself runs in.
    @mock.patch.dict(os.environ, {'TERM': 'xterm', 'COLUMNS': str(TERMINAL_COLUMNS), 'LINES': '40'}, clear=True)
    def test_live_progress_and_failure_restore_terminal(self):
        class Terminal(io.StringIO):
            def isatty(self):
                return True

        def run_row(console):
            """The panel's row for the run in hand, without colour: only the filled part of its bar is drawn."""
            recorder = bench.RichConsole(width=100, record=True, file=io.StringIO(), color_system=None)
            recorder.print(console.render())
            return next(row for row in recorder.export_text().splitlines() if row.startswith('│ Run'))

        # The suite's heading: a blank line, the suite's name, its GPU and the cameras' overlap, which this suite
        # was not given, what a run is, the stages the suite runs, and what the brackets in that line mean.
        heading = ['', '[bold cyan Stitching benchmark · example · rink]',
                   'GPU: unavailable. Calibrated overlap: unavailable.',
                   '2 repetitions · each run 62.25 s from its first frame, the first quarter (15.5625 s) warmup',
                   'Pipeline: [cyan DEC ×2 (NVDEC)] [dim ━▶] [bold magenta [STITCH (CUDA)]] [dim ━▶] discard '
                   '[dim · not run: DETECT, TRACK, CROP, ENC]',
                   '[stage] is the one being measured; a baseline runs without it.']

        def screen():
            """The terminal while the panel is up, in its parts. `above` is what is under the suite's heading and
            above the panel. Of the panel, `drawing` is the four rows of its drawing, with one dash for a box's
            rule, `status` the lines about the run in hand, `bars` each bar's name with the text behind the bar,
            and `table` what is under the bars: the source baseline's line and the table, with one dash for the
            table's rule. The heading, the panel's border and the line under the drawing are compared here."""
            lines = terminal_lines(stream.getvalue())
            self.assertEqual([shown(line) for line in lines[:6]], heading)
            # The panel's upper border has its title. Its lower border is the line the cursor is on: nothing is
            # under the panel.
            top = next(index for index, line in enumerate(lines) if 'Stitching Calibration' in line)
            self.assertRegex(shown(lines[top]),
                             r'^\[cyan ╭─+\] \[bold cyan Stitching Calibration\] \[cyan ─+╮\]$')
            self.assertRegex(shown(lines[-1]),
                             r'^\[cyan ╰─+ Ctrl\+C stops the active run and saves diagnostics ─+╯\]$')
            # Every line between the two is between the border's sides, which are no words of the line.
            side = '\033[36m│\033[0m'
            for line in lines[top + 1:-1]:
                self.assertTrue(line.startswith(side + ' ') and line.endswith(' ' + side), line)
            inside = [line[len(side):-len(side)] for line in lines[top + 1:-1]]
            words = [shown(line) for line in inside]
            # The drawing is four rows of boxes over the stages that are not run. The suite's bar is under the
            # lines about the run in hand, and a run in hand has a bar of its own under that. A bar is drawn
            # between its name and its text, which have no colour.
            self.assertEqual(words[4], '[dim not run: DETECT, TRACK, CROP, ENC]')
            marks = [index for index, line in enumerate(words) if line.startswith(('Suite ', 'Run '))]
            self.assertTrue(marks, words)
            first, last = marks[0], marks[-1]
            bars = [re.fullmatch(r' (Suite|Run) +(?:\033\[\d+m[━╸╺]+\033\[0m)+ ([^\033]*?) +', line)
                    for line in inside[first:last + 1]]
            self.assertTrue(all(bars), inside[first:last + 1])
            table = ['─' if line and not line.strip('─') else line for line in words[last + 1:]]
            return SimpleNamespace(above=[shown(line) for line in lines[6:top]],
                                   drawing=[re.sub(r'([─━])\1+', r'\1', line) for line in words[:4]],
                                   status=words[5:first], bars=[bar.groups() for bar in bars], table=table)

        def drawing(detail):
            """The four rows of the panel's drawing, with one dash for a box's rule: the decoders' box, an arrow,
            the stitcher's box, an arrow and where the pictures go. `detail` is what the stitcher's box says under
            its name. The box of a stitcher under test is bold magenta. The source baseline's, which is marked
            off, is dim, and so is the arrow behind it."""
            if detail == 'off':
                top, name, under, bottom = '[dim ╭─╮]', '[dim │ STITCH │ ━▶]', '[dim │ off │]', '[dim ╰─╯]'
            else:
                top, name, bottom = '[bold magenta ┏━┓]', '[bold magenta ┃ STITCH ┃] [bold ━▶]', '[bold magenta ┗━┛]'
                under = f'[bold magenta ┃] [bold default {detail}] [bold magenta ┃]'
            return [f'[cyan ╭─╮] {top}', f'[cyan │] [bold cyan DEC ×2] [cyan │] [bold ━▶] {name} discard',
                    f'[cyan │] [bold default NVDEC] [cyan │] {under}', f'[cyan ╰─╯] {bottom}']

        def in_hand(run, title, runs, suite, *cells, bar='starting', meters=None,
                    doing='[bold yellow Starting / loading calibration] [bold cyan · elapsed 0:00]'):
            """What the terminal shows while a run is in hand. The run is named twice: by the panel's status
            line, behind its round, and by the drawing, where the stitcher's box is marked off for the source
            baseline and names the seam and the stitcher of a stitching run. Under the status line's name is
            `doing`: what the run is doing, its rate once it has one, and the time since it started. Under that
            is `meters`, the line of the run's hardware counters, where the run has them. `bar` is the text behind
            the run's own bar, and `suite` the text behind the suite's: the valid runs so far and the time since
            the suite started. Above the panel are the lines of the `runs` runs that have finished, and `cells`
            are what `rows` takes."""
            now = screen()
            self.assertEqual(now.drawing, drawing('off' if title == 'Source baseline' else 'CUDA · ' + title))
            self.assertEqual(now.status, [f'[bold cyan Round {run} · {title}]', doing] + ([meters] if meters else []))
            self.assertEqual(now.bars, [('Suite', suite), ('Run', bar)])
            self.assertEqual((now.above, now.table), (finished[:runs], rows(*cells)))

        def at_rest(runs, suite, *cells, meters=None):
            """What the terminal shows between two runs: the panel says that it has no run in hand, over the last
            run's `meters` where it had them, the stitcher's box names no seam, and the suite's bar is the only
            one."""
            now = screen()
            self.assertEqual(now.drawing, drawing('CUDA'))
            self.assertEqual(now.status, ['[dim Preparing next run]'] + ([meters] if meters else []))
            self.assertEqual(now.bars, [('Suite', suite)])
            self.assertEqual((now.above, now.table), (finished[:runs], rows(*cells)))

        def rows(baseline, alpha, hard_seam='[dim — 0/2 — 0/2]'):
            """The screen's `table` while the Laplacian seam has not run: the baseline's line, and the table
            between the blank lines of its upper and lower edge, with a row for each seam in the order the first
            round runs them."""
            return ['Source baseline · ' + baseline, '', '[bold Seam 2-camera FPS Runs BlendN FPS Runs]', '─',
                    'Laplacian [dim — 0/2 — 0/2]', 'Alpha ' + alpha, 'Hard seam ' + hard_seam, '']

        # The heading names the host, and a name long enough would take two of the terminal's lines. The driver
        # reads the time here, so that every time on the screen is known; Rich keeps the clock it imported.
        clock = [1000.0]
        for patch in (mock.patch.object(bench.platform, 'node', return_value='rink'),
                      mock.patch.object(bench.time, 'monotonic', lambda: clock[0])):
            patch.start()
            self.addCleanup(patch.stop)
        stream = Terminal()
        # A run of 62.25 seconds, whose first quarter is its warmup. Most times below are between two whole
        # seconds, and for each thing the screen shows in whole seconds they tell how it gets there: a time since
        # a start is cut to its whole seconds, and the warmup's seconds left and the bar's seconds are rounded to
        # the nearest.
        args = SimpleNamespace(game_id='example', repetitions=2, seconds=62.25, warmup=15.5625)
        console = bench.Console(stream)
        queued = '[dim — 0/2 — 0/2]'
        # The line each finished run leaves above the panel, a stitching run's with its stitcher. Its time is
        # the one the run reports, which is a little less than the console's own time for the run.
        finished = ['[green ✓ Round 1 · Source baseline: 102.50 FPS · 0:08]',
                    '[green ✓ Round 1 · Alpha · 2-camera: 60.50 FPS · 1:39]',
                    '[green ✓ Round 1 · Alpha · BlendN: 57.25 FPS · 0:29]',
                    '[green ✓ Round 2 · Source baseline: 101.25 FPS · 0:04]',
                    '[green ✓ Round 2 · Alpha · 2-camera: 61.76 FPS · 0:39]',
                    '[bold red ✗ Round 2 · Alpha · BlendN: fixture failure · 0:02]',
                    '[bold red ✗ Round 2 · Hard seam · 2-camera: failed · 0:03]']
        # The suite's time starts when the suite does, not when its console is made.
        clock[0] += 100
        with self.assertRaisesRegex(ValueError, 'fixture failure'):
            with console.watch(args):
                # The source baseline runs no stitcher: its line is above the table, whose rows are the three
                # seams alone. A case that has not run is dim, and the panel has no run in hand.
                at_rest(0, '0/14 runs · 0:00', '[dim —] · [dim 0/2]', queued)
                # The run in hand is bold cyan, in its cell and on the status line, and its time starts with it,
                # seven and three quarter seconds into the suite. Starting it leaves no line above the panel:
                # none of the headings and "Measuring" lines that a redirected suite prints.
                clock[0] += 7.75
                console.case(bench.Case('decode'), 1, 2)
                baseline = ('[bold cyan —] · [bold cyan 0/2 running]', queued)
                in_hand('1/2', 'Source baseline', 0, '0/14 runs · 0:07', *baseline)
                # The source baseline reads two cameras, and its rate is the slower one's. While either of them has
                # no frames the run waits for them, and its bar has not started: the second camera in the run's
                # first sample,
                clock[0] += 1.25
                console.sample([104.5, 0], '**PERF: 104.50 (104.50) 0.00 (0.00)', 1.25)
                console.tick()
                in_hand('1/2', 'Source baseline', 0, '0/14 runs · 0:09', *baseline,
                        doing='[bold yellow Waiting for frames] [bold cyan · 0.00 FPS · elapsed 0:01]')
                # and the first camera in the next.
                clock[0] += 1.25
                console.sample([0, 3.5], '**PERF: 0.00 (0.00) 3.50 (3.50)', 2.5)
                console.tick()
                in_hand('1/2', 'Source baseline', 0, '0/14 runs · 0:10', *baseline,
                        doing='[bold yellow Waiting for frames] [bold cyan · 0.00 FPS · elapsed 0:02]')
                # The first sample in which both have frames starts the run's bar and its warmup, however few
                # they are: a hundredth of a frame a second is the least the screen can show.
                clock[0] += 2
                console.sample([12.5, 0.01], '**PERF: 12.50 (12.50) 0.01 (0.01)', 4.5)
                console.tick()
                in_hand('1/2', 'Source baseline', 0, '0/14 runs · 0:12', *baseline, bar='0/62.25 s',
                        doing='[bold yellow Warmup · 16s left] [bold cyan · 0.01 FPS · elapsed 0:04]')
                # A later sample in which a camera has none says so, and the bar goes on.
                clock[0] += 2.75
                console.sample([0, 98.5], '**PERF: 0.00 (0.00) 98.50 (98.50)', 7.25)
                console.tick()
                in_hand('1/2', 'Source baseline', 0, '0/14 runs · 0:15', *baseline, bar='3/62.25 s',
                        doing='[bold yellow No frames in latest sample] [bold cyan · 0.00 FPS · elapsed 0:07]')
                # With frames in both again the screen is back at the warmup, which went on meanwhile: three and
                # three quarter seconds after the first frame it has 11.8125 left.
                clock[0] += 1
                console.sample([103.5, 97.25], '**PERF: 103.50 (103.50) 97.25 (97.25)', 8.25)
                console.tick()
                in_hand('1/2', 'Source baseline', 0, '0/14 runs · 0:16', *baseline, bar='4/62.25 s',
                        doing='[bold yellow Warmup · 12s left] [bold cyan · 97.25 FPS · elapsed 0:08]')
                # A finished run's rate and count are green, and the panel has no run in hand again. The run
                # leaves its line above the panel.
                clock[0] += 1
                console.finish({'case': 'decode', 'mode': 'decode', 'blend_n': False,
                                'repetition': 1, 'wall_seconds': 8.75, 'fps': 102.5, 'valid': True})
                at_rest(1, '1/14 runs · 0:17', '[green 102.50] FPS · [green 1/2]', queued)
                # Each stitcher has its own cells in the seam's row, and the status line names the stitcher. The
                # run starts over: it has no rate, its bar has not started, and the time on its line is its own.
                clock[0] += 1.5
                console.case(bench.Case('alpha'), 1, 2)
                alpha = ('[green 102.50] FPS · [green 1/2]', '[bold cyan — 0/2 running] [dim — 0/2]')
                in_hand('1/2', 'Alpha · 2-camera', 1, '1/14 runs · 0:18', *alpha)
                # A tick draws the panel at most twice a second. A sixteenth short of half a second after the last
                # drawing it draws nothing: the sample that has come in is not on the screen.
                clock[0] += 0.4375
                console.sample([0], '**PERF: 0.00 (0.00)', 0.4375)
                console.tick()
                in_hand('1/2', 'Alpha · 2-camera', 1, '1/14 runs · 0:18', *alpha)
                # Half a second after that drawing it draws.
                clock[0] += 0.0625
                console.tick()
                in_hand('1/2', 'Alpha · 2-camera', 1, '1/14 runs · 0:19', *alpha,
                        doing='[bold yellow Waiting for frames] [bold cyan · 0.00 FPS · elapsed 0:00]')
                # Nine and three quarter seconds in the run has frames: its rate is on the status line, its bar
                # starts, and the warmup has its 15.5625 seconds left.
                clock[0] += 9.25
                console.sample([58.25], '**PERF: 58.25 (58.25)', 9.75)
                console.tick()
                in_hand('1/2', 'Alpha · 2-camera', 1, '1/14 runs · 0:28', *alpha, bar='0/62.25 s',
                        doing='[bold yellow Warmup · 16s left] [bold cyan · 58.25 FPS · elapsed 0:09]')
                # Six and a quarter seconds after the first frame the warmup has 9.3125 left.
                clock[0] += 6.25
                console.sample([59.75], '**PERF: 59.75 (59.00)', 16)
                console.tick()
                in_hand('1/2', 'Alpha · 2-camera', 1, '1/14 runs · 0:34', *alpha, bar='6/62.25 s',
                        doing='[bold yellow Warmup · 9s left] [bold cyan · 59.75 FPS · elapsed 0:16]')
                # An eighth of a second before its end the warmup has no whole second left, and the run is still
                # in it.
                clock[0] += 9.1875
                console.sample([60.75], '**PERF: 60.75 (59.50)', 25.1875)
                console.tick()
                in_hand('1/2', 'Alpha · 2-camera', 1, '1/14 runs · 0:43', *alpha, bar='15/62.25 s',
                        doing='[bold yellow Warmup · 0s left] [bold cyan · 60.75 FPS · elapsed 0:25]')
                # Half a second later the warmup is over, by three eighths of a second.
                clock[0] += 0.5
                console.sample([61.5], '**PERF: 61.50 (59.75)', 25.6875)
                console.tick()
                in_hand('1/2', 'Alpha · 2-camera', 1, '1/14 runs · 0:44', *alpha, bar='16/62.25 s',
                        doing='[bold yellow Measuring steady throughput] [bold cyan · 61.50 FPS · elapsed 0:25]')
                # Half the run's length after the first frame the bar is half full.
                clock[0] += 15.1875
                console.sample([61.25], '**PERF: 61.25 (60.25)', 40.875)
                console.tick()
                in_hand('1/2', 'Alpha · 2-camera', 1, '1/14 runs · 0:59', *alpha, bar='31/62.25 s',
                        doing='[bold yellow Measuring steady throughput] [bold cyan · 61.25 FPS · elapsed 0:40]')
                half = run_row(console)
                # Past its length, while the runtime finishes, the bar stays full.
                clock[0] += 59.875
                console.tick()
                in_hand('1/2', 'Alpha · 2-camera', 1, '1/14 runs · 1:59', *alpha, bar='62/62.25 s',
                        doing='[bold yellow Measuring steady throughput] [bold cyan · 61.25 FPS · elapsed 1:40]')
                full = run_row(console)
                self.assertIn('31/62.25 s', half)
                self.assertIn('62/62.25 s', full)
                self.assertGreater(full.count('━'), 20)
                self.assertTrue(abs(2 * half.count('━') - full.count('━')) <= 2, (half, full))
                console.finish({'case': 'alpha', 'mode': 'alpha', 'blend_n': False,
                                'repetition': 1, 'wall_seconds': 99.5, 'fps': 60.5, 'valid': True})
                at_rest(2, '2/14 runs · 1:59', '[green 102.50] FPS · [green 1/2]', '[green 60.50 1/2] [dim — 0/2]')
                clock[0] += 2.25
                console.case(bench.Case('alpha', True), 1, 2)
                # The next run's bar and time start over.
                self.assertIn('starting', run_row(console))
                blend_n = ('[green 102.50] FPS · [green 1/2]', '[green 60.50 1/2] [bold cyan — 0/2 running]')
                in_hand('1/2', 'Alpha · BlendN', 2, '2/14 runs · 2:01', *blend_n)
                # The meters of a run's hardware counters are a line under what the run is doing, dim in the
                # status's colour. They stay under the status when the run has finished, until the next run starts.
                console.telemetry = SimpleNamespace(meters=lambda: 'GPU   52% ▄▅▅  SM   28% ▂▂▃')
                clock[0] += 0.5
                console.tick()
                in_hand('1/2', 'Alpha · BlendN', 2, '2/14 runs · 2:02', *blend_n,
                        meters='[bold dim cyan GPU 52% ▄▅▅ SM 28% ▂▂▃]')
                # This run's first frame comes three and a half seconds in.
                clock[0] += 3
                console.sample([56.5], '**PERF: 56.50 (56.50)', 3.5)
                console.tick()
                in_hand('1/2', 'Alpha · BlendN', 2, '2/14 runs · 2:05', *blend_n, bar='0/62.25 s',
                        doing='[bold yellow Warmup · 16s left] [bold cyan · 56.50 FPS · elapsed 0:03]',
                        meters='[bold dim cyan GPU 52% ▄▅▅ SM 28% ▂▂▃]')
                # A sample exactly the warmup's length after it has nothing of the warmup left: the run is
                # measuring. Its rate is rounded to two decimals.
                clock[0] += 15.5625
                console.sample([56.756], '**PERF: 56.76 (56.63)', 19.0625)
                console.tick()
                in_hand('1/2', 'Alpha · BlendN', 2, '2/14 runs · 2:20', *blend_n, bar='16/62.25 s',
                        doing='[bold yellow Measuring steady throughput] [bold cyan · 56.76 FPS · elapsed 0:19]',
                        meters='[bold dim cyan GPU 52% ▄▅▅ SM 28% ▂▂▃]')
                clock[0] += 11.4375
                console.finish({'case': 'alpha-blend-n', 'mode': 'alpha', 'blend_n': True,
                                'repetition': 1, 'wall_seconds': 29.75, 'fps': 57.25, 'valid': True})
                at_rest(3, '3/14 runs · 2:32', '[green 102.50] FPS · [green 1/2]', '[green 60.50 1/2 57.25 1/2]',
                        meters='[dim GPU 52% ▄▅▅ SM 28% ▂▂▃]')
                # The second round. A case keeps its rate while it runs again; its second run replaces the rate
                # and is counted with the first: a slower run for the baseline, a faster one for Alpha, whose
                # rate of 61.756 is rounded to two decimals in its cell and on its line. The rows stay in the
                # first round's order.
                console.case(bench.Case('decode'), 2, 2)
                in_hand('2/2', 'Source baseline', 3, '3/14 runs · 2:32',
                        '[bold cyan 102.50] FPS · [bold cyan 1/2 running]', '[green 60.50 1/2 57.25 1/2]')
                clock[0] += 5.5
                console.finish({'case': 'decode', 'mode': 'decode', 'blend_n': False,
                                'repetition': 2, 'wall_seconds': 4.75, 'fps': 101.25, 'valid': True})
                at_rest(4, '4/14 runs · 2:37', '[green 101.25] FPS · [green 2/2]', '[green 60.50 1/2 57.25 1/2]')
                console.case(bench.Case('alpha'), 2, 2)
                in_hand('2/2', 'Alpha · 2-camera', 4, '4/14 runs · 2:37', '[green 101.25] FPS · [green 2/2]',
                        '[bold cyan 60.50 1/2 running] [green 57.25 1/2]')
                clock[0] += 40.25
                console.finish({'case': 'alpha', 'mode': 'alpha', 'blend_n': False,
                                'repetition': 2, 'wall_seconds': 39.5, 'fps': 61.756, 'valid': True})
                at_rest(5, '5/14 runs · 3:17', '[green 101.25] FPS · [green 2/2]', '[green 61.76 2/2 57.25 1/2]')
                # A failed run marks its cell bold red and is not counted, by its cell or by the suite's bar: the
                # cell keeps the rate it had.
                console.case(bench.Case('alpha', True), 2, 2)
                in_hand('2/2', 'Alpha · BlendN', 5, '5/14 runs · 3:17', '[green 101.25] FPS · [green 2/2]',
                        '[green 61.76 2/2] [bold cyan 57.25 1/2 running]')
                clock[0] += 3.5
                console.finish({'case': 'alpha-blend-n', 'mode': 'alpha', 'blend_n': True,
                                'repetition': 2, 'wall_seconds': 2.75, 'valid': False, 'error': 'fixture failure'})
                at_rest(6, '5/14 runs · 3:21', '[green 101.25] FPS · [green 2/2]',
                        '[green 61.76 2/2] [bold red 57.25 1/2 failed]')
                # A suite stops at its first failed run. The console is given one more here, of a case that
                # never finished and of a run that names no error: its cell has no rate, and its line says that it
                # failed.
                console.case(bench.Case('gpu-hard-seam'), 2, 2)
                in_hand('2/2', 'Hard seam · 2-camera', 6, '5/14 runs · 3:21', '[green 101.25] FPS · [green 2/2]',
                        '[green 61.76 2/2] [bold red 57.25 1/2 failed]', '[bold cyan — 0/2 running] [dim — 0/2]')
                clock[0] += 4.25
                console.finish({'case': 'gpu-hard-seam', 'mode': 'gpu-hard-seam', 'blend_n': False,
                                'repetition': 2, 'wall_seconds': 3.5, 'valid': False})
                at_rest(7, '5/14 runs · 3:25', '[green 101.25] FPS · [green 2/2]',
                        '[green 61.76 2/2] [bold red 57.25 1/2 failed]', '[bold red — 0/2 failed] [dim — 0/2]')
                clock[0] += 3.25
                raise ValueError('fixture failure')
        # When the suite ends, also by raising, the panel is gone. Under the heading the terminal has the runs'
        # lines and, after a blank line, the count of the valid ones with the suite's time, and nothing else: the
        # cursor is on the line under the count.
        lines = [shown(line) for line in terminal_lines(stream.getvalue())]
        self.assertEqual(lines, heading + finished + ['', 'Completed 5/14 runs in 3:28', ''])
        text = stream.getvalue()
        for label in ('Run', 'starting', 'Warmup · 16s left', '0/62.25 s', 'Measuring steady throughput',
                      '31/62.25 s', '62/62.25 s', '60.50', 'failed', '1/14',
                      '2 repetitions · each run 62.25 s from its first frame, the first quarter (15.5625 s) warmup'):
            self.assertIn(label, text)
        self.assertNotIn('91/62.25 s', text)
        # The panel draws the stages each run uses: the stitcher is the one under test.
        for label in ('DEC ×2', 'NVDEC', 'CUDA · Alpha · 2-camera', 'CUDA · Alpha · BlendN', 'discard',
                      'not run: DETECT, TRACK, CROP, ENC'):
            self.assertIn(label, text)
        self.assertIsNone(console.live)
        self.assertIn('\033[?25h', text)  # Cursor restored even when the suite raises.

    @mock.patch.dict(os.environ, {'TERM': 'xterm', 'COLUMNS': str(TERMINAL_COLUMNS), 'LINES': '40'}, clear=True)
    def test_a_run_of_whole_seconds_has_no_fraction_behind_its_bar(self):
        class Terminal(io.StringIO):
            def isatty(self):
                return True

        stream = Terminal()
        console = bench.Console(stream)
        # `--seconds=8` gives the run's length as a float, and its quarter is one too.
        args = SimpleNamespace(game_id='example', repetitions=1, seconds=8.0, warmup=2.0)
        clock = [1000.0]
        with mock.patch.object(bench.platform, 'node', return_value='rink'), \
             mock.patch.object(bench.time, 'monotonic', lambda: clock[0]), console.watch(args):
            console.case(bench.Case('alpha'), 1, 1)
            clock[0] += 1.5
            console.sample([60.5], '**PERF: 60.50 (60.50)', 1.5)
            clock[0] += 0.75
            console.tick()
            lines = [COLOUR.sub('', line) for line in terminal_lines(stream.getvalue())]
        # Three quarters of a second after the run's first frame the text behind its bar is `1/8 s`, and the
        # heading gives a run the same eight seconds.
        self.assertEqual(lines[3], '1 repetition · each run 8 s from its first frame, the first quarter (2 s) warmup')
        self.assertEqual([line.split()[-3:] for line in lines if line.split()[1:2] == ['Run']],
                         [['1/8', 's', '│']])

    @mock.patch.dict(os.environ, {'TERM': 'xterm', 'COLUMNS': '100', 'LINES': '40'}, clear=True)
    def test_panel_marks_the_stage_off_in_the_baseline_and_fits_a_short_terminal(self):
        class Terminal(io.StringIO):
            def isatty(self):
                return True

        def rows(console):
            recorder = bench.RichConsole(width=100, record=True, file=io.StringIO(), color_system=None)
            recorder.print(console.render())
            return recorder.export_text().splitlines()

        console = bench.Console(Terminal())
        args = SimpleNamespace(game_id='example', repetitions=1, seconds=60, warmup=15)
        with console.watch(args):
            # The source baseline runs without the stitcher: its box stays, marked off.
            console.case(bench.Case('decode'), 1, 1)
            tall = rows(console)
            self.assertRegex(tall[2], r'│ DEC ×2 │ ━▶ │ STITCH │ ━▶ discard')
            self.assertRegex(tall[3], r'│ NVDEC  │    │  off   │')
            # The boxes need a row to spare under the panel. Without it the pipeline is one line.
            # The drawing is the panel's first six rows; a row below them shows a clock.
            console.console.height = len(tall) + 1
            spare = rows(console)
            self.assertEqual((len(spare), spare[:6]), (len(tall), tall[:6]))
            console.console.height = len(tall)
            short = rows(console)
            self.assertEqual(len(short), len(tall) - 4)
            self.assertIn('DEC ×2 (NVDEC) ━▶ discard · off: STITCH · not run: DETECT, TRACK, CROP, ENC', short[1])
            self.assertNotIn('│ STITCH │', '\n'.join(short))
            console.console.height = 40
            console.case(bench.Case('alpha', True), 1, 1)
            self.assertIn('CUDA · Alpha · BlendN', '\n'.join(rows(console)))

    @mock.patch.dict(os.environ, {'TERM': 'xterm', 'COLUMNS': '100', 'LINES': '40'}, clear=True)
    def test_panel_boxes_need_the_width_inside_the_border_and_the_streams_own_arrows(self):
        class Terminal(io.StringIO):
            def isatty(self):
                return True

        class Latin(Terminal):
            encoding = 'latin-1'

        def drawn(console, width):
            console.console.width = width
            recorder = bench.RichConsole(width=width, record=True, file=io.StringIO(), color_system=None)
            recorder.print(console.render())
            return recorder.export_text()

        args = SimpleNamespace(game_id='example', repetitions=1, seconds=60, warmup=15)
        console = bench.Console(Terminal())
        with console.watch(args):
            console.case(bench.Case('alpha'), 1, 1)
            # The boxes of this run are 52 columns wide with their sink, and the panel's border
            # and padding take four more. One column short of that the pipeline is one line.
            fits = drawn(console, 56)
            self.assertIn('┃ CUDA · Alpha · 2-camera ┃', fits)
            self.assertEqual(max(len(row) for row in fits.splitlines()), 56)
            narrow = drawn(console, 55)
            self.assertNotIn('┃', narrow)
            self.assertIn('DEC ×2 (NVDEC) ━▶ [STITCH (CUDA · Alpha', narrow)
        # A stream that cannot show the arrow gets ASCII ones in both forms. Its boxes are two
        # columns narrower, a comma for each middle dot with its spaces, and fit two columns sooner.
        console = bench.Console(Latin())
        with console.watch(args):
            console.case(bench.Case('alpha'), 1, 1)
            boxes = drawn(console, 54)
            self.assertIn('┃ CUDA, Alpha, 2-camera ┃', boxes)
            self.assertRegex(boxes, r'DEC x2 . -> . +STITCH +. -> discard')
            self.assertEqual(max(len(row) for row in boxes.splitlines()), 54)
            line = drawn(console, 53)
            self.assertNotIn('┃', line)
            self.assertIn('DEC x2 (NVDEC) -> [STITCH (CUDA, Alpha', line)
            # And where the terminal is too short for the boxes, however wide it is.
            console.console.height = len(drawn(console, 100).splitlines())
            short = drawn(console, 100)
            self.assertNotIn('┃', short)
            self.assertIn('DEC x2 (NVDEC) -> [STITCH (CUDA, Alpha, 2-camera)] -> discard', short)
            for text in (boxes, line, short):
                self.assertNotIn('━▶', text)
                self.assertNotIn('×', text)

    def test_amd_suites_draw_amd_stages(self):
        class Terminal(io.StringIO):
            def isatty(self):
                return True

        stream = Terminal()
        with mock.patch.dict(os.environ, {'TERM': 'xterm', 'COLUMNS': '100', 'LINES': '40'}, clear=True):
            console = bench.Console(stream)
            with console.watch(SimpleNamespace(game_id='example', repetitions=1, seconds=60, warmup=15,
                                               gpu_type='amd')):
                console.case(bench.Case('alpha'), 1, 1)
        text = re.sub(r'\033\[[0-9;?]*[A-Za-z]', '', stream.getvalue())
        # The header names what runs each stage on this backend, and so does the panel.
        self.assertIn('Pipeline: DEC ×2 (VA-API) ━▶ [STITCH (HIP)] ━▶ discard · not run: DETECT, TRACK, CROP, ENC', text)
        for label in ('VA-API', 'HIP · Alpha · 2-camera'):
            self.assertIn(label, text.partition('Pipeline: ')[2].partition('\n')[2])
        self.assertNotIn('NVDEC', text)
        with tempfile.TemporaryDirectory() as directory:
            args = SimpleNamespace(game_id='example', output=Path(directory), seconds=60, warmup=15)
            bench.write_report(args, [], {'gpu_type': 'amd', 'source_formats': []})
            report = (Path(directory) / 'REPORT.md').read_text()
        self.assertIn('Pipeline: `DEC ×2 (VA-API) ━▶ [STITCH (HIP)] ━▶ discard · not run: DETECT, TRACK, CROP, ENC`',
                      report)
        self.assertNotIn('NVDEC', report)
        self.assertIn('All cases use the same camera alignment, geometry and start.', report)

    def test_a_stream_without_the_arrow_gets_an_ascii_pipeline(self):
        raw = io.BytesIO()
        legacy = io.TextIOWrapper(raw, encoding='latin-1')
        with mock.patch.dict(os.environ, {'TERM': 'xterm'}, clear=True):
            console = bench.Console(legacy)
            with console.watch(SimpleNamespace(game_id='example', repetitions=1, seconds=60, warmup=15)):
                pass
        legacy.flush()
        self.assertIn(b'Pipeline: DEC x2 (NVDEC) -> [STITCH (CUDA)] -> discard, not run: DETECT, TRACK, CROP, ENC',
                      raw.getvalue())

    def test_a_suite_under_nohup_outlives_a_hangup(self):
        def signalled(number):
            os.kill(os.getpid(), number)
            return bench.CANCEL_SIGNAL

        before = signal.signal(signal.SIGHUP, signal.SIG_IGN)
        try:
            # nohup hands the suite an ignored hangup: closing its terminal is then not a cancellation.
            with bench.cancellation_handlers():
                self.assertIs(signal.getsignal(signal.SIGHUP), signal.SIG_IGN)
                self.assertIsNone(signalled(signal.SIGHUP))
                self.assertEqual(signalled(signal.SIGTERM), signal.SIGTERM)
            self.assertIs(signal.getsignal(signal.SIGHUP), signal.SIG_IGN)
            # Without nohup a hangup cancels, as an interrupt does.
            signal.signal(signal.SIGHUP, signal.SIG_DFL)
            with bench.cancellation_handlers():
                self.assertEqual(signalled(signal.SIGHUP), signal.SIGHUP)
            self.assertIs(signal.getsignal(signal.SIGHUP), signal.SIG_DFL)
            # Only the hangup is left as it was found: an interrupt the caller ignores, as a
            # background job of a script has it, still cancels the suite, and is ignored again after it.
            interrupt = signal.signal(signal.SIGINT, signal.SIG_IGN)
            try:
                with bench.cancellation_handlers():
                    self.assertEqual(signalled(signal.SIGINT), signal.SIGINT)
                self.assertIs(signal.getsignal(signal.SIGINT), signal.SIG_IGN)
            finally:
                signal.signal(signal.SIGINT, interrupt)
        finally:
            signal.signal(signal.SIGHUP, before)
            bench.CANCEL_SIGNAL = None

    def test_redirected_suite_and_summary_never_animate(self):
        args = SimpleNamespace(game_id='example', repetitions=1, seconds=60, warmup=5)
        stream = io.StringIO()
        with mock.patch.dict(os.environ, {'TERM': 'xterm', 'FORCE_COLOR': '1', 'CLICOLOR_FORCE': '1'}):
            console = bench.Console(stream)
            with console.watch(args):
                console.case(bench.Case('alpha'), 1, 1)
                console.tick(force=True)
            rates = {'decode': {'fps': 100, 'hardware': {'gpu_percent': 12.34}},
                     'alpha': {'fps': 60, 'bottleneck': 'GPU limited',
                               'hardware': {'gpu_percent': 49.26, 'sm_occupancy_percent': 27.64},
                               'gpu_busy_range': [45.14, 96.66]},
                     'alpha-blend-n': {'fps': 57, 'bottleneck': 'N limited', 'hardware': {'sm_occupancy_percent': 30}},
                     'gpu-hard-seam': {'fps': 75, 'bottleneck': 'GPU limited',
                                       'hardware': {'gpu_percent': 40, 'decoder_percent': 99}},
                     'gpu-hard-seam-blend-n': {'fps': 78, 'bottleneck': 'N limited'},
                     # A seam with one stitcher measured has nothing to compare.
                     'laplacian-blend-n': {'fps': 50, 'bottleneck': 'N limited'}}
            console.summary(rates, Path('/tmp/report.md'))
        text = stream.getvalue()
        self.assertNotIn('\033', text)
        # For each seam: each stitcher's rate, and the N-camera stitcher against the two-camera one.
        cells = [[cell.strip() for cell in row.strip('│').split('│')] for row in text.splitlines()
                 if row.startswith('│')]
        self.assertEqual(cells, [['Seam', '2-camera', 'BlendN', 'BlendN vs 2-camera'],
                                 ['Laplacian', '—', '50.00', '—'],
                                 ['Alpha', '60.00', '57.00', '-5.0%'],
                                 ['Hard seam', '75.00', '78.00', '+4.0%']])
        # How busy each stitching case kept the GPU, beside the evidence: the figure that tells two
        # cases at one rate apart, and its range over the case's runs. SM occupancy joins it where
        # it was sampled, and a case with no GPU counter has dashes.
        evidence = [row.split() for row in text.partition('GPU load and bottleneck evidence')[2].splitlines()
                    if 'limited' in row]
        self.assertEqual(evidence, [['Laplacian', 'BlendN', '—', '—', 'N', 'limited'],
                                    ['Alpha', '2-camera', '49.3%', '·', 'SM', '27.6%', '45.1–96.7', 'GPU', 'limited'],
                                    ['Alpha', 'BlendN', '—', '—', 'N', 'limited'],
                                    ['Hard', 'seam', '2-camera', '40.0%', '—', 'GPU', 'limited'],
                                    ['Hard', 'seam', 'BlendN', '—', '—', 'N', 'limited']])
        self.assertEqual(text.partition('GPU load and bottleneck evidence')[2].split()[:7],
                         ['Seam', 'Stitcher', 'GPU', 'busy', 'Run', 'range', 'Evidence'])
        self.assertIn('Source/decode baseline: 100.00 FPS per camera · GPU busy 12.3%\n', text)
        # The seams' table comes first, then the baseline's line, the evidence and the report's path.
        parts = ('Stitching results · mean FPS', 'Source/decode baseline:', 'GPU load and bottleneck evidence',
                 'Report: /tmp/report.md')
        self.assertEqual(sorted(parts, key=text.index), list(parts))
        self.assertEqual(bench.gpu_load(None), '—')
        self.assertEqual(bench.gpu_load({'fps': 1}), '—')
        self.assertEqual(bench.gpu_load({'hardware': {'gpu_percent': 0}}), '0.0%')
        self.assertEqual(bench.gpu_load({'hardware': {'gpu_percent': 95.04, 'sm_occupancy_percent': 0}}),
                         '95.0% · SM 0.0%')
        self.assertEqual(bench.gpu_load_range(None), '—')
        self.assertEqual(bench.gpu_load_range({'hardware': {'gpu_percent': 50}}), '—')
        self.assertEqual(bench.gpu_load_range({'gpu_busy_range': [0, 0]}), '0.0–0.0')
        for label in ('GPU limited', 'Completed 0/7',
                      'Pipeline: DEC ×2 (NVDEC) ━▶ [STITCH (CUDA)] ━▶ discard · not run: DETECT, TRACK, CROP, ENC',
                      '[stage] is the one being measured; a baseline runs without it.'):
            self.assertIn(label, text)

    @mock.patch.dict(os.environ, {'TERM': 'xterm', 'COLUMNS': str(TERMINAL_COLUMNS), 'LINES': '40'}, clear=True)
    def test_summary_on_a_terminal_colours_the_comparison_and_lists_every_stitching_case(self):
        class Terminal(io.StringIO):
            def isatty(self):
                return True

        stream = Terminal()
        # A rate is rounded to two decimals: the baseline's and the hard seam's N-camera rate are 100.00 and
        # 150.00 below.
        rates = {'decode': {'fps': 99.996, 'hardware': {'gpu_percent': 12.34}},
                 'laplacian': {'fps': 80, 'bottleneck': 'GPU limited', 'hardware': {'gpu_percent': 91.52}},
                 'laplacian-blend-n': {'fps': 80, 'bottleneck': 'N limited', 'hardware': {'gpu_percent': 92.48}},
                 'alpha': {'fps': 200, 'bottleneck': 'Decode limited', 'hardware': {'gpu_percent': 49.26},
                           'gpu_busy_range': [45.14, 96.66]},
                 'alpha-blend-n': {'fps': 199.99, 'bottleneck': 'Decode limited', 'hardware': {'gpu_percent': 50.54}},
                 'gpu-hard-seam': {'fps': 100, 'bottleneck': 'GPU limited', 'hardware': {'gpu_percent': 40}},
                 'gpu-hard-seam-blend-n': {'fps': 149.996, 'bottleneck': 'N limited', 'hardware': {'gpu_percent': 41}}}
        bench.Console(stream).summary(rates, Path('/tmp/report.md'))
        # The terminal's lines, with one dash for a table's rule.
        lines = [re.sub(r'─+', '─', shown(line)) for line in terminal_lines(stream.getvalue())]
        self.assertEqual(lines, [
            '[italic Stitching results · mean FPS]',
            '╭─┬─┬─┬─╮',
            '│ [bold cyan Seam] │ [bold cyan 2-camera] │ [bold cyan BlendN] │ [bold cyan BlendN vs 2-camera] │',
            '├─┼─┼─┼─┤',
            # The N-camera stitcher against the two-camera one, in percent: green where it is as fast or
            # faster, at the same rate too, and yellow where it is slower, however little: by a hundredth of
            # a frame a second here, the least the rates' two decimals show, which is no tenth of a percent.
            '│ Laplacian │ 80.00 │ 80.00 │ [green +0.0%] │',
            '│ Alpha │ 200.00 │ 199.99 │ [yellow -0.0%] │',
            '│ Hard seam │ 100.00 │ 150.00 │ [green +50.0%] │',
            '╰─┴─┴─┴─╯',
            '[bold green Source/decode baseline: 100.00 FPS per camera · GPU busy 12.3%]',
            '[italic GPU load and bottleneck evidence]',
            '',
            '[bold cyan Seam Stitcher GPU busy Run range Evidence]',
            '─',
            # Every stitching case that was measured, in the order the suite runs them.
            'Laplacian 2-camera 91.5% — [yellow GPU limited]',
            'Laplacian BlendN 92.5% — [yellow N limited]',
            'Alpha 2-camera 49.3% 45.1–96.7 [yellow Decode limited]',
            'Alpha BlendN 50.5% — [yellow Decode limited]',
            'Hard seam 2-camera 40.0% — [yellow GPU limited]',
            'Hard seam BlendN 41.0% — [yellow N limited]',
            '',
            '[bold cyan Report: /tmp/report.md]',
            ''])

    def test_unknown_counters_are_not_decoder_proof(self):
        self.assertIn('not established', bench.bottleneck(99, 100, {}))
        self.assertIn('hardware decode', bench.bottleneck(99, 100, {'decoder_percent': 99}))
        self.assertIn('GPU stitching', bench.bottleneck(60, 100, {'gpu_percent': 99}))
        self.assertIn('needs profiling', bench.bottleneck(60, 100, {'gpu_percent': 25}))

    def test_report_tells_cases_at_one_rate_apart_by_gpu_load(self):
        def run(case, hardware, repetition=1, fps=None):
            fps = fps or (100 if case.mode == 'decode' else 92.12 if case.blend_n else 97)
            return {'case': case.name, 'valid': True, 'fps': fps, 'hardware': hardware, 'repetition': repetition}

        two, n = bench.Case('laplacian'), bench.Case('laplacian', True)
        # The source baseline's four runs are about a rate of 100 and a GPU busy of 13.1%. Neither mean is the
        # median or the first or last run, and the lowest and the highest run are the second and the third.
        runs = [run(bench.Case('decode'), {'gpu_percent': 13.2, 'decoder_percent': 99}, fps=101),
                run(bench.Case('decode'), {'gpu_percent': 12.5, 'decoder_percent': 99}, 2, fps=97),
                run(bench.Case('decode'), {'gpu_percent': 14.0, 'decoder_percent': 99}, 3, fps=104),
                run(bench.Case('decode'), {'gpu_percent': 12.7, 'decoder_percent': 99}, 4, fps=98),
                run(two, {'gpu_percent': 49.2, 'sm_occupancy_percent': 27.5, 'decoder_percent': 99}),
                run(two, {'gpu_percent': 49.4, 'sm_occupancy_percent': 27.7, 'decoder_percent': 99}, 2),
                run(n, {'gpu_percent': 55}),
                run(n, {'gpu_percent': 57}, 2),
                # Another seam, at other rates: its two-camera stitcher has four runs of that kind too.
                run(bench.Case('alpha'), {'gpu_percent': 30.2}, fps=81),
                run(bench.Case('alpha'), {'gpu_percent': 29.5}, 2, fps=77),
                run(bench.Case('alpha'), {'gpu_percent': 31.0}, 3, fps=84),
                run(bench.Case('alpha'), {'gpu_percent': 29.7}, 4, fps=78),
                run(bench.Case('alpha', True), {'gpu_percent': 31}, fps=84)]
        with tempfile.TemporaryDirectory() as directory:
            args = SimpleNamespace(game_id='example', output=Path(directory), seconds=60, warmup=15)
            summary = bench.write_report(args, runs, {'gpu_type': 'nvidia', 'source_formats': [{'r_frame_rate': '60/1'}] * 2})
            report = (Path(directory) / 'REPORT.md').read_text()
            written = json.loads((Path(directory) / 'summary.json').read_text())['summary']
            # A case none of whose runs read a GPU counter has no range.
            uncounted = bench.write_report(args, [run(two, {'decoder_percent': 99})],
                                           {'gpu_type': 'nvidia', 'source_formats': []})[two.name]
        rows = [[cell.strip() for cell in line.strip('|').split('|')] for line in report.splitlines()
                if line.startswith('| laplacian')]
        # What the GPU did during a case is beside its rate: the mean of the case's runs, with SM
        # occupancy where it was sampled, and the lowest and highest of its runs. The N-camera
        # stitcher's rate is given against the two-camera one's.
        self.assertEqual(rows, [
            ['laplacian', '2-camera', '97.00', '97.00–97.00', '97.0%', '—', '49.3% · SM 27.6%', '49.2–49.4',
             'Near hardware decode ceiling'],
            ['laplacian', 'BlendN', '92.12', '92.12–92.12', '92.1%', '-5.0%', '56.0%', '55.0–57.0',
             'Below source baseline; CPU, I/O or synchronization needs profiling']])
        # Each seam's N-camera stitcher is compared with the two-camera one of that seam. A rate and a GPU
        # busy figure are the mean of the case's runs, and their ranges the lowest and the highest run.
        alpha = [[cell.strip() for cell in line.strip('|').split('|')] for line in report.splitlines()
                 if line.startswith('| alpha')]
        self.assertEqual([row[:4] + row[5:8] for row in alpha],
                         [['alpha', '2-camera', '80.00', '77.00–84.00', '—', '30.1%', '29.5–31.0'],
                          ['alpha', 'BlendN', '84.00', '84.00–84.00', '+5.0%', '31.0%', '31.0–31.0']])
        self.assertEqual((summary[two.name]['gpu_busy_range'], summary[n.name]['gpu_busy_range']),
                         ([49.2, 49.4], [55, 57]))
        # summary.json has those ranges, and the source baseline's two, which REPORT.md leaves out.
        self.assertEqual([written[case.name].get('gpu_busy_range') for case in (bench.Case('decode'), two, n)],
                         [[12.5, 14.0], [49.2, 49.4], [55, 57]])
        self.assertEqual((written['decode']['fps'], written['decode']['min_fps'], written['decode']['max_fps']),
                         (100, 97, 104))
        # Each case's figures are over its own runs.
        self.assertEqual([written[case.name]['runs'] for case in (bench.Case('decode'), two, n)], [4, 2, 2])
        # It has bottleneck evidence for the stitching cases and none for the baseline.
        self.assertEqual(['bottleneck' in written[case.name] for case in (bench.Case('decode'), two, n)],
                         [False, True, True])
        self.assertNotIn('gpu_busy_range', uncounted)
        self.assertEqual((bench.gpu_load(uncounted), bench.gpu_load_range(uncounted)), ('—', '—'))
        # The baseline's line gives the two means alone.
        self.assertIn('\nSource/decode baseline: **100.00 FPS per camera** (slower camera, never the sum). '
                      'GPU busy: 13.1%.\n', report)

    def test_calibrated_overlap_uses_mapping_coverage(self):
        try:
            from PIL import Image
        except ImportError:
            self.skipTest('Pillow unavailable')
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            for camera, x in enumerate((0, 2)):
                image = Image.new('RGBA', (4, 2), (0, 0, 0, 255))
                image.save(root / f'mapping_{camera:04d}.tif', tiffinfo={
                    282: 150.0, 283: 150.0, 286: x / 150.0, 287: 0.0})
            self.assertAlmostEqual(bench.calibrated_overlap(root), 100 / 3)
        self.assertEqual(bench.format_overlap(None), 'unavailable')
        self.assertEqual(bench.meter('GPU', [{'gpu_percent': 50}], 'gpu_percent'), 'GPU   50% ▅')
        with mock.patch.object(bench, 'tiff_placement', side_effect=OverflowError):
            self.assertIsNone(bench.calibrated_overlap(root))

    def test_a_time_is_cut_to_whole_seconds_and_has_hours_once_it_is_an_hour(self):
        self.assertEqual([bench.duration(seconds) for seconds in (0, 59.9, 60, 3599.5, 3725.9, 36000)],
                         ['0:00', '0:59', '1:00', '59:59', '1:02:05', '10:00:00'])

    def test_console_identifies_gpu_and_overlap(self):
        stream = io.StringIO()
        args = SimpleNamespace(game_id='example', repetitions=1, seconds=60, warmup=5,
                               gpu_name='NVIDIA Test GPU', overlap=23.5)
        console = bench.Console(stream)
        with console.watch(args):
            pass
        self.assertIn('GPU: NVIDIA Test GPU. Calibrated overlap: 23.5% mapping-extent overlap.', stream.getvalue())

    def test_tiff_placement_reads_bigtiff_headers(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'mapping.tif'
            entries = []
            data_offset = 16 + 8 + 6 * 20 + 8
            def entry(tag, kind, value):
                entries.append(struct.pack('<HHQ8s', tag, kind, 1, value))
            entry(256, 4, struct.pack('<I', 4) + b'\0' * 4)
            entry(257, 4, struct.pack('<I', 2) + b'\0' * 4)
            for index, tag in enumerate((282, 283, 286, 287)):
                entry(tag, 5, struct.pack('<Q', data_offset + index * 8))
            path.write_bytes(b'II' + struct.pack('<HHHQ', 43, 8, 0, 16) + struct.pack('<Q', 6) +
                             b''.join(entries) + b'\0' * 8 +
                             struct.pack('<II', 150, 1) * 2 + struct.pack('<II', 2, 150) + struct.pack('<II', 0, 1))
            self.assertEqual(bench.tiff_placement(path), (2, 0, 4, 2))

    def test_matrix_and_decode_overlay_preserve_chapters(self):
        # The source baseline, then every seam on both stitchers, the two stitchers of a seam
        # one after the other.
        self.assertEqual(bench.cases()[0], bench.Case('decode'))
        self.assertEqual([(c.mode, c.blend_n) for c in bench.cases()[1:]],
                         [(mode, n) for mode in bench.MODES for n in (False, True)])
        self.assertEqual(len(bench.cases()), 7)
        self.assertEqual(len({case.name for case in bench.cases()}), 7)
        # A case of the two-camera stitcher keeps the name it had before there was a choice.
        self.assertEqual([case.name for case in bench.cases()[:3]], ['decode', 'laplacian', 'laplacian-blend-n'])
        self.assertEqual([(case.stitcher, case.title) for case in bench.cases()[:3]],
                         [(None, 'Source baseline'), ('CudaStitchPano', 'Laplacian · 2-camera'),
                          ('CudaStitchPanoN', 'Laplacian · BlendN')])
        # A camera count hm-cupano has no stitcher of its own for is measured on the N-camera one alone.
        with mock.patch.object(bench, 'CAMERAS', 4):
            self.assertEqual([(c.mode, c.blend_n) for c in bench.cases()[1:]], [(mode, True) for mode in bench.MODES])
        formats = [{'width': 7680, 'height': 4320, 'r_frame_rate': '60000/1001'}] * 2
        overlay = bench.decode_config(Path('/private/game'), [[Path('a.mp4'), Path('b.mp4')], [Path('c.mp4')]], formats)
        self.assertFalse(overlay['stitching']['enabled'])
        self.assertEqual(overlay['pipeline']['source0']['uri-list'], ['file:///private/game/a.mp4', 'file:///private/game/b.mp4'])
        self.assertEqual(overlay['pipeline']['source0']['camera-fps-d'], 1001)
        # Stitch-input dimensions force RGBA conversion in the native
        # configurator even with stitching disabled, lowering the baseline.
        self.assertEqual(overlay['pipeline']['source0']['stitch-input-width'], 0)
        self.assertEqual(overlay['pipeline']['source1']['stitch-input-height'], 0)

    def test_snapshot_preserves_state_and_links_recordings(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            source = root / 'source'
            state = source / '_hockeymon'
            state.mkdir(parents=True)
            for name in ('left.mp4', 'right.mp4'):
                (source / name).write_bytes(b'recording')
            config = {'game': {'videos': {'left': ['left.mp4'], 'right': ['right.mp4']}}}
            (state / 'config.yaml').write_text(yaml.safe_dump(config))
            for name in ('seam_file.png', 'stitching_canvas_provenance', 'mapping_0000_x.tif',
                         'mapping_0000_y.tif', 'mapping_0001_x.tif', 'mapping_0001_y.tif'):
                (state / name).write_bytes(b'calibration')
                os.utime(state / name, ns=(123456789000, 123456789000))
            (state / 'game-operation.yaml').write_text('owner: somebody')
            target = root / 'private/game'
            _, original = bench.snapshot_game(source, target)
            self.assertTrue((target / 'left.mp4').is_symlink())
            self.assertFalse((target / '_hockeymon/game-operation.yaml').exists())
            self.assertEqual((target / '_hockeymon/seam_file.png').stat().st_mtime_ns, 123456789000)
            (target / '_hockeymon/config.yaml').write_text('private change')
            self.assertEqual(bench.fingerprints(state, bench.STATE_PATTERNS), original)
            config['game']['videos']['left'] = ['../escape.mp4']
            with self.assertRaisesRegex(ValueError, 'Invalid chapter'):
                bench.source_playlists(source, config)

    def test_graph_rejects_analytics_and_incomplete_runs(self):
        text = ('HSTREAM_PIPELINE_MODE mode=stitching-calibration-only\nEnabled bins: \n'
                '  hmstitcher\n  source0\n  source1\n  sink0\nApp run successful\n')
        bench.validate_graph(text, bench.Case('laplacian'))
        with self.assertRaisesRegex(ValueError, 'Unexpected stages'):
            bench.validate_graph(text.replace('  sink0', '  tracker\n  sink0'), bench.Case('laplacian'))
        with self.assertRaisesRegex(ValueError, 'successful completion'):
            bench.validate_graph(text.replace('App run successful', 'Failed'), bench.Case('laplacian'))
        # A case is checked for its graph before its stitcher.
        with self.assertRaisesRegex(ValueError, 'Unexpected stages'):
            bench.validate_log(text.replace('  sink0', '  tracker\n  sink0'), bench.Case('laplacian'))

    def test_a_run_counts_only_with_the_stitcher_it_was_asked_for(self):
        graph = ('HSTREAM_PIPELINE_MODE mode=stitching-calibration-only\nEnabled bins: \n'
                 '  hmstitcher\n  source0\n  source1\n  sink0\n')
        two = 'HSTREAM_STITCHER class=CudaStitchPano cameras=2\n'
        n = 'HSTREAM_STITCHER class=CudaStitchPanoN cameras=2\n'
        done = 'App run successful\n'
        dedicated, blend_n = bench.Case('alpha'), bench.Case('alpha', True)
        bench.validate_log(graph + two + done, dedicated)
        bench.validate_log(graph + n + done, blend_n)
        # A graph built twice in one run says it twice.
        bench.validate_log(graph + n + graph + n + done, blend_n)
        for text, case, message in (
                (graph + n + done, dedicated, 'Runtime built CudaStitchPanoN for 2 cameras, not CudaStitchPano for 2 cameras'),
                (graph + two + done, blend_n, 'Runtime built CudaStitchPano for 2 cameras, not CudaStitchPanoN for 2 cameras'),
                (graph + done, dedicated, 'Runtime built no stitcher, not CudaStitchPano for 2 cameras'),
                (graph + done, blend_n, 'Runtime built no stitcher, not CudaStitchPanoN for 2 cameras'),
                # Both in one run: one of them was not the case's.
                (graph + two + n + done, blend_n, 'Runtime built CudaStitchPano for 2 cameras, CudaStitchPanoN for 2 '
                                                  'cameras, not CudaStitchPanoN for 2 cameras'),
                (graph + two.replace('cameras=2', 'cameras=3') + done, dedicated,
                 'Runtime built CudaStitchPano for 3 cameras, not CudaStitchPano for 2 cameras'),
                # The record is a line of its own, as the runtime's console frames it.
                (graph + 'nvinfer: ' + two + done, dedicated, 'Runtime built no stitcher, not CudaStitchPano'),
                # And the whole of it: a runtime from before minimize blend was removed says more.
                (graph + two.replace('cameras=2', 'cameras=2 minimize=0') + done, dedicated, 'Runtime built no stitcher'),
                (graph + two.replace(' cameras=2', '') + done, dedicated, 'Runtime built no stitcher')):
            with self.subTest(message=message), self.assertRaisesRegex(ValueError, f'^{message}'):
                bench.validate_log(text, case)
        # The source baseline runs no stitcher.
        baseline = graph.replace('  hmstitcher\n', '') + done
        bench.validate_log(baseline, bench.Case('decode'))
        with self.assertRaisesRegex(ValueError, '^Runtime built CudaStitchPano for 2 cameras, not no stitcher$'):
            bench.validate_log(baseline + two, bench.Case('decode'))
        # The graph alone is what a caller checks that leaves the stitcher to the game's configuration.
        for record in ('', two, n):
            bench.validate_graph(graph + record + done, dedicated)

    # A stand-in that tells the test its pid: the name appears only once the number is in it.
    PID = "Path('fixture.tmp').write_text(str(os.getpid())); os.replace('fixture.tmp', 'fixture.pid')"

    def run_fixture(self, root, body, timeout=5):
        runner = root / 'run.sh'
        runner.write_text('#!/usr/bin/env python3\n' + textwrap.dedent(body))
        runner.chmod(0o755)
        game = root / 'game'
        (game / '_hockeymon').mkdir(parents=True)
        args = SimpleNamespace(output=root, runner=runner, gpu_type='nvidia', game_id='game', game=game, seconds=2,
                               gpu_id=0, start_time=None, repetitions=1, timeout=timeout, warmup=0, perf_interval=1)
        return args

    def test_runner_records_valid_measurement(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            args = self.run_fixture(root, '''
                import os, time
                assert os.environ['GST_DEBUG_NO_COLOR'] == '1'
                # It runs beside the game and leaves its claim on it, although it ends well.
                open('game/_hockeymon/game-operation.yaml', 'w').write('kind: pipeline')
                print('HSTREAM_PIPELINE_MODE mode=stitching-calibration-only', flush=True)
                print('Enabled bins: \\n  hmstitcher\\n  source0\\n  source1\\n  sink0', flush=True)
                print('HSTREAM_STITCHER class=CudaStitchPano cameras=2', flush=True)
                for fps in (60, 61, 62, 63, 1):
                    print(f'**PERF: {fps}.00 (60.00)', flush=True)
                    time.sleep(0.03)
                print('App run successful', flush=True)
            ''')
            with mock.patch.object(bench.shutil, 'which', return_value=None):
                result = bench.run_case(args, bench.Case('alpha'), 1, os.environ, root / 'decode.yaml', {})
            self.assertTrue(result['valid'])
            # The claim is dropped after every run, not only after one that died.
            self.assertFalse((root / 'game/_hockeymon/game-operation.yaml').exists())
            # The first sample only says that frames have started, and the last is cut short.
            self.assertEqual(result['fps'], 62)
            self.assertEqual(result['hardware'], {})
            saved = json.loads((root / 'alpha-r1/result.json').read_text())
            # The result says which stitcher the run was, and the launch asked for it.
            self.assertEqual((saved['blend_n'], saved['stitcher']), (False, 'CudaStitchPano'))
            self.assertIn('--options=stitching.use_cuda_pano_n=false', saved['command'])
            self.assertNotIn('--options=stitching.use_cuda_pano_n=true', saved['command'])
            # The same runtime does not count as a run of the other stitcher.
            with mock.patch.object(bench.shutil, 'which', return_value=None):
                with self.assertRaisesRegex(ValueError, '^Runtime built CudaStitchPano for 2 cameras, not '
                                                        'CudaStitchPanoN for 2 cameras$'):
                    bench.run_case(args, bench.Case('alpha', True), 1, os.environ, root / 'decode.yaml', {})
            refused = json.loads((root / 'alpha-blend-n-r1/result.json').read_text())
            self.assertEqual((refused['valid'], refused['blend_n'], refused['stitcher']),
                             (False, True, 'CudaStitchPanoN'))
            self.assertIn('--options=stitching.use_cuda_pano_n=true', refused['command'])
            self.assertNotIn('fps', refused)

    STITCHER = "print('HSTREAM_STITCHER class=CudaStitchPano cameras=2', flush=True)"
    GRAPH = ("print('HSTREAM_PIPELINE_MODE mode=stitching-calibration-only', flush=True); "
             "print('Enabled bins: \\n  hmstitcher\\n  source0\\n  source1\\n  sink0', flush=True); " + STITCHER)

    def test_a_run_ends_by_the_wall_clock_and_counts_nothing_after_it(self):
        for backend in ('nvidia', 'amd'):
            with self.subTest(backend=backend), tempfile.TemporaryDirectory() as directory:
                root = Path(directory)
                tail = " | pairs=6 interval-ns=100000000" if backend == 'amd' else ''
                start = ("print('HSTREAM_STITCH_BENCHMARK backend=amd source=va-stereo mode=alpha "
                         "sink=discard', flush=True); " + self.STITCHER if backend == 'amd' else self.GRAPH)
                done = 'HSTREAM_STITCH_BENCHMARK_COMPLETE frames=30' if backend == 'amd' else 'App run successful'
                # The NVIDIA runtime is a child of its launcher, run.sh, which does not act on the
                # interrupt itself: the request has to reach the whole session, not its leader.
                launcher = '''
                    import os, signal, sys
                    if os.fork():
                        signal.signal(signal.SIGINT, signal.SIG_IGN)
                        sys.exit(os.waitstatus_to_exitcode(os.wait()[1]))
                ''' if backend == 'nvidia' else ''
                # Loads for half a second, starts slowly, then produces frames until it is
                # interrupted, as a runtime does with a recording far longer than the run.
                args = self.run_fixture(root, textwrap.dedent(launcher) + textwrap.dedent(f'''
                    import signal, time
                    asked = []
                    signal.signal(signal.SIGINT, lambda *_: asked.append(1))
                    {start}
                    print('**PERF: 0.00 (0.00){tail}', flush=True)
                    time.sleep(0.5)
                    for _ in range(3):
                        print('**PERF: 10.00 (10.00){tail}', flush=True)
                        time.sleep(0.1)
                    while not asked:
                        print('**PERF: 60.00 (60.00){tail}', flush=True)
                        time.sleep(0.1)
                    # What it reports while it drains is not part of the measurement.
                    print('**PERF: 999.00 (60.00){tail}', flush=True)
                    print('**PERF: 999.00 (60.00){tail}', flush=True)
                    print('{done}', flush=True)
                '''), timeout=30)
                args.gpu_type, args.binary, args.seconds = backend, args.runner, 1.8
                args.warmup = bench.WARMUP_FRACTION * args.seconds  # 0.45 s, as main() sets it.
                with mock.patch.object(bench.shutil, 'which', return_value=None):
                    result = bench.run_case(args, bench.Case('alpha'), 1, os.environ, root / 'decode.yaml', {})
                self.assertTrue(result['valid'], result)
                # Neither the slow start, which is warmup, nor the shutdown is in the rate.
                self.assertEqual(result['fps'], 60)
                self.assertEqual(result['returncode'], 0)
                # The minute counts from the first frame, not from the launch.
                ran = result['finish_requested'] - result['first_frame']
                self.assertGreaterEqual(result['first_frame'], 0.5)
                self.assertTrue(1.8 <= ran < 6, ran)  # Generous above: the host may be busy.
                window = [sample['elapsed'] for sample in result['steady_samples']]
                # The interval the first counted sample reports began after the warmup, within the
                # stamps' slack, and it is the first one that did.
                stamps = [sample['elapsed'] for sample in result['samples']]
                first = stamps.index(window[0])
                warm = result['first_frame'] + args.warmup - bench.STAMP_SLACK_SECONDS
                self.assertGreaterEqual(stamps[first - 1], warm)
                self.assertLess(stamps[first - 2], warm)
                self.assertGreater(stamps[first - 2], result['first_frame'])
                # The run's end decides what is counted, not the moment the request went out: the
                # stand-in's samples come fast enough for one to be read between the two.
                end = bench.run_end(result['first_frame'], args.seconds)
                self.assertEqual(result['run_end'], end)
                self.assertLessEqual(window[-1], end)
                self.assertGreaterEqual(result['finish_requested'], end)
                self.assertLess(result['wall_seconds'], 20)
                self.assertIn('--time-limit=86400', result['command'])

    def test_hardware_counters_are_those_from_the_end_of_the_warmup_to_the_last_counted_sample(self):
        made = []

        class Counters(bench.Telemetry):
            """Stands in for the GPU's counters: a reading every few milliseconds, each under a name of its own."""

            def __init__(self, *arguments):
                super().__init__(*arguments)
                self.done = threading.Event()
                made.append(self)
                self.created = time.monotonic()  # The launch's clock starts right after this.

            def start(self):
                self.kind = 'test'
                self.thread = threading.Thread(target=self.read, daemon=True)
                self.thread.start()

            def read(self):
                while not self.done.wait(0.01):
                    with self.lock:
                        self.samples.append({'timestamp': time.monotonic(), f'reading{len(self.samples)}': 1.0})

            def close(self):
                self.done.set()
                self.thread.join()
                super().close()

        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            # A rate sample every 0.4 s, so that the warmup ends well inside an interval.
            args = self.run_fixture(root, f'''
                import signal, time
                asked = []
                signal.signal(signal.SIGINT, lambda *_: asked.append(1))
                {self.GRAPH}
                while not asked:
                    print('**PERF: 60.00 (60.00)', flush=True)
                    time.sleep(0.4)
                print('App run successful', flush=True)
            ''', timeout=30)
            args.seconds = 2.4
            args.warmup = bench.WARMUP_FRACTION * args.seconds  # 0.6 s, as main() sets it.
            with mock.patch.object(bench, 'Telemetry', Counters), \
                 mock.patch.object(bench.shutil, 'which', return_value=None):
                result = bench.run_case(args, bench.Case('alpha'), 1, os.environ, root / 'decode.yaml', {})
            self.assertTrue(result['valid'], result)
            taken = {name: reading['timestamp'] - made[0].created
                     for reading in made[0].samples for name in reading if name != 'timestamp'}
            self.assertEqual(set(result['hardware'].values()), {1.0})
            averaged = sorted(taken[name] for name in result['hardware'])
            warm = result['first_frame'] + args.warmup
            first, last = (result['steady_samples'][index]['elapsed'] for index in (0, -1))
            # The first counted sample is stamped at the end of the interval it reports, and that
            # interval began once the warmup was over.
            self.assertGreater(first, warm + 0.2)
            # Readings from the warmup and from the shutdown are left out ...
            self.assertLess(min(taken.values()), warm - 0.2)
            self.assertGreater(max(taken.values()), last + 0.005)
            self.assertGreaterEqual(averaged[0], warm - 0.005)
            self.assertLessEqual(averaged[-1], last + 0.005)
            # ... and the ones in between are all there, the first counted interval's among them.
            self.assertLess(averaged[0], first - 0.1)
            self.assertGreater(averaged[-1], last - 0.1)
            self.assertEqual(averaged, sorted(moment for moment in taken.values() if averaged[0] <= moment <= averaged[-1]))

    def test_a_runtime_that_does_not_finish_when_asked_is_stopped(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            args = self.run_fixture(root, f'''
                import os, signal, time
                from pathlib import Path
                signal.signal(signal.SIGINT, signal.SIG_IGN)
                {self.PID}
                {self.GRAPH}
                while True:
                    print('**PERF: 60.00 (60.00)', flush=True)
                    time.sleep(0.1)
            ''', timeout=30)
            args.seconds, args.warmup = 0.5, 0
            self.assertEqual(bench.FINISH_SECONDS, 30)
            with mock.patch.object(bench.shutil, 'which', return_value=None), \
                 mock.patch.object(bench, 'FINISH_SECONDS', 3), \
                 mock.patch.object(bench, 'stop_group', wraps=bench.stop_group) as stop:
                with self.assertRaisesRegex(ValueError, 'did not finish within 3 seconds of being asked to'):
                    bench.run_case(args, bench.Case('alpha'), 1, os.environ, root / 'decode.yaml', {})
            # It has had its time: it is killed without a second wait.
            self.assertEqual(stop.call_args.args[1:], (0,))
            with self.assertRaises(ProcessLookupError):
                os.kill(int((root / 'fixture.pid').read_text()), 0)
            result = json.loads((root / 'alpha-r1/result.json').read_text())
            self.assertFalse(result['valid'])
            # The bound counts from the request, and the run is over when it has passed: neither a
            # second wait of the same length, nor a bound counted twice, nor one a second longer.
            after = result['wall_seconds'] - result['finish_requested']
            self.assertTrue(3 <= after < 3.75, after)

    def test_a_run_that_dies_releases_the_private_copy_and_says_why(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            claim = root / 'game/_hockeymon/game-operation.yaml'
            # A runtime claims the game it runs. One that is killed cannot release it.
            args = self.run_fixture(root, f'''
                import os, signal
                from pathlib import Path
                Path({str(claim)!r}).write_text('kind: pipeline')
                print('**PERF: 60.00 (60.00)', flush=True)
                print('decoder library aborted', flush=True)
                os.kill(os.getpid(), signal.SIGKILL)
            ''')
            with mock.patch.object(bench.shutil, 'which', return_value=None):
                with self.assertRaisesRegex(ValueError, r'^Runtime was ended by signal 9 \(SIGKILL\): '
                                                        'decoder library aborted$'):
                    bench.run_case(args, bench.Case('alpha'), 1, os.environ, root / 'decode.yaml', {})
            self.assertFalse(claim.exists())  # The next run is not refused as "owned by pipeline ...".
            self.assertTrue(claim.parent.is_dir())
            # A run that ends well has released the game itself; there is nothing to drop then.
            (root / 'run.sh').write_text('#!/usr/bin/env python3\nprint("**PERF: 60.00 (60.00)")\n')
            with mock.patch.object(bench.shutil, 'which', return_value=None):
                with self.assertRaisesRegex(ValueError, 'Stitching Calibration mode'):
                    bench.run_case(args, bench.Case('alpha'), 2, os.environ, root / 'decode.yaml', {})

    def test_launches_get_the_private_games_and_never_the_callers_build(self):
        caller = {'HSTREAM_CLI_BIN': '/other/hstream-cli', 'GST_PLUGIN_PATH': '/other', 'GST_PLUGIN_PATH_1_0': '/other',
                  'LD_LIBRARY_PATH': '/other', 'HM_GAME_DIR': '/home/me/Videos', 'HM_CONFIG_ROOT': '/elsewhere',
                  'KEEP': 'yes'}
        with mock.patch.dict(os.environ, caller, clear=True):
            env = bench.run_environment(Path('/out/games'), Path('/build/configs'))
            self.assertEqual(os.environ, caller)
        # Managed: the runs read the account's preferences and never create them.
        self.assertEqual(env, {'HM_GAME_DIR': '/out/games', 'HM_CONFIG_ROOT': '/build/configs',
                               'HSTREAM_JOB_MANAGED_RUNTIME': '1', 'KEEP': 'yes'})

    def suite(self, root):
        """A fake build and a calibrated game for whole-suite runs."""
        build = root / 'build'
        for tool in (build / 'run.sh', build / 'bazel-bin/src/apps/hstream-cli/hstream-cli',
                     build / 'bazel-bin/src/apps/hstream-cli/hstream-cli-one'):
            tool.parent.mkdir(parents=True, exist_ok=True)
            tool.write_text(SUITE_RUNTIME)
            tool.chmod(0o755)
        (build / 'configs').mkdir()
        for name in ('baseline.yaml', 'ds_hockey_app_config.yaml'):
            (build / 'configs' / name).write_text('{}\n')
        game = root / 'videos/game'
        state = game / '_hockeymon'
        state.mkdir(parents=True)
        for name in ('left.mp4', 'right.mp4'):
            (game / name).write_bytes(b'recording')
        (state / 'config.yaml').write_text(yaml.safe_dump(
            {'game': {'videos': {'left': ['left.mp4'], 'right': ['right.mp4']}}}))
        for name in ('seam_file.png', 'stitching_canvas_provenance', 'mapping_0000_x.tif', 'mapping_0000_y.tif',
                     'mapping_0001_x.tif', 'mapping_0001_y.tif'):
            (state / name).write_bytes(b'calibration')
        environment = {'GPU_TYPE': 'nvidia', 'FIXTURE_LOG': str(root / 'launches.log'),
                       'FIXTURE_GAMES': str(root / 'output/games'), 'HOME': str(root / 'home'),
                       'PATH': os.environ['PATH'], 'TERM': 'dumb'}
        argv = ['--game-id=game', f'--games-root={root / "videos"}', f'--runner={build / "run.sh"}',
                f'--output={root / "output"}']
        return environment, argv

    def run_suite(self, environment, argv, warmup=0):
        # The stand-in's recording ends within a fifth of a second. With the first quarter of
        # a run as warmup nothing of it would be counted, so these suites run without one.
        stream = io.StringIO()
        with mock.patch.dict(os.environ, environment, clear=True), \
             mock.patch.object(bench, 'WARMUP_FRACTION', warmup), \
             mock.patch.object(bench, 'CONSOLE', bench.Console(stream)), \
             mock.patch.object(bench.shutil, 'which', return_value=None), \
             mock.patch.object(bench, 'gpu_name', return_value='NVIDIA Test GPU'), \
             mock.patch.object(bench, 'calibrated_overlap', return_value=23.5), \
             mock.patch.object(bench, 'video_info', return_value={'width': 3840, 'height': 2160,
                                                                  'r_frame_rate': '60/1'}):
            try:
                bench.main(argv)
            except ValueError as error:
                return error, stream.getvalue()
        return None, stream.getvalue()

    def test_stitching_only_uses_one_pair_and_times_the_shared_graph(self):
        for backend in ("nvidia", "amd"):
            with self.subTest(backend=backend), tempfile.TemporaryDirectory() as directory:
                root = Path(directory)
                environment, argv = self.suite(root)
                environment["GPU_TYPE"] = backend
                error, text = self.run_suite(environment, argv + [
                    "--stitching-only", "--seconds=0.3", "--repetitions=1", "--start-time=00:04:30"])
                self.assertIsNone(error, text)
                output = root / "output"
                summary = json.loads((output / "summary.json").read_text())
                self.assertEqual(list(summary["summary"]), [case.name for case in bench.cases()[1:]])
                self.assertTrue(all("bottleneck" not in row for row in summary["summary"].values()))
                self.assertFalse((output / "decode.yaml").exists())
                self.assertEqual(len(summary["runs"]), 6)
                for run in summary["runs"]:
                    self.assertTrue(run["valid"] and run["finish_requested"] > 0)
                    self.assertIn("--benchmark-stitching-only", run["command"])
                    self.assertIn("--start-time=00:04:30", run["command"])
                    self.assertIn("--enable-sinks=FAKE", run["command"])
                    self.assertGreater(run["fps_per_pair"], 0)
                self.assertIn("Completed 6/6 runs", text)
                for display in (text, (output / "REPORT.md").read_text()):
                    self.assertIn("REPEAT (one GPU pair)", display)
                    self.assertNotIn("Source/decode baseline", display)
                    self.assertNotIn("% of source baseline", display)

    def test_stitching_only_rejects_early_eos(self):
        for teardown in ("exit", "linger"):
            with self.subTest(teardown=teardown), tempfile.TemporaryDirectory() as directory:
                environment, argv = self.suite(Path(directory))
                environment["FIXTURE_EARLY_EOS"] = teardown
                error, _ = self.run_suite(environment, argv + ["--stitching-only", "--seconds=2", "--repetitions=1"])
                self.assertIn("stopped before the timed run finished", str(error))

    def test_stitching_only_requires_one_repeated_pair_and_the_requested_seam(self):
        log = ("HSTREAM_PIPELINE_MODE mode=stitching-calibration-only\nEnabled bins: \n"
               "  hmstitcher\n  source0\n  source1\n  sink0\nHSTREAM_STITCHER class=CudaStitchPano cameras=2\n"
               "hmstitcher: blend mode alpha\nApp run successful\n")
        record = "HSTREAM_BATCH_REPEAT inputs=1 sources=2 outputs=42\n"
        case = bench.Case("alpha")
        bench.validate_log(log + record, case, stitching_only=True)
        for bad in ("", record * 2, record.replace("inputs=1", "inputs=2"), record.replace("42", "1"),
                    record.replace("sources=2", "sources=1")):
            with self.assertRaisesRegex(ValueError, "one camera pair"):
                bench.validate_log(log + bad, case, stitching_only=True)
        with self.assertRaisesRegex(ValueError, "requested seam"):
            bench.validate_log(log + record, bench.Case("laplacian"), stitching_only=True)
        with self.assertRaisesRegex(ValueError, "Unexpected repeated input"):
            bench.validate_log(log + record, case)

    def test_whole_suite_measures_every_case_on_the_private_copy(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            environment, argv = self.suite(root)
            error, text = self.run_suite(environment, argv + ['--seconds=2', '--repetitions=1'])
            self.assertIsNone(error, text)
            output = root / 'output'
            summary = json.loads((output / 'summary.json').read_text())
            self.assertEqual(sorted(summary['summary']), sorted(case.name for case in bench.cases()))
            self.assertTrue(all(run['valid'] for run in summary['runs']))
            # The source baseline reports a rate per camera; a stitched case reports one.
            self.assertEqual(summary['summary']['decode']['fps'], 102)
            self.assertEqual((summary['summary']['alpha']['fps'], summary['summary']['alpha-blend-n']['fps']), (62, 62))
            self.assertEqual(json.loads((output / 'metadata.json').read_text())['status'], 'complete')
            launches = (root / 'launches.log').read_text().splitlines()
            self.assertEqual(len(launches), 7)
            self.assertEqual(sum('--stitcher-blend-mode=gpu-hard-seam' in line for line in launches), 2)
            # The source baseline, then each seam on the two-camera stitcher and on the N-camera
            # one, in that order.
            def asked(line):
                return tuple(next((option[len(prefix):] for option in line.split() if option.startswith(prefix)), None)
                             for prefix in ('--stitcher-blend-mode=', '--options=stitching.use_cuda_pano_n='))
            self.assertEqual([asked(line) for line in launches],
                             [(None, None)] + [(mode, n) for mode in bench.MODES for n in ('false', 'true')])
            self.assertEqual([(run['case'], run['stitcher']) for run in summary['runs']],
                             [(case.name, case.stitcher) for case in bench.cases()])
            self.assertTrue((output / 'games/game/left.mp4').is_symlink())
            self.assertIn('Completed 7/7 runs', text)
            for line in ('    Measuring source/decode baseline...', '    Measuring 2-camera...',
                         '    Measuring BlendN...',
                         '  ✓ Round 1 · Hard seam · BlendN: 62.00 FPS · 0:00'):
                self.assertIn(line + '\n', text)
            report = (output / 'REPORT.md').read_text()
            # GitHub draws the table only from consecutive lines: the heading, the delimiter row and a row for each
            # stitching case. Another line under the heading leaves no table, and it draws a line of text under
            # the last row as one more row: the line there is empty.
            table = [index for index, row in enumerate(report.splitlines()) if row.startswith('|')]
            self.assertEqual(table, list(range(table[0], table[0] + 8)))
            self.assertEqual(report.splitlines()[table[-1] + 1], '')
            rows = [[cell.strip() for cell in row.strip('|').split('|')] for row in report.splitlines()
                    if row.startswith('|')]
            self.assertEqual(rows[0], ['Seam', 'Stitcher', 'FPS', 'Run range', '% of source baseline',
                                       'BlendN vs 2-camera', 'GPU busy', 'GPU busy range', 'Evidence'])
            # GitHub draws a table only when the row under its heading is a delimiter with as many cells.
            # Text is to the left and a figure to the right.
            self.assertEqual(rows[1], ['---', '---', '---:', '---:', '---:', '---:', '---:', '---:', '---'])
            # The stand-in has no GPU counters to sample.
            self.assertEqual({(row[6], row[7]) for row in rows[2:]}, {('—', '—')})
            self.assertIn('Source/decode baseline: **102.00 FPS per camera** (slower camera, never the sum).\n', report)
            self.assertIn('Source/decode baseline: 102.00 FPS per camera\n', text)
            self.assertEqual([row[:2] for row in rows[2:]],
                             [[mode, stitcher] for mode in bench.MODES for stitcher in ('2-camera', 'BlendN')])
            # The stand-in is as fast with either stitcher.
            self.assertEqual({(row[1], row[5]) for row in rows[2:]}, {('2-camera', '—'), ('BlendN', '+0.0%')})
            self.assertIn("Each seam is measured on two of hm-cupano's stitchers, on the same 2 "
                          'cameras: `CudaStitchPano` (2-camera), which is written for that count, and '
                          '`CudaStitchPanoN` (BlendN), which takes two to eight and blends with the `cudaBlendN` '
                          'kernels. `stitching.use_cuda_pano_n` chooses between them: a stitching run counts only when '
                          'its log names the class it was asked for, and a run of the source baseline only when its '
                          'log names none. Two cases that both run at the source baseline are limited by decoding, '
                          'and their rates say nothing about the stitchers. GPU busy then does: it is the share of the '
                          'measured time the GPU was working, as its driver reports it, with SM occupancy where the '
                          'GPU has that counter, and at one rate the lower figure is the cheaper stitcher. Its range '
                          "over a stitching case's runs is beside it: one much wider than another case's is a run "
                          "during which something else used the GPU.\n", report)
            for label in ('Pipeline: `DEC ×2 (NVDEC) ━▶ [STITCH (CUDA)] ━▶ discard · not run: DETECT, TRACK, CROP, '
                          'ENC`',
                          'Each run lasts 2 wall seconds from its first FPS sample with frames, however much video '
                          'that is. Its first quarter (0 s) is warmup: a sample is counted when the interval it '
                          'reports began after it. A recording that ends inside the run ends it early, and that '
                          "run's last sample is left out. Case order reverses on alternate repetitions.",
                          'Source/decode baseline: **102.00 FPS per camera**'):
                self.assertIn(label, report)
            self.assertEqual(json.loads((output / 'original-state-check.json').read_text()), {'unchanged': True})

    def test_whole_suite_stops_at_a_run_that_measured_something_else(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            environment, argv = self.suite(root)
            # The source baseline's graph has a stitcher in it: its number is not the baseline's.
            environment['FIXTURE_MISREPORT'] = '1'
            error, text = self.run_suite(environment, argv + ['--seconds=2', '--repetitions=1'])
            self.assertRegex(str(error), 'Unexpected stages in benchmark graph')
            metadata = json.loads((root / 'output/metadata.json').read_text())
            self.assertEqual(metadata['status'], 'failed')
            self.assertEqual(len((root / 'launches.log').read_text().splitlines()), 1)

    def test_whole_suite_stops_at_a_run_that_built_another_stitcher(self):
        for said, message in (('other', 'Runtime built CudaStitchPanoN for 2 cameras, not CudaStitchPano for 2 cameras'),
                              ('none', 'Runtime built no stitcher, not CudaStitchPano for 2 cameras'),
                              ('both', 'Runtime built CudaStitchPano for 2 cameras, CudaStitchPanoN for 2 cameras, '
                                       'not CudaStitchPano for 2 cameras')):
            with self.subTest(said=said), tempfile.TemporaryDirectory() as directory:
                root = Path(directory)
                environment, argv = self.suite(root)
                environment['FIXTURE_STITCHER'] = said
                error, text = self.run_suite(environment, argv + ['--seconds=2', '--repetitions=1'])
                self.assertEqual(str(error), message)
                # The source baseline, which builds no stitcher, and the first stitched case.
                self.assertEqual(len((root / 'launches.log').read_text().splitlines()), 2)
                summary = json.loads((root / 'output/summary.json').read_text())
                self.assertEqual(summary['metadata']['status'], 'failed')
                self.assertEqual(list(summary['summary']), ['decode'])
                # A redirected stream wraps the line that says so at 110 columns.
                self.assertIn(f'✗ Round 1 · Laplacian · 2-camera: {message} · 0:00 Completed 1/7',
                              ' '.join(text.split()))

    def test_preferences_that_appear_during_the_suite_stop_it(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            environment, argv = self.suite(root)
            # The stand-in writes the account's first-run preferences, as a runtime without the
            # managed-runtime marker does. The suite cannot tell that from changed settings.
            environment['FIXTURE_CREATE_PREFERENCES'] = '1'
            error, text = self.run_suite(environment, argv + ['--seconds=2', '--repetitions=1'])
            self.assertEqual(str(error), 'Configuration changed during the benchmark; rerun with stable settings')
            self.assertEqual(len((root / 'launches.log').read_text().splitlines()), 1)
            self.assertEqual(json.loads((root / 'output/metadata.json').read_text())['status'], 'failed')

    def test_a_run_is_a_minute_by_default_and_its_first_quarter_is_warmup(self):
        for length, seconds, warmup in (([], 60, 15), (['--seconds=8'], 8, 2), (['--seconds=30.5'], 30.5, 7.625)):
            with self.subTest(length=length), tempfile.TemporaryDirectory() as directory:
                root = Path(directory)
                environment, argv = self.suite(root)
                # The stand-in's recording ends at once, inside the warmup of a run this long.
                error, text = self.run_suite(environment, argv + length, bench.WARMUP_FRACTION)
                self.assertEqual(str(error),
                                 'Fewer than three steady FPS samples; use more --seconds, a smaller '
                                 '--perf-interval or a longer recording')
                settings = json.loads((root / 'output/metadata.json').read_text())['settings']
                self.assertEqual((settings['seconds'], settings['warmup'], settings['repetitions'],
                                  settings['timeout']), (seconds, warmup, 3, 3600))
                self.assertIn(f'3 repetitions · each run {seconds:g} s from its first frame, the first quarter '
                              f'({warmup:g} s) warmup', text)
        # The warmup is not an option of its own: it follows the length.
        for bad, message in ((['--seconds=0'], 'seconds positive and below timeout'),
                             (['--seconds=-5'], 'seconds positive and below timeout'),
                             (['--seconds=7200'], 'seconds positive and below timeout'),
                             (['--repetitions=0'], 'repetitions must be positive'),
                             (['--warmup=5'], 'unrecognized arguments: --warmup=5')):
            with self.subTest(bad=bad), mock.patch.object(sys, 'stderr', io.StringIO()) as stderr:
                with self.assertRaises(SystemExit):
                    bench.main(['--game-id=game'] + bad)
                self.assertIn(message, stderr.getvalue())

    def test_timeout_retires_owned_process(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            claim = root / 'game/_hockeymon/game-operation.yaml'
            # A runtime that still writes its claim on the game while it is being stopped.
            args = self.run_fixture(root, f'''
                import os, signal, sys, time
                from pathlib import Path
                def stopped(*_):
                    Path({str(claim)!r}).write_text('kind: pipeline')
                    sys.exit(1)
                signal.signal(signal.SIGINT, stopped)
                {self.PID}
                time.sleep(60)
            ''', timeout=2)
            with mock.patch.object(bench.shutil, 'which', return_value=None), \
                 mock.patch.object(bench, 'FINISH_SECONDS', 1):
                with self.assertRaisesRegex(ValueError, 'exceeded'):
                    bench.run_case(args, bench.Case('alpha'), 1, os.environ, root / 'decode.yaml', {})
            pid = int((root / 'fixture.pid').read_text())
            with self.assertRaises(ProcessLookupError):
                os.kill(pid, 0)
            result = json.loads((root / 'alpha-r1/result.json').read_text())
            self.assertFalse(result['valid'])
            # The claim is dropped once the runtime has gone, so the one it wrote on its way out goes too.
            self.assertFalse(claim.exists())

    def test_termination_and_hangup_retire_active_case(self):
        for number in (signal.SIGTERM, signal.SIGHUP):
            with self.subTest(signal=number), tempfile.TemporaryDirectory() as directory:
                root = Path(directory)
                args = self.run_fixture(root, f'''
                    import os, time
                    from pathlib import Path
                    {self.PID}
                    time.sleep(60)
                ''')
                driver = root / 'driver.py'
                values = {k: str(v) if isinstance(v, Path) else v for k, v in vars(args).items()}
                driver.write_text(textwrap.dedent(f'''
                    import os, signal, sys
                    from pathlib import Path
                    from types import SimpleNamespace
                    # The test itself may run under nohup, where a hangup would be left ignored.
                    signal.signal(signal.SIGHUP, signal.SIG_DFL)
                    sys.path.insert(0, {str(Path(bench.__file__).parent)!r})
                    import benchmark_stitching as bench
                    args = SimpleNamespace(**{values!r})
                    for name in ('output', 'runner', 'game'):
                        setattr(args, name, Path(getattr(args, name)))
                    bench.shutil.which = lambda _: None
                    with bench.cancellation_handlers():
                        bench.run_case(args, bench.Case('alpha'), 1, os.environ, args.output / 'decode.yaml', {{}})
                '''))
                parent = subprocess.Popen([sys.executable, str(driver)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
                try:
                    deadline = time.monotonic() + 10
                    while not (root / 'fixture.pid').exists() and time.monotonic() < deadline:
                        time.sleep(0.02)
                    self.assertTrue((root / 'fixture.pid').exists())
                    child = int((root / 'fixture.pid').read_text())
                    parent.send_signal(number)
                    parent.wait(timeout=10)
                    with self.assertRaises(ProcessLookupError):
                        os.kill(child, 0)
                    result = json.loads((root / 'alpha-r1/result.json').read_text())
                    self.assertFalse(result['valid'])
                    self.assertIn('cancelled', result['error'])
                finally:
                    if parent.poll() is None:
                        parent.kill()
                        parent.wait()


# Stands in for the shared application on AMD (hstream-cli-one) in a whole streaming suite: it plays the
# application's stitched playback as the application says it, and prints the native decode benchmark's lines
# for the source baseline. With FIXTURE_DEVICE_RECORD it says a benchmark's device record first.
SHARED_RUNTIME = """#!/usr/bin/env python3
import os, sys, time
args = sys.argv[1:]
with open(os.environ["FIXTURE_LOG"], "a") as log:
    log.write(" ".join(args) + "\\n")
if args == ["--benchmark-backend"]:
    print("amd"); sys.exit(0)
assert sys.argv[0].endswith("/hstream-cli-one"), sys.argv[0]
assert os.environ["HM_GAME_DIR"] == os.environ["FIXTURE_GAMES"], os.environ["HM_GAME_DIR"]
assert os.environ["HSTREAM_JOB_MANAGED_RUNTIME"] == "1"
assert os.path.samefile("/proc/self/fd/0", os.devnull)
if args[0] == "--benchmark-decode":
    assert args[1] == "game" and args[2].startswith("--seconds=") and len(args) == 3, args
    fixture = os.environ.get("FIXTURE_DECODE")
    # The benchmark is launched as every run is: with GStreamer's debug lines uncoloured.
    assert os.environ.get("GST_DEBUG_NO_COLOR") == "1", os.environ.get("GST_DEBUG_NO_COLOR")
    print("Camera left: 1 chapter(s), starting at left.mp4")
    print("Camera right: 1 chapter(s), starting at right.mp4", flush=True)
    if fixture == "late timing":
        time.sleep(0.3)
    if fixture != "no timing":
        print("Timing: 2 s per camera, the first 0.5 s not counted (warmup)", flush=True)
    if fixture == "timing twice":
        time.sleep(0.3)
        print("Timing: 2 s per camera, the first 0.5 s not counted (warmup)", flush=True)
    for name, frames, rate in (("left", 50, "100.00"), ("right", 51, "102.00")):
        print("Camera %s: decoded %d frames, %s FPS (warmup)" % (name, frames, rate), flush=True)
    if fixture == "bad byte":
        sys.stdout.buffer.write(b"a line with a byte that is no UTF-8: \\xff\\n")
        sys.stdout.buffer.flush()
    if fixture == "reads events":
        # What the suite keeps of the benchmark's lines is in its file while the benchmark still runs.
        deadline, kept = time.monotonic() + 5, 0
        while kept < 2 and time.monotonic() < deadline:
            time.sleep(0.05)
            try:
                with open(os.environ["FIXTURE_EVENTS"]) as events:
                    kept = sum("decoded" in line for line in events)
            except OSError:
                kept = 0
        print("The suite's events held %d of the two rates while the benchmark ran" % kept, flush=True)
    if fixture == "never ends":
        with open(os.environ["FIXTURE_PID"], "w") as pid:
            pid.write(str(os.getpid()))
        time.sleep(600)
    if fixture == "ends slowly":
        # A benchmark that takes a moment to end when it is interrupted, and leaves a mark when it has.
        import signal

        def ended(*_):
            time.sleep(0.3)
            with open(os.environ["FIXTURE_PID"] + ".ended", "w") as mark:
                mark.write("ended")
            sys.exit(0)

        signal.signal(signal.SIGINT, ended)
        with open(os.environ["FIXTURE_PID"], "w") as pid:
            pid.write(str(os.getpid()))
        time.sleep(600)
    if fixture == "dies":
        print("the decoders gave up", file=sys.stderr, flush=True)
        sys.exit(3)
    if fixture == "recalibrates":
        with open(os.path.join(os.environ["FIXTURE_GAMES"], "game", "_hockeymon", "seam_file.png"), "ab") as seam:
            seam.write(b"again")
    time.sleep(0.8 if fixture == "late timing" else 0.05)
    if fixture == "pieces":
        # A line that comes in two pieces is one line.
        print("Camera left: 150 fra", end="", flush=True)
        time.sleep(0.4)
        print("mes in 1.500 s, 100.00 FPS")
    else:
        print("Camera left: 150 frames in 1.500 s, 100.00 FPS")
    if fixture == "one camera":
        print("Total: 1 cameras, 150 frames in 1.500 s")
    else:
        print("Camera right: 153 frames in 1.500 s, 102.00 FPS")
        print("Total: 2 cameras, 303 frames in 1.500 s")
    # A program that ends without a line end has still said its last line.
    print("Simultaneous decode: 100.00 FPS (slowest camera: left)", end="" if fixture == "pieces" else "\\n",
          flush=True)
    sys.exit(0)
assert "--stitching-calibration-only" in args and "--time-limit=86400" in args, args
assert "--enable-sources=URI-MULTIPLE" in args and "--enable-sinks=FAKE" in args, args
assert "--benchmark-stitching-only" not in args and "--benchmark-stitching" not in args, args
if os.environ.get("FIXTURE_DEVICE_RECORD"):
    print("HSTREAM_BENCHMARK_DEVICE name=AMD Radeon Test node=/dev/dri/no-such-node")
print("HSTREAM_PIPELINE_MODE mode=stitching-calibration-only downstream-video-stages=disabled")
print("Enabled bins: \\n  hmstitcher\\n  sink0\\n  source0\\n  source1")
n = "--options=stitching.use_cuda_pano_n=true" in args
assert n or "--options=stitching.use_cuda_pano_n=false" in args, args
print("HSTREAM_STITCHER class=%s cameras=2" % ("CudaStitchPanoN" if n else "CudaStitchPano"))
print("**PERF:  Output FPS (Avg)\\tProgress\\tRemaining\\tETA\\tSpeed\\t")
# FIXTURE_CUT, "INDEX RECORDS" or "INDEX RECORDS bare": the rate line of that index as a record of another
# thread cuts it: the line's beginning, the records, each on a line of its own with an empty line between
# two, and then the rates on a line of their own; with `bare` no rates follow.
cut = os.environ.get("FIXTURE_CUT", "").split()
for index, value in enumerate((60, 61, 62, 63, 1)):
    print("HSTREAM_AMD_FRAME sequence=%d time-ns=1" % value)
    rates = "%d.00 (60.00)\\t | Video 00:00:02/24:00:00 | Left 23:59:58 | ETA --:--:-- | warming up" % value
    if cut and int(cut[0]) == index:
        print("**PERF:  ")
        print("\\n\\n".join("HSTREAM_AMD_FRAME sequence=%d time-ns=2" % (100 + n) for n in range(int(cut[1]))))
        if cut[2:] != ["bare"]:
            print(rates, flush=True)
    else:
        print("**PERF:  " + rates, flush=True)
    time.sleep(0.03)
print("App run successful")
print("HSTREAM_AMD_COMPLETE frames=5 track-observations=0", flush=True)
"""

# Stands in for the AMD launcher in a whole suite of its own form.
LAUNCHER_RUNTIME = """#!/usr/bin/env python3
import os, sys, time
args = sys.argv[1:]
with open(os.environ["FIXTURE_LOG"], "a") as log:
    log.write(" ".join(args) + "\\n")
if args == ["--benchmark-backend"]:
    print("amd"); sys.exit(0)
assert sys.argv[0].endswith("/hstream-cli"), sys.argv[0]
assert args[0] == "--benchmark-stitching", args
mode = "decode"
for word in args:
    if word.startswith("--options=stitching.blend_mode="):
        mode = word.split("=", 2)[2]
print("HSTREAM_BENCHMARK_DEVICE name=AMD Radeon Test node=/dev/dri/no-such-node")
print("HSTREAM_STITCH_BENCHMARK backend=amd source=va-stereo mode=%s sink=discard" % mode)
if mode != "decode":
    n = "--options=stitching.use_cuda_pano_n=true" in args
    print("HSTREAM_STITCHER class=%s cameras=2" % ("CudaStitchPanoN" if n else "CudaStitchPano"))
for value in (50, 51, 52, 53, 1):
    # The launcher's rate is its native pairs over its interval: the first column says another number.
    print("**PERF: %d.000 (50.000) | pairs=%d interval-ns=1000000000" % (value + 20, value), flush=True)
    time.sleep(0.03)
print("HSTREAM_STITCH_BENCHMARK_COMPLETE frames=207", flush=True)
"""

# A program of the build that a suite must not start.
NOT_RUN = """#!/usr/bin/env python3
import os, sys
with open(os.environ["FIXTURE_LOG"], "a") as log:
    log.write("NOT TO BE RUN: " + sys.argv[0] + " " + " ".join(sys.argv[1:]) + "\\n")
sys.exit(97)
"""


class SharedGraphTest(unittest.TestCase):
    """`--shared-graph`: the streaming suite by the shared application on AMD, beside NVIDIA's form, the AMD
    launcher's and the repeated-pair suite's."""

    @staticmethod
    def args(**changes):
        values = dict(gpu_type="nvidia", runner="/build/run.sh", binary="/build/hstream-cli", game_id="game",
                      seconds=60, gpu_id=1, perf_interval=2, start_time="00:05")
        values.update(changes)
        return argparse.Namespace(**values)

    def test_the_forms_command_lines_are_the_text_they_were(self):
        # NVIDIA's lines, through the runner; the AMD launcher's own benchmark; the repeated-pair suite's line
        # for each backend: word for word.
        nvidia = self.args()
        common = ["/build/run.sh", "--game-id=game", "--stitching-calibration-only", "--enable-sinks=FAKE",
                  "--time-limit=86400", "--gpu-id=1", "--options=playback.realtime=false",
                  "--options=telemetry.enabled=false", "--options=pipeline.hmaudio.enable=0,pipeline.hmaudio0.enable=0",
                  "--options=pipeline.application.enable-perf-measurement=1,"
                  "pipeline.application.perf-measurement-interval-sec=2", "--options=pipeline.hmstitcher.show=0",
                  "--start-time=00:05"]
        decode = common + ["--settings-overlay=/out/decode.yaml", "--options=stitching.enabled=false"]
        alpha = common + ["--stitcher-blend-mode=alpha", "--options=stitching.enabled=true",
                          "--options=stitching.use_cuda_pano_n=true"]
        self.assertEqual(bench.command(nvidia, bench.Case("decode"), "/out/decode.yaml"), decode)
        self.assertEqual(bench.command(nvidia, bench.Case("alpha", True), "/out/decode.yaml"), alpha)
        self.assertEqual(bench.command(self.args(start_time=None), bench.Case("laplacian"), None),
                         common[:-1] + ["--stitcher-blend-mode=laplacian", "--options=stitching.enabled=true",
                                        "--options=stitching.use_cuda_pano_n=false"])
        repeated = [word.replace("--stitching-calibration-only", "--benchmark-stitching-only") for word in alpha]
        self.assertEqual(bench.command(self.args(stitching_only=True), bench.Case("alpha", True), None), repeated)
        # The option changes nothing of NVIDIA's lines.
        for stitching_only, expected in ((False, alpha), (True, repeated)):
            self.assertEqual(bench.command(self.args(shared_graph=True, stitching_only=stitching_only),
                                           bench.Case("alpha", True), None), expected)
        launcher = self.args(gpu_type="amd")
        common = ["/build/hstream-cli", "--benchmark-stitching", "--game-id=game", "--enable-sinks=FAKE",
                  "--time-limit=86400", "--options=runtime.amd.gpu_id=1",
                  "--options=pipeline.application.perf-measurement-interval-sec=2"]
        self.assertEqual(bench.command(launcher, bench.Case("decode"), None),
                         common + ["--options=stitching.enabled=false", "--start-time=00:05"])
        self.assertEqual(bench.command(launcher, bench.Case("gpu-hard-seam", True), None),
                         common + ["--options=stitching.enabled=true", "--options=stitching.blend_mode=gpu-hard-seam",
                                   "--options=stitching.use_cuda_pano_n=true", "--start-time=00:05"])
        self.assertEqual(
            bench.command(self.args(gpu_type="amd", stitching_only=True, binary="/build/hstream-cli-one"),
                          bench.Case("gpu-hard-seam", True), None),
            ["/build/hstream-cli-one", "--game-id=game", "--benchmark-stitching-only", "--enable-sinks=FAKE",
             "--time-limit=86400", "--enable-sources=URI-MULTIPLE", "--options=runtime.amd.gpu_id=1",
             "--options=playback.realtime=false", "--options=telemetry.enabled=false",
             "--options=pipeline.hmaudio.enable=0,pipeline.hmaudio0.enable=0",
             "--options=pipeline.application.enable-perf-measurement=1,"
             "pipeline.application.perf-measurement-interval-sec=2", "--start-time=00:05",
             "--options=stitching.blend_mode=gpu-hard-seam", "--options=stitching.use_cuda_pano_n=true"])

    def test_the_forms_read_their_logs_as_they_did(self):
        # NVIDIA: FPS columns alone, one for each camera of the baseline; a rate is the mean of the samples.
        self.assertEqual(bench.perf_sample("**PERF:  17.50 (16.00) 17.25 (15.00) | Video 00:01", 3.0, "nvidia"),
                         {"elapsed": 3.0, "fps": [17.5, 17.25]})
        self.assertIsNone(bench.perf_sample("**PERF:  Output FPS (Avg)\tProgress", 3.0, "nvidia"))
        steady = [{"elapsed": 1.0 + index, "fps": [60.0 + index]} for index in range(3)]
        self.assertEqual(bench.measured_rates(steady, 1, 1, "nvidia"), [61.0])
        # The launcher: its record says the pairs and the nanoseconds of the interval, and the rate is theirs.
        self.assertEqual(bench.perf_sample("**PERF: 50.000 (49.000) | pairs=100 interval-ns=2000000000", 3.0, "amd"),
                         {"elapsed": 3.0, "fps": [50.0], "pairs": 100, "interval_ns": 2000000000})
        with self.assertRaisesRegex(ValueError, "missing native pair count"):
            bench.perf_sample("**PERF:  53.07 (52.88)\t | Video 00:00:02/00:00:20", 3.0, "amd")
        steady = [{"elapsed": 1.0 + index, "fps": [50.0], "pairs": 100 + index, "interval_ns": 2 * 10**9}
                  for index in range(3)]
        self.assertEqual(bench.measured_rates(steady, 1, 2, "amd"), [303 * 10**9 / (6 * 10**9)])
        # Each form's own account of its graph.
        graph = ("HSTREAM_PIPELINE_MODE mode=stitching-calibration-only\nEnabled bins: \n  hmstitcher\n  source0\n"
                 "  source1\n  sink0\nHSTREAM_STITCHER class=CudaStitchPano cameras=2\nApp run successful\n")
        bench.validate_log(graph, bench.Case("alpha"), "nvidia")
        with self.assertRaisesRegex(ValueError, "AMD runtime did not complete the requested case"):
            bench.validate_log(graph, bench.Case("alpha"), "amd")
        launcher = ("HSTREAM_STITCH_BENCHMARK backend=amd source=va-stereo mode=alpha sink=discard\n"
                    "HSTREAM_STITCHER class=CudaStitchPano cameras=2\nHSTREAM_STITCH_BENCHMARK_COMPLETE frames=30\n")
        bench.validate_log(launcher, bench.Case("alpha"), "amd")
        with self.assertRaisesRegex(ValueError, "did not confirm Stitching Calibration mode"):
            bench.validate_log(launcher, bench.Case("alpha"), "nvidia")

    def test_which_program_a_suite_runs(self):
        # The one place the cutover changes: on AMD the shared graph is hstream-cli-one, for the repeated-pair
        # suite always and for another suite where --shared-graph asks; NVIDIA's program is hstream-cli.
        for gpu_type, stitching_only, shared_graph, name, streams in (
                ("nvidia", False, False, "hstream-cli", False), ("nvidia", False, True, "hstream-cli", False),
                ("nvidia", True, False, "hstream-cli", False), ("nvidia", True, True, "hstream-cli", False),
                ("amd", False, False, "hstream-cli", False), ("amd", False, True, "hstream-cli-one", True),
                ("amd", True, False, "hstream-cli-one", False), ("amd", True, True, "hstream-cli-one", False)):
            args = argparse.Namespace(gpu_type=gpu_type, stitching_only=stitching_only, shared_graph=shared_graph)
            self.assertEqual((bench.cli_name(args), bench.streams_shared_graph(args)), (name, streams), args)
        # A caller that has neither option, as the other drivers' suites, runs the build's own program.
        for gpu_type in ("nvidia", "amd"):
            args = argparse.Namespace(gpu_type=gpu_type)
            self.assertEqual((bench.cli_name(args), bench.streams_shared_graph(args)), ("hstream-cli", False))
        parser = argparse.ArgumentParser()
        bench.add_shared_graph_option(parser)
        self.assertEqual((parser.parse_args([]).shared_graph, parser.parse_args(["--shared-graph"]).shared_graph),
                         (False, True))

    def test_the_streaming_lines_by_the_shared_application(self):
        args = self.args(gpu_type="amd", shared_graph=True, binary="/build/hstream-cli-one")
        common = ["/build/hstream-cli-one", "--game-id=game", "--stitching-calibration-only", "--enable-sinks=FAKE",
                  "--time-limit=86400", "--enable-sources=URI-MULTIPLE", "--options=runtime.amd.gpu_id=1",
                  "--options=playback.realtime=false", "--options=telemetry.enabled=false",
                  "--options=pipeline.hmaudio.enable=0,pipeline.hmaudio0.enable=0",
                  "--options=pipeline.application.enable-perf-measurement=1,"
                  "pipeline.application.perf-measurement-interval-sec=2"]
        self.assertEqual(bench.streaming_command(args, bench.Case("alpha", True), None),
                         common + ["--start-time=00:05", "--options=stitching.blend_mode=alpha",
                                   "--options=stitching.use_cuda_pano_n=true"])
        args.start_time = None
        self.assertEqual(bench.streaming_command(args, bench.Case("laplacian"), None),
                         common + ["--options=stitching.blend_mode=laplacian",
                                   "--options=stitching.use_cuda_pano_n=false"])
        # The suite's own arguments are as they were: the line is written from a copy of them.
        self.assertFalse(hasattr(args, "stitching_only"))
        for case in bench.cases()[1:]:
            argv = bench.streaming_command(args, case, None)
            # It is the repeated-pair suite's line of that application with the stitched playback's stage.
            repeated = bench.command(self.args(gpu_type="amd", stitching_only=True, binary="/build/hstream-cli-one",
                                               start_time=None), case, None)
            self.assertEqual([word.replace("--benchmark-stitching-only", "--stitching-calibration-only")
                              for word in repeated], argv)
            # The program is started itself, with AMD's keys: no option of NVIDIA's launcher or table, no
            # benchmark of the launcher's, and no setting of the calibration's but the seam and the stitcher.
            self.assertFalse(any(word.startswith(("--gpu-id", "--stitcher-blend-mode", "--settings-overlay",
                                                  "--benchmark-stitching")) for word in argv), argv)
            named = [setting.split("=")[0] for word in argv if word.startswith("--options=")
                     for setting in word[len("--options="):].split(",")]
            self.assertEqual([name for name in named if name.startswith(("stitching.", "pipeline.hmstitcher"))],
                             ["stitching.blend_mode", "stitching.use_cuda_pano_n"])
            self.assertEqual(len(named), len(set(named)))
        # The source baseline is the native decode benchmark for the run's seconds, written in full.
        self.assertEqual(bench.streaming_command(args, bench.Case("decode"), "/out/decode.yaml"),
                         ["/build/hstream-cli-one", "--benchmark-decode", "game", "--seconds=60"])
        for seconds, written in ((7.5, "7.5"), (0.25, "0.25"), (1e-06, "0.000001"), (120.0, "120")):
            args.seconds = seconds
            self.assertEqual(bench.streaming_command(args, bench.Case("decode"), None)[-1], "--seconds=" + written)

    def test_the_card_is_the_hosts_one_amd_display_device(self):
        with tempfile.TemporaryDirectory() as directory:
            pci = Path(directory)

            def device(address, vendor, cls, identity="0x7001"):
                slot = pci / address
                slot.mkdir()
                (slot / "class").write_text(cls + "\n")
                (slot / "vendor").write_text(vendor + "\n")
                (slot / "device").write_text(identity + "\n")
                return slot

            # None: the name is the index alone, and there are no counters to read.
            self.assertEqual(bench.host_amd_device(0, pci), ("AMD GPU 0", None))
            device("0000:fc:00.0", "0x10de", "0x030000", "0x2002")
            device("0000:fe:00.1", "0x1002", "0x040300", "0x7003")  # the card's sound function
            self.assertEqual(bench.host_amd_device(0, pci), ("AMD GPU 0", None))
            # One: the card, by its identity and its address, and its own directory.
            card = device("0000:fe:00.0", "0x1002", "0x030000")
            self.assertEqual(bench.host_amd_device(0, pci), ("AMD GPU 0 (1002:7001 at 0000:fe:00.0)", card))
            self.assertEqual(bench.host_amd_device(2, pci), ("AMD GPU 2 (1002:7001 at 0000:fe:00.0)", card))
            # A device whose files cannot be read is none.
            (pci / "0000:99:00.0").mkdir()
            self.assertEqual(bench.host_amd_device(0, pci)[1], card)
            # Two: which of them the runtime calls 1 cannot be told from here.
            device("0000:fd:00.0", "0x1002", "0x038000", "0x7002")
            self.assertEqual(bench.host_amd_device(1, pci), ("AMD GPU 1", None))

    def test_a_decode_benchmarks_log_gives_each_cameras_rate(self):
        log = ("Camera left: 2 chapter(s), starting at /games/game/left.mp4\n"
               "Camera right: 1 chapter(s), starting at /games/game/right.mp4\n"
               "Timing: 60 s per camera, the first 15 s not counted (warmup)\n"
               "Camera left: decoded 900 frames, 59.94 FPS (warmup)\n"
               "Camera right: decoded 2700 frames, 60.02 FPS\n"
               "Camera left: 2697 frames in 45.000 s, 59.93 FPS\n"
               "Camera right: 2701 frames in 45.000 s, 60.02 FPS\n"
               "Total: 2 cameras, 5398 frames in 45.000 s\n"
               "Simultaneous decode: 59.93 FPS (slowest camera: left)\n")
        self.assertEqual(bench.decode_rates(log), [59.93, 60.02])
        with self.assertRaisesRegex(ValueError, "^Decode benchmark did not report 2 cameras: left$"):
            bench.decode_rates(log.replace("Camera right: 2701 frames in 45.000 s, 60.02 FPS\n", ""))
        with self.assertRaisesRegex(ValueError, "^Decode benchmark did not report 2 cameras: none$"):
            bench.decode_rates("Camera left: decoded 900 frames, 59.94 FPS (warmup)\n")
        with self.assertRaisesRegex(ValueError, "did not report 2 cameras: left, left$"):
            bench.decode_rates(log.replace("Camera right: 2701", "Camera left: 2701"))
        with self.assertRaisesRegex(ValueError, "^Decode benchmark did not report its result$"):
            bench.decode_rates(log.replace("Simultaneous decode", "Decode"))
        with self.assertRaisesRegex(ValueError, "^Decode benchmark did not report 2 cameras: left, right, left$"):
            bench.decode_rates(log + "Camera left: 2697 frames in 45.000 s, 59.93 FPS\n")
        with self.assertRaisesRegex(ValueError, "^Runtime built CudaStitchPano for 2 cameras, not no stitcher$"):
            bench.decode_rates(log + "HSTREAM_STITCHER class=CudaStitchPano cameras=2\n")
        with self.assertRaisesRegex(ValueError, "^Runtime built CudaStitchPano for 2 cameras, CudaStitchPanoN for 2 "
                                                "cameras, not no stitcher$"):
            bench.decode_rates(log + "HSTREAM_STITCHER class=CudaStitchPanoN cameras=2\n"
                                     "HSTREAM_STITCHER class=CudaStitchPano cameras=2\n")
        for rate in ("0.00", "nan", "inf"):
            with self.assertRaisesRegex(ValueError, "^Decode benchmark reported a camera that decoded nothing$"):
                bench.decode_rates(log.replace("45.000 s, 60.02 FPS", f"45.000 s, {rate} FPS"))
        # A slow camera is a camera: any rate above nought counts.
        self.assertEqual(bench.decode_rates(log.replace("45.000 s, 60.02 FPS", "45.000 s, 0.50 FPS")), [59.93, 0.5])
        self.assertTrue(bench.DECODE_PLAYLIST.fullmatch("Camera left: 2 chapter(s), starting at /games/left.mp4"))
        self.assertEqual(bench.DECODE_PROGRESS.fullmatch("Camera a b: decoded 900 frames, 59.94 FPS (warmup)")[3],
                         "59.94")
        self.assertTrue(bench.DECODE_TIMING.fullmatch("Timing: 60 s per camera, the first 15 s not counted (warmup)"))

    @staticmethod
    def videoprep_plugin(root):
        """The stitcher's plugin of an AMD build, beside its programs: the shared application's suites record it."""
        plugin = root / "build/bazel-bin/src/gst-plugins/gst-videoprep/libgsthstreamvideoprep.so"
        plugin.parent.mkdir(parents=True, exist_ok=True)
        plugin.write_bytes(b"the stitcher's plugin")
        return plugin

    def shared_suite(self, root, one=SHARED_RUNTIME, launcher=NOT_RUN):
        """A fake AMD build, its two programs beside the runner, and a calibrated game, for whole-suite runs."""
        environment, argv = BenchmarkTest.suite(self, root)
        programs = root / "build/bazel-bin/src/apps/hstream-cli"
        (programs / "hstream-cli-one").write_text(one)
        (programs / "hstream-cli").write_text(launcher)
        self.plugin = self.videoprep_plugin(root)
        environment["GPU_TYPE"] = "amd"
        # The host's one AMD display device, as the suite finds it: its directory holds the busy counter.
        card = root / "card"
        card.mkdir()
        (card / "gpu_busy_percent").write_text("37\n")
        self.device = ("AMD GPU 0 (1002:7001 at 0000:fe:00.0)", card)
        return environment, argv, programs / "hstream-cli-one"

    def run_shared_suite(self, environment, argv, device=None):
        with mock.patch.object(bench, "host_amd_device", return_value=device or self.device) as asked:
            result = BenchmarkTest.run_suite(self, environment, argv)
        # The suite asks for the device of its own index, once.
        index = int(next((word.split("=", 1)[1] for word in argv if word.startswith("--gpu-id=")), 0))
        self.assertEqual(asked.call_args_list, [mock.call(index)])
        return result

    def test_whole_streaming_suite_by_the_shared_application(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            environment, argv, cli = self.shared_suite(root)
            error, text = self.run_shared_suite(environment, argv + ["--shared-graph", "--seconds=2",
                                                                     "--repetitions=1", "--gpu-id=0"])
            self.assertIsNone(error, text)
            output = root / "output"
            summary = json.loads((output / "summary.json").read_text())
            self.assertEqual(sorted(summary["summary"]), sorted(case.name for case in bench.cases()))
            self.assertTrue(all(run["valid"] for run in summary["runs"]))
            # The baseline is the decode benchmark's own result: each camera's rate, and the slower one counts.
            baseline = summary["runs"][0]
            self.assertEqual((baseline["case"], baseline["fps"], baseline["fps_per_source"], baseline["stitcher"]),
                             ("decode", 100.0, [100.0, 102.0], None))
            self.assertEqual(baseline["command"], [str(cli), "--benchmark-decode", "game", "--seconds=2"])
            self.assertEqual([sample["fps"] for sample in baseline["samples"]], [[100.0, 0.0], [100.0, 102.0]])
            # A baseline's result has the keys every run's has: it built no canvas and no stitcher said a line.
            saved = json.loads((output / "decode-r1/result.json").read_text())
            self.assertEqual((saved["canvas"], saved["compute"]), ([], []))
            # What the benchmark printed is kept: its log, and each line with the moment it came.
            printed = (output / "decode-r1/stdout.log").read_text().splitlines()
            self.assertEqual((printed[0], printed[-1]), ("Camera left: 1 chapter(s), starting at left.mp4",
                                                         "Simultaneous decode: 100.00 FPS (slowest camera: left)"))
            events = [json.loads(line) for line in (output / "decode-r1/events.jsonl").read_text().splitlines()]
            self.assertEqual([event["line"] for event in events], printed)
            self.assertTrue(all(set(event) == {"elapsed", "line"} for event in events))
            moments = [event["elapsed"] for event in events]
            self.assertEqual(moments, sorted(moments))
            self.assertTrue(0 <= moments[0] and moments[-1] <= baseline["wall_seconds"])
            # A stitching case is read by the application's own FPS column.
            self.assertEqual((summary["summary"]["alpha"]["fps"], summary["summary"]["alpha-blend-n"]["fps"]), (62, 62))
            self.assertEqual(summary["runs"][1]["fps_per_pair"], 62.0)
            launches = (root / "launches.log").read_text().splitlines()
            # The backend's question, then the seven runs: hstream-cli-one itself, never the runner or the launcher.
            self.assertEqual(launches[:2], ["--benchmark-backend", "--benchmark-decode game --seconds=2"])
            self.assertEqual(len(launches), 8)
            self.assertEqual(launches[2],
                             "--game-id=game --stitching-calibration-only --enable-sinks=FAKE --time-limit=86400 "
                             "--enable-sources=URI-MULTIPLE --options=runtime.amd.gpu_id=0 "
                             "--options=playback.realtime=false --options=telemetry.enabled=false "
                             "--options=pipeline.hmaudio.enable=0,pipeline.hmaudio0.enable=0 "
                             "--options=pipeline.application.enable-perf-measurement=1,"
                             "pipeline.application.perf-measurement-interval-sec=1 "
                             "--options=stitching.blend_mode=laplacian --options=stitching.use_cuda_pano_n=false")
            metadata = json.loads((output / "metadata.json").read_text())
            self.assertEqual((metadata["status"], metadata["gpu_type"], metadata["gpu_name"]),
                             ("complete", "amd", "AMD GPU 0 (1002:7001 at 0000:fe:00.0)"))
            self.assertNotIn("form", metadata)
            self.assertEqual((metadata["settings"]["shared_graph"], metadata["settings"]["stitching_only"]),
                             (True, False))
            self.assertEqual(metadata["binary"], str(cli))
            # The application's program and the stitcher's plugin it loads, which the launcher's suite does not name.
            self.assertEqual(metadata["runtime_hashes"], {str(cli): bench.digest(cli),
                                                          str(self.plugin): bench.digest(self.plugin)})
            self.assertEqual(metadata["plugin_sha256"], bench.digest(self.plugin))
            self.assertFalse((output / "decode.yaml").exists())
            report = (output / "REPORT.md").read_text()
            self.assertIn("GPU: **AMD GPU 0 (1002:7001 at 0000:fe:00.0)**.", report)
            self.assertIn("Source/decode baseline: **100.00 FPS per camera** (slower camera, never the sum).\n", report)
            self.assertIn("Pipeline: `DEC ×2 (VA-API) ━▶ [STITCH (HIP)] ━▶ discard · not run: DETECT, TRACK, CROP, "
                          "ENC`", report)
            self.assertIn("The shared application on AMD (`hstream-cli-one`) runs its unpaced stitched playback into "
                          "the sink that discards: both cameras through VA decoding and conversion, the shared "
                          "stitcher and that sink, measured by the application's own FPS column. The source baseline "
                          "is the native decode benchmark: each camera's decoder by itself, from the camera's first "
                          "frame, with no conversion and no pairing, and the slower camera's rate. This is another "
                          "graph than the AMD launcher's benchmark, which is a loop of its own over raw pairs: the two "
                          "programs' numbers are not comparable. These runs say no device record. The busy counters "
                          "are read from the directory in sysfs of the host's one AMD display device.\n", report)
            self.assertNotIn("AMD reads synchronized camera pairs", report)
            self.assertNotIn("NVIDIA runs unpaced Stitching Calibration", report)
            self.assertIn("Completed 7/7 runs", text)
            self.assertIn("GPU: AMD GPU 0 (1002:7001 at 0000:fe:00.0). ", text)
            self.assertEqual(json.loads((output / "original-state-check.json").read_text()), {"unchanged": True})

    def test_a_run_that_says_no_record_is_read_by_the_hosts_one_device(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            environment, argv, _ = self.shared_suite(root)
            with mock.patch.object(bench, "TELEMETRY_INTERVAL_SECONDS", 0):
                error, text = self.run_shared_suite(environment, argv + ["--shared-graph", "--seconds=2",
                                                                         "--repetitions=1"])
            self.assertIsNone(error, text)
            summary = json.loads((root / "output/summary.json").read_text())
            # No record names the device: the counters are the directory's the host gave, in the baseline too.
            for run in summary["runs"]:
                self.assertEqual(json.loads((root / f"output/{run['case']}-r1/hardware.json").read_text())["provider"],
                                 "amdgpu-sysfs", run["case"])
                self.assertNotIn("gpu_name", run)
            self.assertEqual(summary["summary"]["alpha"]["hardware"], {"gpu_percent": 37.0})
            report = (root / "output/REPORT.md").read_text()
            self.assertIn("These runs say no device record. The busy counters are read from the directory in sysfs "
                          "of the host's one AMD display device.\n", report)
            self.assertEqual(json.loads((root / "output/metadata.json").read_text())["gpu_name"],
                             "AMD GPU 0 (1002:7001 at 0000:fe:00.0)")

    def test_a_run_that_says_no_record_on_a_host_of_two_devices_has_no_counters(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            environment, argv, _ = self.shared_suite(root)
            with mock.patch.object(bench, "TELEMETRY_INTERVAL_SECONDS", 0):
                error, text = self.run_shared_suite(environment, argv + ["--shared-graph", "--seconds=2",
                                                                         "--repetitions=1", "--gpu-id=1"],
                                                    ("AMD GPU 1", None))
            self.assertIsNone(error, text)
            summary = json.loads((root / "output/summary.json").read_text())
            self.assertTrue(all(run["valid"] and not run["hardware"] for run in summary["runs"]))
            metadata = json.loads((root / "output/metadata.json").read_text())
            self.assertEqual((metadata["gpu_name"], metadata["settings"]["amd_device"]), ("AMD GPU 1", None))
            report = (root / "output/REPORT.md").read_text()
            self.assertIn("GPU: **AMD GPU 1**.", report)
            self.assertIn("These runs say no device record. The host has no single AMD display device to take for "
                          "the GPU that ran them, so they have no busy counters.\n", report)

    def test_a_record_a_run_says_takes_the_hosts_devices_place(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            environment, argv, _ = self.shared_suite(root)
            environment["FIXTURE_DEVICE_RECORD"] = "1"
            error, text = self.run_shared_suite(environment, argv + ["--shared-graph", "--seconds=2",
                                                                     "--repetitions=1"])
            self.assertIsNone(error, text)
            summary = json.loads((root / "output/summary.json").read_text())
            # A stitching run that says the record is named by it; the baseline, which says none, is not.
            self.assertNotIn("gpu_name", summary["runs"][0])
            self.assertEqual({run["gpu_name"] for run in summary["runs"][1:]}, {"AMD Radeon Test"})
            self.assertEqual(json.loads((root / "output/metadata.json").read_text())["gpu_name"], "AMD Radeon Test")
            self.assertIn("GPU: **AMD Radeon Test**.", (root / "output/REPORT.md").read_text())

    def test_a_baseline_that_is_no_complete_decode_benchmark_stops_the_suite(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            environment, argv, _ = self.shared_suite(root)
            environment["FIXTURE_DECODE"] = "one camera"
            error, text = self.run_shared_suite(environment, argv + ["--shared-graph", "--seconds=2",
                                                                     "--repetitions=1"])
            self.assertEqual(str(error), "Decode benchmark did not report 2 cameras: left")
            saved = json.loads((root / "output/decode-r1/result.json").read_text())
            self.assertEqual((saved["valid"], saved["error"]), (False, str(error)))
            self.assertEqual(json.loads((root / "output/metadata.json").read_text())["status"], "failed")

    def test_a_decode_baseline_that_ends_badly_stops_the_suite_with_its_reason(self):
        for fixture, reason in (
                ("dies", "Runtime exited with status 3: the decoders gave up"),
                ("no timing", "Decode benchmark did not say when its timed run began"),
                ("recalibrates", "Calibration changed during the run; measurements cannot be compared")):
            with self.subTest(fixture=fixture), tempfile.TemporaryDirectory() as directory:
                root = Path(directory)
                environment, argv, _ = self.shared_suite(root)
                environment["FIXTURE_DECODE"] = fixture
                error, text = self.run_shared_suite(environment, argv + ["--shared-graph", "--seconds=2",
                                                                         "--repetitions=1"])
                self.assertEqual(str(error), reason)
                saved = json.loads((root / "output/decode-r1/result.json").read_text())
                self.assertEqual((saved["valid"], saved["error"], saved["returncode"]),
                                 (False, reason, 3 if fixture == "dies" else 0))
                # The suite stops at its baseline: the backend's question and the benchmark, and no stitching case.
                self.assertEqual(len((root / "launches.log").read_text().splitlines()), 2)
                self.assertEqual(json.loads((root / "output/metadata.json").read_text())["status"], "failed")

    def test_a_decode_baseline_that_does_not_end_is_stopped_at_the_runs_limit(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            environment, argv, _ = self.shared_suite(root)
            environment["FIXTURE_DECODE"] = "never ends"
            environment["FIXTURE_PID"] = str(root / "pid")
            began = time.monotonic()
            error, text = self.run_shared_suite(environment, argv + ["--shared-graph", "--seconds=0.5",
                                                                     "--repetitions=1", "--timeout=1"])
            self.assertEqual(str(error), "Run exceeded 1 seconds of wall time")
            self.assertLess(time.monotonic() - began, 30)
            # The benchmark is ended, its whole session, before the suite gives up.
            with self.assertRaises(ProcessLookupError):
                os.kill(int((root / "pid").read_text()), 0)
            saved = json.loads((root / "output/decode-r1/result.json").read_text())
            self.assertEqual((saved["valid"], saved["error"]), (False, str(error)))
            self.assertGreater(saved["wall_seconds"], 1)
            self.assertEqual(len((root / "launches.log").read_text().splitlines()), 2)

    def test_the_baseline_feeds_the_panel_and_reads_lines_that_come_in_pieces(self):
        seen, ticks = [], []
        sample, tick = bench.Console.sample, bench.Console.tick

        def sampled(console, fps, line, elapsed):
            seen.append((list(fps), line, console.telemetry, len(ticks)))
            return sample(console, fps, line, elapsed)

        def ticked(console, force=False):
            ticks.append(force)
            return tick(console, force)

        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            environment, argv, _ = self.shared_suite(root)
            environment["FIXTURE_DECODE"] = "pieces"
            with mock.patch.object(bench.Console, "sample", sampled), mock.patch.object(bench.Console, "tick", ticked):
                error, text = self.run_shared_suite(environment, argv + ["--shared-graph", "--seconds=2",
                                                                         "--repetitions=1"])
            self.assertIsNone(error, text)
            # One of the benchmark's lines came in two pieces and its last one had no line end: each is read as
            # the line it is, and the baseline counts.
            baseline = json.loads((root / "output/decode-r1/result.json").read_text())
            self.assertEqual((baseline["valid"], baseline["fps"]), (True, 100.0))
            printed = (root / "output/decode-r1/stdout.log").read_text().splitlines()
            self.assertEqual(printed[-4:], ["Camera left: 150 frames in 1.500 s, 100.00 FPS",
                                            "Camera right: 153 frames in 1.500 s, 102.00 FPS",
                                            "Total: 2 cameras, 303 frames in 1.500 s",
                                            "Simultaneous decode: 100.00 FPS (slowest camera: left)"])
            # The live panel is fed during the baseline as during any run: each camera's rate as its line comes,
            # the run's own counters, and a look at the panel before the first line is read.
            self.assertEqual([entry[:2] for entry in seen[:2]],
                             [([100.0, 0.0], "Camera left: decoded 50 frames, 100.00 FPS (warmup)"),
                              ([100.0, 102.0], "Camera right: decoded 51 frames, 102.00 FPS (warmup)")])
            counters = seen[0][2]
            self.assertIsInstance(counters, bench.Telemetry)
            self.assertEqual(counters.amd_device, self.device[1])
            self.assertIs(seen[1][2], counters)
            self.assertGreater(seen[0][3], 1)

    def test_the_baselines_lines_are_kept_as_they_come_whatever_their_bytes(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            environment, argv, _ = self.shared_suite(root)
            # A line with a byte that is no UTF-8 is a line: it is kept with the byte replaced, and the run counts.
            environment["FIXTURE_DECODE"] = "bad byte"
            error, text = self.run_shared_suite(environment, argv + ["--shared-graph", "--seconds=2",
                                                                     "--repetitions=1"])
            self.assertIsNone(error, text)
            self.assertIn("a line with a byte that is no UTF-8: \ufffd",
                          (root / "output/decode-r1/stdout.log").read_text().splitlines())
            self.assertTrue(json.loads((root / "output/decode-r1/result.json").read_text())["valid"])
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            environment, argv, _ = self.shared_suite(root)
            # Each line is in the suite's file of events when it has been read, not only when the run has ended:
            # the benchmark itself finds both of its rates there while it still runs.
            environment["FIXTURE_DECODE"] = "reads events"
            environment["FIXTURE_EVENTS"] = str(root / "output/decode-r1/events.jsonl")
            error, text = self.run_shared_suite(environment, argv + ["--shared-graph", "--seconds=2",
                                                                     "--repetitions=1"])
            self.assertIsNone(error, text)
            self.assertIn("The suite's events held 2 of the two rates while the benchmark ran",
                          (root / "output/decode-r1/stdout.log").read_text().splitlines())

    def test_the_baselines_timed_run_begins_where_the_benchmark_first_says_so(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            environment, argv, _ = self.shared_suite(root)
            environment["FIXTURE_DECODE"] = "timing twice"
            error, text = self.run_shared_suite(environment, argv + ["--shared-graph", "--seconds=2",
                                                                     "--repetitions=1"])
            self.assertIsNone(error, text)
            events = [json.loads(line) for line in (root / "output/decode-r1/events.jsonl").read_text().splitlines()]
            said = [event["elapsed"] for event in events if event["line"].startswith("Timing: ")]
            self.assertEqual(len(said), 2)
            self.assertLess(said[0], said[1])
            # The line said again moves nothing: the run's first frame is the moment it was first said.
            self.assertEqual(json.loads((root / "output/decode-r1/result.json").read_text())["first_frame"], said[0])

    def test_a_decode_baseline_that_cannot_be_launched_says_the_launchs_own_error(self):
        launch = subprocess.Popen

        def refused(argv, *arguments, **options):
            if "--benchmark-decode" in argv:
                raise OSError("the benchmark cannot be launched")
            return launch(argv, *arguments, **options)

        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            environment, argv, _ = self.shared_suite(root)
            with mock.patch.object(bench.subprocess, "Popen", refused), self.assertRaises(OSError) as raised:
                self.run_shared_suite(environment, argv + ["--shared-graph", "--seconds=2", "--repetitions=1"])
            # No process was started: the error is the launch's own, and the run's result is written with it.
            self.assertEqual(str(raised.exception), "the benchmark cannot be launched")
            saved = json.loads((root / "output/decode-r1/result.json").read_text())
            self.assertEqual((saved["valid"], saved["error"]), (False, "the benchmark cannot be launched"))
            self.assertEqual((root / "launches.log").read_text().splitlines(), ["--benchmark-backend"])

    def test_an_error_without_words_is_said_by_its_name(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            environment, argv, _ = self.shared_suite(root)
            environment["FIXTURE_DECODE"] = "never ends"
            environment["FIXTURE_PID"] = str(root / "pid")
            asked = bench.check_cancelled

            def interrupted_once_it_runs():
                if (root / "pid").exists():
                    raise KeyboardInterrupt()
                asked()

            with mock.patch.object(bench, "check_cancelled", interrupted_once_it_runs), \
                 self.assertRaises(KeyboardInterrupt):
                self.run_shared_suite(environment, argv + ["--shared-graph", "--seconds=2", "--repetitions=1",
                                                           "--timeout=5"])
            with self.assertRaises(ProcessLookupError):
                os.kill(int((root / "pid").read_text()), 0)
            saved = json.loads((root / "output/decode-r1/result.json").read_text())
            self.assertEqual((saved["valid"], saved["error"]), (False, "KeyboardInterrupt"))

    def test_an_interrupted_decode_baseline_is_given_its_time_to_end(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            environment, argv, _ = self.shared_suite(root)
            # The benchmark takes a moment to end on the interrupt: the suite waits for it and kills nothing.
            environment["FIXTURE_DECODE"] = "ends slowly"
            environment["FIXTURE_PID"] = str(root / "pid")
            asked = bench.check_cancelled

            def cancelled_once_it_runs():
                if (root / "pid").exists():
                    raise bench.Cancelled(signal.SIGTERM)
                asked()

            with mock.patch.object(bench, "check_cancelled", cancelled_once_it_runs), \
                 self.assertRaises(bench.Cancelled):
                self.run_shared_suite(environment, argv + ["--shared-graph", "--seconds=2", "--repetitions=1",
                                                           "--timeout=5"])
            self.assertEqual((root / "pid.ended").read_text(), "ended")
            with self.assertRaises(ProcessLookupError):
                os.kill(int((root / "pid").read_text()), 0)
            self.cancelled_at_the_baseline(root)

    def test_a_cancelled_decode_baseline_ends_the_benchmark(self):
        # A cancellation that comes while the benchmark decodes ends its whole session and the suite.
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            environment, argv, _ = self.shared_suite(root)
            environment["FIXTURE_DECODE"] = "never ends"
            environment["FIXTURE_PID"] = str(root / "pid")
            asked = bench.check_cancelled

            def cancelled_once_it_runs():
                if (root / "pid").exists():
                    raise bench.Cancelled(signal.SIGTERM)
                asked()

            with mock.patch.object(bench, "check_cancelled", cancelled_once_it_runs), \
                 self.assertRaises(bench.Cancelled):
                self.run_shared_suite(environment, argv + ["--shared-graph", "--seconds=2", "--repetitions=1",
                                                           "--timeout=5"])
            with self.assertRaises(ProcessLookupError):
                os.kill(int((root / "pid").read_text()), 0)
            self.cancelled_at_the_baseline(root)

    def test_a_cancellation_as_the_decode_baseline_ends_is_not_lost(self):
        # The signal comes when the benchmark has printed its last line: its run is not counted as a good one.
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            environment, argv, _ = self.shared_suite(root)
            log = root / "output/decode-r1/stdout.log"

            class Late(bench.Telemetry):
                """The card's counters, with the signal arriving at the look that follows the last line."""

                def amd_sample(self, now):
                    if log.exists() and "Simultaneous decode" in log.read_text():
                        bench.CANCEL_SIGNAL = signal.SIGTERM
                    super().amd_sample(now)

            with mock.patch.object(bench, "CANCEL_SIGNAL", None), mock.patch.object(bench, "Telemetry", Late), \
                 self.assertRaises(bench.Cancelled):
                self.run_shared_suite(environment, argv + ["--shared-graph", "--seconds=2", "--repetitions=1",
                                                           "--timeout=5"])
            self.assertIn("Simultaneous decode: 100.00 FPS", log.read_text())
            self.cancelled_at_the_baseline(root)

    def cancelled_at_the_baseline(self, root):
        saved = json.loads((root / "output/decode-r1/result.json").read_text())
        self.assertEqual((saved["valid"], saved["error"]), (False, "Benchmark cancelled by SIGTERM"))
        self.assertLess(saved["wall_seconds"], 4)
        # The suite stops there: the backend's question and the benchmark, and no stitching case.
        self.assertEqual(len((root / "launches.log").read_text().splitlines()), 2)
        self.assertEqual(json.loads((root / "output/metadata.json").read_text())["status"], "failed")

    def test_the_baselines_counters_are_those_of_the_span_the_benchmark_counted(self):
        made = []

        class Counters(bench.Telemetry):
            """Stands in for the card's counters: a reading every few milliseconds, each under a name of its own."""

            def __init__(self, *arguments):
                super().__init__(*arguments)
                self.done = threading.Event()
                made.append(self)
                self.created = time.monotonic()  # The launch's clock starts right after this.

            def start(self):
                self.kind = "test"
                self.thread = threading.Thread(target=self.read, daemon=True)
                self.thread.start()

            def read(self):
                while not self.done.wait(0.01):
                    with self.lock:
                        self.samples.append({"timestamp": time.monotonic(), f"reading{len(self.samples)}": 1.0})

            def close(self):
                self.done.set()
                self.thread.join()
                super().close()

        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            environment, argv, _ = self.shared_suite(root)
            # A benchmark that says its timed run begins 0.3 s after its start and goes on for 0.8 s more; the
            # suite asks for half a second, of which the first 0.2 s are warmup.
            environment["FIXTURE_DECODE"] = "late timing"
            with mock.patch.object(bench, "Telemetry", Counters), \
                 mock.patch.object(bench, "host_amd_device", return_value=("AMD GPU 0", None)):
                BenchmarkTest.run_suite(self, environment, argv + ["--shared-graph", "--seconds=0.5",
                                                                  "--repetitions=1", "--timeout=30"], warmup=0.4)
            result = json.loads((root / "output/decode-r1/result.json").read_text())
            self.assertTrue(result["valid"], result)
            # The run's first frame is the moment the benchmark said its decoders start, ahead of its first rate.
            self.assertGreater(result["first_frame"], 0.25)
            self.assertLessEqual(result["first_frame"], result["samples"][0]["elapsed"])
            taken = {name: reading["timestamp"] - made[0].created
                     for reading in made[0].samples for name in reading if name != "timestamp"}
            self.assertEqual(set(result["hardware"].values()), {1.0})
            averaged = sorted(taken[name] for name in result["hardware"])
            low, high = result["first_frame"] + 0.2, result["first_frame"] + 0.5
            # Readings from before the warmup's end and from after the timed run are left out ...
            self.assertLess(min(taken.values()), low - 0.1)
            self.assertGreater(max(taken.values()), high + 0.1)
            self.assertGreaterEqual(averaged[0], low - 0.005)
            self.assertLessEqual(averaged[-1], high + 0.005)
            # ... and the ones in between are all there.
            self.assertLess(averaged[0], low + 0.1)
            self.assertGreater(averaged[-1], high - 0.1)
            self.assertEqual(averaged, sorted(moment for moment in taken.values() if averaged[0] <= moment <= averaged[-1]))

    def test_the_program_has_to_be_built(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            environment, argv, cli = self.shared_suite(root)
            cli.unlink()
            stderr = io.StringIO()
            with mock.patch.dict(os.environ, environment, clear=True), mock.patch("sys.stderr", stderr):
                with self.assertRaises(SystemExit):
                    bench.main(argv + ["--shared-graph"])
            self.assertIn(f"Build hstream-cli-one first: missing {cli}", stderr.getvalue())
            self.assertFalse((root / "output").exists())
            self.assertFalse((root / "launches.log").exists())

    def test_the_launchers_suite_runs_as_it_did(self):
        # Without the option an AMD suite is the launcher's: its own benchmark's lines and records, read as
        # they were, its card from its own record, and the other program of the build never started.
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            environment, argv, _ = self.shared_suite(root, one=NOT_RUN, launcher=LAUNCHER_RUNTIME)
            with mock.patch.object(bench, "host_amd_device", side_effect=AssertionError("the launcher names its card")):
                error, text = BenchmarkTest.run_suite(self, environment, argv + ["--seconds=2", "--repetitions=1"])
            self.assertIsNone(error, text)
            launches = (root / "launches.log").read_text().splitlines()
            self.assertEqual(launches[:2], ["--benchmark-backend",
                                            "--benchmark-stitching --game-id=game --enable-sinks=FAKE "
                                            "--time-limit=86400 --options=runtime.amd.gpu_id=0 "
                                            "--options=pipeline.application.perf-measurement-interval-sec=1 "
                                            "--options=stitching.enabled=false"])
            self.assertEqual(len(launches), 8)
            metadata = json.loads((root / "output/metadata.json").read_text())
            self.assertEqual((metadata["gpu_name"], metadata["gpu_type"], metadata["settings"]["shared_graph"]),
                             ("AMD Radeon Test", "amd", False))
            self.assertNotIn("amd_device", metadata["settings"])
            launcher = root / "build/bazel-bin/src/apps/hstream-cli/hstream-cli"
            self.assertEqual((metadata["runtime_hashes"], metadata["plugin_sha256"]),
                             ({str(launcher): bench.digest(launcher)}, None))
            summary = json.loads((root / "output/summary.json").read_text())
            # The launcher's rate is its native pairs over its interval, not its first column.
            self.assertEqual(summary["runs"][0]["fps_per_pair"], 52.0)
            report = (root / "output/REPORT.md").read_text()
            self.assertIn("**52.00 FPS per camera** (synchronized VA pairs).", report)
            self.assertIn("AMD reads synchronized camera pairs through the Program VA readers.", report)
            self.assertNotIn("The shared application on AMD", report)

    def test_the_option_changes_nothing_on_nvidia(self):
        launches = []
        for option in ([], ["--shared-graph"]):
            with tempfile.TemporaryDirectory() as directory:
                root = Path(directory)
                environment, argv = BenchmarkTest.suite(self, root)
                (root / "build/bazel-bin/src/apps/hstream-cli/hstream-cli-one").write_text(NOT_RUN)
                with mock.patch.object(bench, "host_amd_device", side_effect=AssertionError("NVIDIA's card")):
                    error, text = BenchmarkTest.run_suite(self, environment,
                                                          argv + option + ["--seconds=2", "--repetitions=1"])
                self.assertIsNone(error, text)
                launches.append([line.replace(str(root), "ROOT")
                                 for line in (root / "launches.log").read_text().splitlines()])
                metadata = json.loads((root / "output/metadata.json").read_text())
                self.assertEqual(metadata["binary"], str(root / "build/bazel-bin/src/apps/hstream-cli/hstream-cli"))
                self.assertIn("NVIDIA runs unpaced Stitching Calibration", (root / "output/REPORT.md").read_text())
        self.assertEqual(launches[0], launches[1])
        self.assertEqual(len(launches[0]), 7)

    def test_a_rate_line_that_a_record_cut_is_the_one_line_it_is(self):
        # The shared application writes its rate line in pieces, and a record starts on a new line: a record
        # that another thread says between the line's beginning and its rates leaves `**PERF:` on a line by
        # itself, then the record, then the rates. The rates are read as the rate line they are.
        rates = "59.71 (59.61)\t | Video 00:00:23/01:22:57 | Left 01:22:33"
        record = "HSTREAM_AMD_FRAME sequence=1431 time-ns=293875870838"

        def read(lines):
            reader = bench.RateLines()
            return [reader.whole(line) for line in lines]

        # A line that came whole is read as it came: NVIDIA's, the launcher's, a record, any other.
        whole = ["**PERF:  " + rates, "**PERF:  17.50 (16.00) 17.25 (15.00) | Video 00:01", record, "",
                 "**PERF: 50.000 (49.000) | pairs=100 interval-ns=2000000000", "App run successful",
                 "**PERF:  Output FPS (Avg)\tProgress\tRemaining\tETA\tSpeed\t", rates]
        self.assertEqual(read(whole), whole)
        # One record between the two halves, of whatever name, and two with the empty line a record leaves.
        self.assertEqual(read(["**PERF:  ", record, rates]), ["**PERF:  ", record, "**PERF:  " + rates])
        self.assertEqual(read(["**PERF:  ", "HSTREAM_AMD_COMPLETE frames=5 track-observations=0", rates])[2],
                         "**PERF:  " + rates)
        self.assertEqual(read(["**PERF:  ", record, "", record, rates]),
                         ["**PERF:  ", record, "", record, "**PERF:  " + rates])
        self.assertEqual(bench.perf_sample(read(["**PERF:  ", record, rates])[2], 3.0, "shared"),
                         {"elapsed": 3.0, "fps": [59.71]})
        # A beginning that no rates follow is no rate line: what follows is read as it came, a whole rate line
        # too, and rates that come after it stand by themselves, which is no sample.
        for behind in ("App run successful", "**PERF:  " + rates, "Output FPS (Avg)\tProgress\t"):
            self.assertEqual(read(["**PERF:  ", record, behind, rates]), ["**PERF:  ", record, behind, rates])
        self.assertIsNone(bench.perf_sample(read(["**PERF:  ", record, "App run successful", rates])[3], 3.0,
                                            "shared"))
        self.assertIsNone(bench.perf_sample(read(["**PERF:  ", record])[0], 3.0, "shared"))
        # A second beginning behind a first is the one the rates belong to.
        self.assertEqual(read(["**PERF:  ", "**PERF:  ", record, rates])[3], "**PERF:  " + rates)

        # A run of 24 s that says a rate a second, a little over a second apart as the application's timer
        # says them, from its first frame at 10 s, the first 6 s its warm-up: the same samples count whether a
        # line came whole or cut, in the warm-up, at the first counted second or inside the counted span.
        def stamp(second):
            return 10 + (second - 10) * 1.0002

        def samples(cut, reader):
            taken = []
            for second in range(10, 35):
                for line in ["**PERF:  ", record, rates] if second == cut else ["**PERF:  " + rates]:
                    sample = bench.perf_sample(reader(line), stamp(second), "shared")
                    if sample:
                        taken.append(sample)
            return taken

        counted = bench.steady_samples(samples(None, bench.RateLines().whole), 6, 34.1)
        self.assertEqual([sample["elapsed"] for sample in counted], [stamp(second) for second in range(17, 35)])
        for cut in (12, 17, 28):
            with self.subTest(cut=cut):
                self.assertEqual(bench.steady_samples(samples(cut, bench.RateLines().whole), 6, 34.1), counted)
                self.assertEqual(bench.measured_rates(counted, 1, 1, "shared"), [59.71])
        # Read line by line, the cut line is no sample: one counted sample fewer, or a gap of two seconds.
        self.assertEqual(len(bench.steady_samples(samples(17, str), 6, 34.1)), 17)
        with self.assertRaisesRegex(ValueError, "Sampling gap in FPS window"):
            bench.measured_rates(bench.steady_samples(samples(28, str), 6, 34.1), 1, 1, "shared")

    def test_a_suite_reads_a_rate_line_that_a_record_cut(self):
        # A whole suite by the shared application whose every run says one rate line cut by a record: each run
        # has the samples, the counted ones and the rate of a run whose lines came whole, and its log keeps
        # the lines as they came.
        def suite(cut):
            with tempfile.TemporaryDirectory() as directory:
                root = Path(directory)
                environment, argv, _ = self.shared_suite(root)
                if cut:
                    environment["FIXTURE_CUT"] = cut
                error, _ = self.run_shared_suite(environment, argv + ["--shared-graph", "--seconds=2",
                                                                      "--repetitions=1"])
                runs = []
                for case in bench.cases()[1:]:
                    saved = root / "output" / (case.name + "-r1") / "result.json"
                    if saved.exists():
                        run = json.loads(saved.read_text())
                        runs.append((run["valid"], [sample["fps"] for sample in run["samples"]],
                                     [sample["fps"] for sample in run.get("steady_samples", [])], run.get("fps")))
                log = (root / "output" / (bench.cases()[1].name + "-r1") / "stdout.log").read_text()
                return error, runs, log

        error, whole, log = suite(None)
        self.assertIsNone(error)
        self.assertEqual(whole, 6 * [(True, [[60.0], [61.0], [62.0], [63.0], [1.0]], [[61.0], [62.0], [63.0]], 62.0)])
        self.assertNotIn("**PERF:  \n", log)
        # Inside the counted samples; the run's first sample, where its clock starts; two records between.
        for cut, records in (("2 1", 1), ("0 1", 1), ("2 2", 2)):
            with self.subTest(cut=cut):
                error, runs, log = suite(cut)
                self.assertIsNone(error)
                self.assertEqual(runs, whole)
                self.assertEqual(log.count("**PERF:  \nHSTREAM_AMD_FRAME sequence=100 time-ns=2\n"), 1)
                self.assertEqual(log.count("time-ns=2\n"), records)
        # A beginning that no rates follow is no sample: the run has the four that were said, two of them
        # counted, and the suite ends at it.
        error, runs, log = suite("2 1 bare")
        self.assertEqual(str(error), "Fewer than three steady FPS samples; use more --seconds, a smaller "
                                     "--perf-interval or a longer recording")
        self.assertEqual(runs, [(False, [[60.0], [61.0], [63.0], [1.0]], [[61.0], [63.0]], None)])

    def test_the_repeated_pair_suite_names_the_program_itself(self):
        # Master's own suite runs the shared application on AMD with the option or without, by its own lines,
        # and takes its card from the record its runs say.
        # The suite's stand-in says its five samples 0.03 s apart, and a run of 0.3 s counts the ones it has
        # read by its end: on a busy host that can be fewer than the three a run needs. This row's stand-in
        # says them in one write, so the run counts them by their number and not by the clock.
        pause = ', flush=True)\n    time.sleep(0.03)\n'
        self.assertEqual(SUITE_RUNTIME.count(pause), 1)
        at_once = SUITE_RUNTIME.replace(pause, ')\nsys.stdout.flush()\n')
        launches = []
        for option in ([], ["--shared-graph"]):
            with tempfile.TemporaryDirectory() as directory:
                root = Path(directory)
                environment, argv = BenchmarkTest.suite(self, root)
                environment["GPU_TYPE"] = "amd"
                (root / "build/bazel-bin/src/apps/hstream-cli/hstream-cli").write_text(NOT_RUN)
                for tool in ("run.sh", "bazel-bin/src/apps/hstream-cli/hstream-cli-one"):
                    (root / "build" / tool).write_text(at_once)
                plugin = self.videoprep_plugin(root)
                with mock.patch.object(bench, "host_amd_device", side_effect=AssertionError("the record names it")):
                    error, text = BenchmarkTest.run_suite(self, environment, argv + option + [
                        "--stitching-only", "--seconds=0.3", "--repetitions=1"])
                self.assertIsNone(error, text)
                metadata = json.loads((root / "output/metadata.json").read_text())
                self.assertEqual(metadata["plugin_sha256"], bench.digest(plugin))
                launches.append((root / "launches.log").read_text().splitlines())
                self.assertEqual(len(launches[-1]), 6)
                self.assertTrue(all("--benchmark-stitching-only" in line for line in launches[-1]))
        self.assertEqual(launches[0], launches[1])


if __name__ == '__main__':
    unittest.main()
