#!/usr/bin/env python3
import json
import io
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
import os, sys, time
args = sys.argv[1:]
if args == ["--benchmark-backend"]:
    print("nvidia"); sys.exit(0)
# Every launch runs on the suite's private copy, leaves the end of the run to the runner
# and may not create the account's preferences.
assert os.environ["HM_GAME_DIR"] == os.environ["FIXTURE_GAMES"], os.environ["HM_GAME_DIR"]
assert os.environ["HSTREAM_JOB_MANAGED_RUNTIME"] == "1"
assert "--stitching-calibration-only" in args and "--time-limit=86400" in args, args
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
rate = 100 if decode else 60
for value in (rate, rate + 1, rate + 2, rate + 3, 1):
    columns = "%d.00 (%d.00)" % (value, rate)
    print("**PERF: " + (columns + " " + columns if decode else columns), flush=True)
    time.sleep(0.03)
print("App run successful", flush=True)
'''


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
            if case.mode != "decode":
                self.assertIn("--options=stitching.blend_mode=" + case.mode, argv)
                self.assertIn("--options=stitching.minimize_blend=" + str(case.minimize).lower(), argv)
            text = (f"HSTREAM_STITCH_BENCHMARK backend=amd source=va-stereo mode={case.mode} "
                    f"minimize={int(case.minimize)} sink=discard\nHSTREAM_STITCH_BENCHMARK_COMPLETE frames=30")
            bench.validate_log(text, case, "amd")
            with self.assertRaises(ValueError):
                bench.validate_log(text.replace("source=va-stereo", "source=wrong"), case, "amd")
            with self.assertRaises(ValueError):
                bench.validate_log(text.replace("frames=30", "frames=0"), case, "amd")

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
            console.case(bench.Case('alpha', False), 1, 3)
            console.case(bench.Case('alpha', True), 1, 3)
            text = stream.getvalue()
            self.assertEqual('\033[' in text, color)
            self.assertEqual(text.count('Round 1 of 3'), 1)
            self.assertEqual(text.count('Alpha'), 1)
            self.assertIn('blend off', text)
            self.assertIn('blend on', text)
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

    # The panel is drawn at this size, whatever terminal the test itself runs in.
    @mock.patch.dict(os.environ, {'TERM': 'xterm', 'COLUMNS': '120', 'LINES': '40'}, clear=True)
    def test_live_progress_and_failure_restore_terminal(self):
        class Terminal(io.StringIO):
            def isatty(self):
                return True

        def run_row(console):
            """The panel's row for the run in hand, without colour: only the filled part of its bar is drawn."""
            recorder = bench.RichConsole(width=100, record=True, file=io.StringIO(), color_system=None)
            recorder.print(console.render())
            return next(row for row in recorder.export_text().splitlines() if row.startswith('│ Run'))

        stream = Terminal()
        args = SimpleNamespace(game_id='example', repetitions=2, seconds=60, warmup=15)
        console = bench.Console(stream)
        with self.assertRaisesRegex(ValueError, 'fixture failure'):
            with console.watch(args):
                console.case(bench.Case('alpha'), 1, 2)
                console.tick(force=True)
                console.sample([60], '**PERF: 60.00 (60.00)', 10)
                console.tick(force=True)
                # Half a minute after the first frame the warmup is over and the bar is half full.
                console.sample([61], '**PERF: 61.00 (60.00)', 40)
                console.first_frame_at = time.monotonic() - 30
                console.tick(force=True)
                half = run_row(console)
                # Past its length, while the runtime finishes, the bar stays full.
                console.first_frame_at -= 60
                console.tick(force=True)
                full = run_row(console)
                self.assertIn('30/60 s', half)
                self.assertIn('60/60 s', full)
                self.assertGreater(full.count('━'), 20)
                self.assertTrue(abs(2 * half.count('━') - full.count('━')) <= 2, (half, full))
                console.finish({'case': 'alpha-minimize-off', 'mode': 'alpha', 'minimize_blend': False,
                                'repetition': 1, 'wall_seconds': 40, 'fps': 60.5, 'valid': True})
                console.case(bench.Case('alpha', True), 1, 2)
                # The next run's bar starts over.
                self.assertIn('starting', run_row(console))
                console.finish({'case': 'alpha-minimize-on', 'mode': 'alpha', 'minimize_blend': True,
                                'repetition': 1, 'wall_seconds': 3, 'valid': False, 'error': 'fixture failure'})
                raise ValueError('fixture failure')
        text = stream.getvalue()
        for label in ('Run', 'starting', 'Warmup · 15s left', '0/60 s', 'Measuring steady throughput', '30/60 s',
                      '60/60 s', '60.50', 'failed', '1/14',
                      '2 repetitions · each run 60 s from its first frame, the first quarter (15 s) warmup'):
            self.assertIn(label, text)
        self.assertNotIn('90/60 s', text)
        # The panel draws the stages each run uses: the stitcher is the one under test.
        for label in ('DEC ×2', 'NVDEC', 'CUDA · Alpha · minimize off', 'CUDA · Alpha · minimize on', 'discard',
                      'not run: DETECT, TRACK, CROP, ENC'):
            self.assertIn(label, text)
        self.assertIsNone(console.live)
        self.assertIn('\033[?25h', text)  # Cursor restored even when the suite raises.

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
            self.assertIn('CUDA · Alpha · minimize on', '\n'.join(rows(console)))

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
            console.case(bench.Case('alpha', True), 1, 1)
            # The boxes of this run are 55 columns wide with their sink, and the panel's border
            # and padding take four more. One column short of that the pipeline is one line.
            fits = drawn(console, 59)
            self.assertIn('┃ CUDA · Alpha · minimize on ┃', fits)
            self.assertEqual(max(len(row) for row in fits.splitlines()), 59)
            narrow = drawn(console, 58)
            self.assertNotIn('┃', narrow)
            self.assertIn('DEC ×2 (NVDEC) ━▶ [STITCH (CUDA · Alpha', narrow)
        # A stream that cannot show the arrow gets ASCII ones in both forms. Its boxes are two
        # columns narrower, a comma for each middle dot with its spaces, and fit two columns sooner.
        console = bench.Console(Latin())
        with console.watch(args):
            console.case(bench.Case('alpha', True), 1, 1)
            boxes = drawn(console, 57)
            self.assertIn('┃ CUDA, Alpha, minimize on ┃', boxes)
            self.assertRegex(boxes, r'DEC x2 . -> . +STITCH +. -> discard')
            self.assertEqual(max(len(row) for row in boxes.splitlines()), 57)
            line = drawn(console, 56)
            self.assertNotIn('┃', line)
            self.assertIn('DEC x2 (NVDEC) -> [STITCH (CUDA, Alpha', line)
            # And where the terminal is too short for the boxes, however wide it is.
            console.console.height = len(drawn(console, 100).splitlines())
            short = drawn(console, 100)
            self.assertNotIn('┃', short)
            self.assertIn('DEC x2 (NVDEC) -> [STITCH (CUDA, Alpha, minimize on)] -> discard', short)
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
        for label in ('VA-API', 'HIP · Alpha · minimize off'):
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
            console.summary({'decode': {'fps': 100}, 'alpha-minimize-off': {'fps': 60, 'bottleneck': 'GPU limited'},
                             'alpha-minimize-on': {'fps': 75, 'bottleneck': 'GPU limited'}}, Path('/tmp/report.md'))
        text = stream.getvalue()
        self.assertNotIn('\033', text)
        for label in ('Minimize off', 'Minimize on', '+25.0%', 'GPU limited', 'Completed 0/7',
                      'Pipeline: DEC ×2 (NVDEC) ━▶ [STITCH (CUDA)] ━▶ discard · not run: DETECT, TRACK, CROP, ENC',
                      '[stage] is the one being measured; a baseline runs without it.'):
            self.assertIn(label, text)

    def test_unknown_counters_are_not_decoder_proof(self):
        self.assertIn('not established', bench.bottleneck(99, 100, {}))
        self.assertIn('hardware decode', bench.bottleneck(99, 100, {'decoder_percent': 99}))
        self.assertIn('GPU stitching', bench.bottleneck(60, 100, {'gpu_percent': 99}))
        self.assertIn('needs profiling', bench.bottleneck(60, 100, {'gpu_percent': 25}))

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
        self.assertEqual(len(bench.cases()), 7)
        self.assertEqual({(c.mode, c.minimize) for c in bench.cases()[1:]},
                         {(mode, minimized) for mode in bench.MODES for minimized in (False, True)})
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
        bench.validate_log(text, bench.Case('laplacian'))
        with self.assertRaisesRegex(ValueError, 'Unexpected stages'):
            bench.validate_log(text.replace('  sink0', '  tracker\n  sink0'), bench.Case('laplacian'))
        with self.assertRaisesRegex(ValueError, 'successful completion'):
            bench.validate_log(text.replace('App run successful', 'Failed'), bench.Case('laplacian'))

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
            self.assertTrue((root / 'alpha-minimize-off-r1/result.json').is_file())

    GRAPH = ("print('HSTREAM_PIPELINE_MODE mode=stitching-calibration-only', flush=True); "
             "print('Enabled bins: \\n  hmstitcher\\n  source0\\n  source1\\n  sink0', flush=True)")

    def test_a_run_ends_by_the_wall_clock_and_counts_nothing_after_it(self):
        for backend in ('nvidia', 'amd'):
            with self.subTest(backend=backend), tempfile.TemporaryDirectory() as directory:
                root = Path(directory)
                tail = " | pairs=6 interval-ns=100000000" if backend == 'amd' else ''
                start = ("print('HSTREAM_STITCH_BENCHMARK backend=amd source=va-stereo mode=alpha minimize=0 "
                         "sink=discard', flush=True)" if backend == 'amd' else self.GRAPH)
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
            result = json.loads((root / 'alpha-minimize-off-r1/result.json').read_text())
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
                    bench.run_case(args, bench.Case('alpha', True), 1, os.environ, root / 'decode.yaml', {})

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
        for tool in (build / 'run.sh', build / 'bazel-bin/src/apps/hstream-cli/hstream-cli'):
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
            self.assertEqual(summary['summary']['alpha-minimize-on']['fps'], 62)
            self.assertEqual(json.loads((output / 'metadata.json').read_text())['status'], 'complete')
            launches = (root / 'launches.log').read_text().splitlines()
            self.assertEqual(len(launches), 7)
            self.assertEqual(sum('--stitcher-blend-mode=gpu-hard-seam' in line for line in launches), 2)
            self.assertTrue((output / 'games/game/left.mp4').is_symlink())
            self.assertIn('Completed 7/7 runs', text)
            report = (output / 'REPORT.md').read_text()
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
            result = json.loads((root / 'alpha-minimize-off-r1/result.json').read_text())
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
                    result = json.loads((root / 'alpha-minimize-off-r1/result.json').read_text())
                    self.assertFalse(result['valid'])
                    self.assertIn('cancelled', result['error'])
                finally:
                    if parent.poll() is None:
                        parent.kill()
                        parent.wait()


if __name__ == '__main__':
    unittest.main()
