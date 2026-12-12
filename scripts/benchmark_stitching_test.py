#!/usr/bin/env python3
import json
import io
import os
from pathlib import Path
import signal
import subprocess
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
        self.assertEqual(sum(r['fps'][0] for r in measured) / len(measured), 40)

    def test_rotated_and_reflected_source_geometry(self):
        fmt = {'width': 3840, 'height': 2160, 'r_frame_rate': '30/1', 'side_data_list': [{'rotation': -90}]}
        self.assertEqual(bench.display_size(fmt), (2160, 3840))
        overlay = bench.decode_config(Path('/private/game'), [[Path('left.mp4')], [Path('right.mp4')]], [fmt, fmt])
        self.assertEqual(overlay['pipeline']['source0']['stitch-input-width'], 2160)
        self.assertEqual(overlay['pipeline']['streammux']['height'], 3840)
        fmt['side_data_list'] = [{'displaymatrix': '\n00000000: 0 65536 0\n00000001: 65536 0 0\n00000002: 0 0 1073741824\n'}]
        self.assertEqual(bench.display_size(fmt), (2160, 3840))
        fmt['side_data_list'] = [{'rotation': 180}]
        self.assertEqual(bench.display_size(fmt), (3840, 2160))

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

    def test_unknown_counters_are_not_decoder_proof(self):
        self.assertIn('not established', bench.bottleneck(99, 100, {}))
        self.assertIn('hardware decode', bench.bottleneck(99, 100, {'decoder_percent': 99}))
        self.assertIn('GPU stitching', bench.bottleneck(60, 100, {'gpu_percent': 99}))
        self.assertIn('needs profiling', bench.bottleneck(60, 100, {'gpu_percent': 25}))

    def test_matrix_and_decode_overlay_preserve_chapters(self):
        self.assertEqual(len(bench.cases()), 7)
        self.assertEqual({(c.mode, c.minimize) for c in bench.cases()[1:]},
                         {(mode, minimized) for mode in bench.MODES for minimized in (False, True)})
        formats = [{'width': 7680, 'height': 4320, 'r_frame_rate': '60000/1001'}] * 2
        overlay = bench.decode_config(Path('/private/game'), [[Path('a.mp4'), Path('b.mp4')], [Path('c.mp4')]], formats)
        self.assertFalse(overlay['stitching']['enabled'])
        self.assertEqual(overlay['pipeline']['source0']['uri-list'], ['file:///private/game/a.mp4', 'file:///private/game/b.mp4'])
        self.assertEqual(overlay['pipeline']['source0']['camera-fps-d'], 1001)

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
        args = SimpleNamespace(output=root, runner=runner, game_id='game', game=game, seconds=2,
                               gpu_id=0, start_time=None, repetitions=1, timeout=timeout, warmup=0)
        return args

    def test_runner_records_valid_measurement(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            args = self.run_fixture(root, '''
                import time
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
