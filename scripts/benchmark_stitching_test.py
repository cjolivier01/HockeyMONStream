#!/usr/bin/env python3
import json
import io
import os
from pathlib import Path
import signal
import subprocess
import struct
import sys
import tempfile
import textwrap
import time
import unittest
from types import SimpleNamespace
from unittest import mock

import yaml

import benchmark_stitching as bench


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
        samples = [{'elapsed': t, 'fps': [fps]} for t, fps in ((0, 0), (10, 80), (11, 70), (15, 60), (16, 20))]
        self.assertEqual(bench.steady_samples(samples, 5), [{'elapsed': 15, 'fps': [60]}])

    def test_midrun_stalls_remain_in_measurement(self):
        samples = [{'elapsed': i, 'fps': [fps]} for i, fps in enumerate((0, 60, 60, 60, 0, 0, 20, 60, 60, 60))]
        measured = bench.steady_samples(samples, 0)
        self.assertEqual(len(measured), 8)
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

    def test_terminal_grouping_and_plain_redirects(self):
        class Terminal(io.StringIO):
            def isatty(self):
                return True

        for stream, color in ((Terminal(), True), (io.StringIO(), False)):
            with mock.patch.dict(os.environ, {'TERM': 'xterm'}, clear=True):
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

    @mock.patch.dict(os.environ, {'TERM': 'xterm'}, clear=True)
    def test_live_progress_and_failure_restore_terminal(self):
        class Terminal(io.StringIO):
            def isatty(self):
                return True

        stream = Terminal()
        args = SimpleNamespace(game_id='example', repetitions=2, seconds=60, warmup=5)
        with mock.patch.dict(os.environ, {'TERM': 'xterm'}, clear=True):
            console = bench.Console(stream)
        with self.assertRaisesRegex(ValueError, 'fixture failure'):
            with console.watch(args):
                console.case(bench.Case('alpha'), 1, 2)
                console.sample([60], '**PERF: 60.00 (60.00) | ETA 00:00:30 | [====----] 50.0%', 10)
                console.tick(force=True)
                console.sample([61], '**PERF: 61.00 (60.00)', 16)
                console.tick(force=True)
                console.finish({'case': 'alpha-minimize-off', 'mode': 'alpha', 'minimize_blend': False,
                                'repetition': 1, 'wall_seconds': 40, 'fps': 60.5, 'valid': True})
                console.case(bench.Case('alpha', True), 1, 2)
                console.finish({'case': 'alpha-minimize-on', 'mode': 'alpha', 'minimize_blend': True,
                                'repetition': 1, 'wall_seconds': 3, 'valid': False, 'error': 'fixture failure'})
                raise ValueError('fixture failure')
        text = stream.getvalue()
        for label in ('Warmup', 'Measuring steady throughput', '50.0%', '00:00:30', '60.50', 'failed', '1/14'):
            self.assertIn(label, text)
        # The panel draws the stages each run uses: the stitcher is the one under test.
        for label in ('DEC ×2', 'NVDEC', 'CUDA · Alpha · minimize off', 'CUDA · Alpha · minimize on', 'discard',
                      'not run: DETECT, TRACK, CROP, ENC'):
            self.assertIn(label, text)
        self.assertIsNone(console.live)
        self.assertIn('\033[?25h', text)  # Cursor restored even when the suite raises.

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
            self.assertEqual(result['fps'], 61.5)
            self.assertEqual(result['hardware'], {})
            self.assertTrue((root / 'alpha-minimize-off-r1/result.json').is_file())

    def test_timeout_retires_owned_process(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            args = self.run_fixture(root, '''
                import os, time
                from pathlib import Path
                Path('fixture.pid').write_text(str(os.getpid()))
                time.sleep(60)
            ''', timeout=2)
            with mock.patch.object(bench.shutil, 'which', return_value=None):
                with self.assertRaisesRegex(ValueError, 'exceeded'):
                    bench.run_case(args, bench.Case('alpha'), 1, os.environ, root / 'decode.yaml', {})
            pid = int((root / 'fixture.pid').read_text())
            with self.assertRaises(ProcessLookupError):
                os.kill(pid, 0)
            result = json.loads((root / 'alpha-minimize-off-r1/result.json').read_text())
            self.assertFalse(result['valid'])

    def test_termination_and_hangup_retire_active_case(self):
        for number in (signal.SIGTERM, signal.SIGHUP):
            with self.subTest(signal=number), tempfile.TemporaryDirectory() as directory:
                root = Path(directory)
                args = self.run_fixture(root, '''
                    import os, time
                    from pathlib import Path
                    Path('fixture.pid').write_text(str(os.getpid()))
                    time.sleep(60)
                ''')
                driver = root / 'driver.py'
                values = {k: str(v) if isinstance(v, Path) else v for k, v in vars(args).items()}
                driver.write_text(textwrap.dedent(f'''
                    import os, sys
                    from pathlib import Path
                    from types import SimpleNamespace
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
