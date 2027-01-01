#!/usr/bin/env python3
import contextlib
import errno
import io
import os
from pathlib import Path
import platform
import pty
import re
import select
import signal
import subprocess
import sys
import tempfile
import textwrap
import threading
import time
import unittest
from unittest import mock

import benchmark_decode as decode
import benchmark_stitching as bench

PLAYLISTS = ['Camera left: 2 chapter(s), starting at /games/example/GX010001.MP4',
             'Camera right: 1 chapter(s), starting at /games/example/GX010002.MP4']
PROGRESS = ['Camera left: decoded 40 frames, 40.00 FPS', 'Camera right: decoded 45 frames, 45.00 FPS']
RESULTS = ['Camera left: 100 frames in 2.500 s, 40.00 FPS',
           'Camera right: 100 frames in 2.400 s, 41.67 FPS',
           'Total: 2 cameras, 200 frames in 2.500 s',
           'Simultaneous decode: 40.00 FPS (slowest camera: left)']
# A timed run: what the benchmark says as its decoders start, a camera inside its warmup
# and one past it, whose count has started again from the end of the warmup.
TIMING = 'Timing: 60 s per camera, the first 15 s not counted (warmup)'
WARMING = 'Camera left: decoded 4000 frames, 200.00 FPS (warmup)'
MEASURING = 'Camera right: decoded 450 frames, 225.00 FPS'
# The header the script puts above a run: its GPU stages, with the one under test in brackets.
HEADER = ['Pipeline: [DEC (NVDEC · one per camera)] ━▶ discard · not run: STITCH, DETECT, TRACK, CROP, ENC',
          '          [stage] is the one being measured.']
# The same line for a stream that cannot show its arrow.
ASCII_HEADER = ['Pipeline: [DEC (NVDEC, one per camera)] -> discard, not run: STITCH, DETECT, TRACK, CROP, ENC',
                HEADER[1]]
NOTE = 'plugin note on stdout [not markup]'
FAILURE = 'Decode benchmark: /games/example/GX020001.MP4: damaged chapter'
# What hstream-cli --benchmark-decode writes, with a line on each stream that the display does not know.
COMPLETE = f'''
    import sys, time
    for line in {PLAYLISTS!r}:
        print(line, flush=True)
    print('driver note on stderr', file=sys.stderr, flush=True)
    for line in {PROGRESS + [NOTE]!r}:
        print(line, flush=True)
    time.sleep(0.2)
    for line in {RESULTS!r}:
        print(line, flush=True)
'''
# Both cameras have reported when the second chapter of one turns out to be damaged.
FAILING = f'''
    import sys
    for line in {PLAYLISTS + PROGRESS!r}:
        print(line, flush=True)
    print({FAILURE!r}, file=sys.stderr, flush=True)
    raise SystemExit(3)
'''
ARGUMENTS = ['--benchmark-decode', 'example', '--frames=100']
SGR = re.compile(r'\033\[[\d;]*m')
# Longer than any wait in this file: a run that is not stopped does not end by itself.
FOREVER = 300


def waiting(root, then=''):
    """A run that reports once, records its pid and then decodes without end."""
    return f'''
        import os, time
        from pathlib import Path
        for line in {PLAYLISTS + PROGRESS[1:]!r}:
            print(line, flush=True)
        Path({str(root / 'fixture.pid')!r}).write_text(str(os.getpid()))
        {then}
        time.sleep({FOREVER})
    '''


class Terminal(io.StringIO):
    def isatty(self):
        return True


def environment(**changes):
    """The caller's environment as a colour terminal, whatever the test itself runs in."""
    dropped = ('NO_COLOR', 'GPU_TYPE', 'FORCE_COLOR', 'TTY_COMPATIBLE', 'TTY_INTERACTIVE', 'PYTHONIOENCODING')
    kept = {name: value for name, value in os.environ.items() if name not in dropped}
    return {**kept, 'TERM': 'xterm', 'COLUMNS': '100', 'LINES': '40', **changes}


def fixture(root, body, backend=''):
    """A stand-in for hstream-cli where --runner looks for it, answering the backend check."""
    binary = root / 'bazel-bin/src/apps/hstream-cli/hstream-cli'
    binary.parent.mkdir(parents=True)
    binary.write_text('#!/usr/bin/env python3\nimport sys\nif sys.argv[1:] == ["--benchmark-backend"]:\n'
                      f'    {backend or "pass"}\n    print("nvidia")\n    raise SystemExit\n' + textwrap.dedent(body))
    binary.chmod(0o755)
    (root / 'run.sh').touch()
    return binary


# A start as a shell's, with the hangup at its default. The test itself may run under nohup,
# and a hangup the caller ignores is one the script leaves ignored.
SHELL = [sys.executable, '-c',
         'import os, signal, sys\nsignal.signal(signal.SIGHUP, signal.SIG_DFL)\nos.execv(sys.argv[1], sys.argv[1:])']


def script(root, *options):
    """The script itself, pointed at the stand-in build beside root/run.sh, counting frames unless told otherwise."""
    return [sys.executable, decode.__file__, '--game-id', 'example', *(options or ('--frames=100',)), '--runner',
            str(root / 'run.sh')]


def gone(pid):
    """Whether a process has ended; one that only waits to be reaped has."""
    deadline = time.monotonic() + 10
    while time.monotonic() < deadline:
        try:
            os.kill(pid, 0)
            if Path(f'/proc/{pid}/stat').read_text().rpartition(')')[2].split()[0] == 'Z':
                return True
        except (ProcessLookupError, FileNotFoundError):
            return True
        time.sleep(0.02)
    return False


def kept(text):
    """What stays on the terminal: everything written once the live table has gone."""
    return text[text.rindex('\033[?25h'):]


def kept_live(text):
    """The live table as last drawn."""
    return text[text.rindex('╭'):]


def plain(text):
    return SGR.sub('', text)


class ScriptRun:
    """The script itself with a pseudo-terminal for stdout, as `make benchmark-decode` has in a shell."""

    def __init__(self, root, stderr=None, options=(), **changes):
        self.root = root
        self.master, slave = pty.openpty()
        self.process = subprocess.Popen(
            SHELL + script(root, *options), cwd=root, env=environment(GPU_TYPE='nvidia', **changes),
            stdin=subprocess.DEVNULL, stdout=slave, stderr=slave if stderr is None else stderr)
        os.close(slave)
        self.chunks = []
        self.reader = threading.Thread(target=self.read, daemon=True)
        self.reader.start()

    def read(self):
        while True:
            try:
                data = os.read(self.master, 65536)
            except OSError:  # EIO: every writer has closed the terminal.
                return
            if not data:
                return
            self.chunks.append(data)

    def shown(self):
        return b''.join(self.chunks).decode('utf-8', errors='replace')

    def decoding(self):
        """Wait until the child is decoding and its count is on screen; return its pid."""
        deadline = time.monotonic() + 30
        while time.monotonic() < deadline and not ((self.root / 'fixture.pid').exists() and '45/100' in self.shown()):
            time.sleep(0.02)
        assert (self.root / 'fixture.pid').exists() and '45/100' in self.shown(), self.shown()
        return int((self.root / 'fixture.pid').read_text())

    def finish(self):
        try:
            status = self.process.wait(timeout=30)
        finally:
            if self.process.poll() is None:
                self.process.kill()
                self.process.wait()
        self.reader.join(timeout=10)
        os.close(self.master)
        return status, self.shown()


class DecodeDisplayTest(unittest.TestCase):
    def setUp(self):
        patcher = mock.patch.dict(os.environ, environment(), clear=True)
        patcher.start()
        self.addCleanup(patcher.stop)
        # main() runs in this process in some tests. Reaching its exec would replace the test
        # run with the stand-in, which exits 0: every test after it would silently not run.
        patcher = mock.patch.object(decode.os, 'execv', side_effect=AssertionError('main() went on to exec'))
        self.execv = patcher.start()
        self.addCleanup(patcher.stop)

    def display(self, stream, limit=100, **timing):
        return decode.Display(bench.Console(stream), 'Hardware decode benchmark · example · nvidia · host', limit,
                              **timing)

    def test_records_become_live_rows_then_a_results_table(self):
        stream = Terminal()
        display = self.display(stream)
        display.start()
        for line in PLAYLISTS + PROGRESS:
            display.line(line)
        display.tick(force=True)
        live = stream.getvalue()
        for label in ('Hardware decode benchmark · example · nvidia · host', 'Elapsed 0:00', 'Average FPS', '85/200',
                      'Ctrl+C stops the decoders', PLAYLISTS[0], PLAYLISTS[1]):
            self.assertIn(label, live)
        # A live row is the camera's own record: its chapters, its count against the limit, its rate.
        rows = {cells[0]: cells[1:] for cells in (line.strip('│ ').split() for line in plain(live).splitlines())
                if cells and cells[0] in ('left', 'right')}
        self.assertEqual(rows, {'left': ['2', '40/100', '40.00', 'decoding'],
                                'right': ['1', '45/100', '45.00', 'decoding']})
        self.assertNotIn('Camera left: decoded', live)  # Folded into its row, not repeated as a line.
        self.assertIn('\033[?25l', live)
        for line in RESULTS:
            display.line(line)
        display.stop(True)
        self.assertIsNone(display.live)
        final = kept(stream.getvalue())
        # The live table is erased, line by line, as the display closes; only the results stay.
        erased = final[:final.index('Hardware decode results')]
        self.assertGreaterEqual(erased.count('\033[1A\033[2K'), 6, repr(erased))
        for label in ('Hardware decode results', 'Chapters', 'Seconds', RESULTS[2], RESULTS[3]):
            self.assertIn(label, final)
        # Each camera's row carries the digits of its own record, as the benchmark wrote them.
        rows = {cells[0]: cells[1:] for cells in
                (re.findall(r'[\w.]+', line) for line in plain(final).splitlines())
                if cells and cells[0] in ('left', 'right')}
        self.assertEqual(rows, {'left': ['2', '100', '2.500', '40.00'], 'right': ['1', '100', '2.400', '41.67']})

    def test_a_camera_is_starting_until_its_first_record_and_done_at_its_result(self):
        stream = Terminal()
        display = self.display(stream)
        display.start()
        self.assertIn('Starting the decoders', plain(stream.getvalue()))
        for line in PLAYLISTS:
            display.line(line)
        display.tick(force=True)
        panel = plain(kept_live(stream.getvalue()))
        self.assertRegex(panel, r'left +2 +0/100 +— +starting')
        self.assertNotIn('Starting the decoders', panel)
        display.line(PROGRESS[1])
        display.line(RESULTS[0])
        display.tick(force=True)
        panel = plain(kept_live(stream.getvalue()))
        self.assertRegex(panel, r'left +2 +100/100 +40\.00 +done')
        self.assertRegex(panel, r'right +1 +45/100 +45\.00 +decoding')
        display.stop(False)

    def test_frame_bar_is_drawn_only_for_a_bounded_run(self):
        for limit, bar in ((None, False), (100, True)):
            with self.subTest(limit=limit):
                stream = Terminal()
                display = self.display(stream, limit=limit)
                display.start()
                for line in PLAYLISTS[:1] + PROGRESS[:1]:
                    display.line(line)
                display.tick(force=True)
                display.stop(False)
                text = plain(stream.getvalue())
                self.assertIn('decoding', text)
                self.assertEqual('Frames ━' in text, bar)
                self.assertEqual('40/100' in text, bar)

    def test_warmup_records_show_a_camera_warming_up_then_measuring(self):
        stream = Terminal()
        display = self.display(stream, limit=None, seconds=60)
        display.start()
        for line in PLAYLISTS + [TIMING, WARMING, MEASURING]:
            display.line(line)
        display.tick(force=True)
        live = stream.getvalue()
        # Each row is the camera's own record: the run so far inside the warmup, the counted part after it.
        rows = {cells[0]: ' '.join(cells[1:]) for cells in
                (line.strip('│ ').split() for line in plain(live).splitlines())
                if cells and cells[0] in ('left', 'right')}
        self.assertEqual(rows, {'left': '2 4000 200.00 warming up', 'right': '1 450 225.00 measuring'})
        self.assertIn(TIMING, live)  # What the run counts stays in the scrollback, as the benchmark said it.
        # A timed run has a time bar and no frame bar.
        self.assertIn('Time ━', plain(live))
        self.assertIn('0/60 s', plain(live))
        self.assertNotIn('Frames ━', plain(live))
        display.line('Camera left: decoded 900 frames, 225.00 FPS')
        display.tick(force=True)
        self.assertRegex(plain(kept_live(stream.getvalue())), r'left +2 +900 +225\.00 +measuring')
        for line in RESULTS:
            display.line(line)
        display.stop(True)
        self.assertIn('Hardware decode results', kept(stream.getvalue()))
        # A run that is not timed has no warmup, and nothing to tell apart: a camera is decoding.
        stream = Terminal()
        display = self.display(stream, limit=None)
        display.start()
        for line in PLAYLISTS[:1] + PROGRESS[:1]:
            display.line(line)
        display.tick(force=True)
        display.stop(False)
        self.assertRegex(plain(stream.getvalue()), r'left +2 +40 +40\.00 +decoding')
        self.assertNotIn('Time ━', plain(stream.getvalue()))

    def test_time_bar_counts_from_the_timing_record_on_the_display_s_clock(self):
        stream = Terminal()
        display = self.display(stream, limit=None, seconds=60)
        display.start()
        display.line(PLAYLISTS[0])
        display.tick(force=True)
        self.assertNotIn('Time ━', plain(stream.getvalue()))  # The decoders have not started.
        with mock.patch.object(decode.time, 'monotonic', return_value=1000.0):
            display.line(TIMING)
        for now, shown in ((1023.7, '23/60 s'), (1059.9, '59/60 s'), (1100.0, '60/60 s')):
            with mock.patch.object(decode.time, 'monotonic', return_value=now):
                display.tick(force=True)
            self.assertIn(shown, plain(kept_live(stream.getvalue())))
        display.stop(False)
        # A run's length need not be a whole number of seconds.
        stream = Terminal()
        display = self.display(stream, limit=None, seconds=7.5)
        display.start()
        with mock.patch.object(decode.time, 'monotonic', return_value=1000.0):
            display.line('Timing: 7.5 s per camera, the first 1.875 s not counted (warmup)')
        for now, shown in ((1003.2, '3/7.5 s'), (1009.0, '7/7.5 s')):
            with mock.patch.object(decode.time, 'monotonic', return_value=now):
                display.tick(force=True)
            self.assertIn(shown, plain(kept_live(stream.getvalue())))
        display.stop(False)

    def test_a_terminal_too_narrow_for_a_table_gets_the_native_records(self):
        timing = [TIMING, WARMING, MEASURING]
        # How wide the results table is when nothing narrows it.
        stream = Terminal()
        display = self.display(stream, limit=None, seconds=60)
        for line in PLAYLISTS + RESULTS:
            display.line(line)
        display.stop(True)
        natural = max(len(line) for line in plain(stream.getvalue()).splitlines() if line.startswith('╭'))
        self.assertTrue(40 < natural < 60, natural)
        for width in range(24, 72):
            with self.subTest(width=width), mock.patch.dict(os.environ, {'COLUMNS': str(width)}):
                stream = Terminal()
                display = self.display(stream, limit=None, seconds=60)
                display.start()
                for line in PLAYLISTS + timing:
                    display.line(line)
                display.tick(force=True)
                # The rows are a table where it fits and the benchmark's own records where it does not.
                panel = plain(kept_live(stream.getvalue()))
                rows = '\n'.join(line for line in panel.splitlines() if 'Ctrl+C' not in line and 'Time ' not in line)
                self.assertNotIn('…', rows)
                if width >= 61:
                    self.assertRegex(rows, r'left +2 +4000 +200\.00 +warming up')
                    self.assertRegex(rows, r'right +1 +450 +225\.00 +measuring')
                    self.assertNotIn('decoded', rows)
                else:
                    self.assertNotIn('Average FPS', rows)
                    folded = ' '.join(re.sub(r'[│\s]+', ' ', rows).split())
                    for record in (WARMING, MEASURING):
                        self.assertIn(record, folded)
                mark = len(stream.getvalue())
                for line in RESULTS:
                    display.line(line)
                display.stop(True)
                final = plain(stream.getvalue()[mark:])
                final = final[final.rindex('\033[?25h') if '\033[?25h' in final else 0:]
                self.assertNotIn('…', final)
                # The results are a table where it fits whole, and the native result lines where it does not.
                self.assertEqual('Hardware decode results' in final, width >= natural)
                self.assertEqual(RESULTS[0] in ' '.join(final.split()), width < natural)
                for cell in ('2.500', '40.00', '2.400', '41.67'):
                    self.assertIn(cell, final)
                for line in RESULTS[2:]:
                    self.assertIn(line, ' '.join(final.split()))
        # A camera with no record yet is named with its state.
        with mock.patch.dict(os.environ, {'COLUMNS': '40'}):
            stream = Terminal()
            display = self.display(stream, limit=None, seconds=60)
            display.start()
            display.line(PLAYLISTS[0])
            display.tick(force=True)
            self.assertIn('Camera left: starting', plain(kept_live(stream.getvalue())))
            display.stop(False)

    def test_header_and_panel_draw_the_decoders_as_the_stage_under_test(self):
        stream = Terminal()
        display = self.display(stream)
        display.start()
        opening = stream.getvalue()
        header = plain(opening[:opening.index('╭')])
        self.assertEqual(header.splitlines()[2:4], HEADER)
        self.assertNotIn('baseline', header)  # This benchmark has none to speak of.
        # The decoders are the stage under test: in brackets on the line, in its own colour in both drawings.
        self.assertRegex(opening, r'\033\[1;35m\[DEC')
        # Until the benchmark names the cameras the panel says one decoder each; then how many.
        self.assertIn('NVDEC · one per camera', plain(opening))
        self.assertNotIn('DEC ×', plain(opening))
        for line in PLAYLISTS:
            display.line(line)
        display.tick(force=True)
        panel = kept_live(stream.getvalue())
        self.assertRegex(panel, r'\033\[1;35mDEC ×2')
        self.assertRegex(plain(panel), r'┃ DEC ×2 ┃ ━▶ discard')
        self.assertIn('not run: STITCH, DETECT, TRACK, CROP, ENC', plain(panel))
        display.stop(False)
        # Each backend names its own decoder.
        stream = Terminal()
        display = decode.Display(bench.Console(stream), 'title', backend='amd')
        display.start()
        display.stop(False)
        self.assertIn('Pipeline: [DEC (VA-API · one per camera)] ━▶ discard', plain(stream.getvalue()))

    def test_elapsed_time_is_the_display_s_own_clock(self):
        stream = Terminal()
        display = self.display(stream)
        display.start()
        display.started = 1000.0
        with mock.patch.object(decode.time, 'monotonic', return_value=1065.0):
            display.tick(force=True)
        display.stop(False)
        self.assertIn('Elapsed 1:05', stream.getvalue())

    def test_refresh_is_capped_at_twice_a_second(self):
        display = self.display(Terminal())
        with mock.patch.object(decode.time, 'monotonic', return_value=100.0):
            display.start()
        with mock.patch.object(display.live, 'update') as update, mock.patch.object(decode.time, 'monotonic') as clock:
            # The half second counts from the first frame, drawn when the display starts.
            for now, drawn in ((100.0, 0), (100.2, 0), (100.49, 0), (100.5, 1), (100.9, 1), (101.0, 2)):
                clock.return_value = now
                display.tick()
                self.assertEqual(update.call_count, drawn, now)
        display.stop(False)

    def test_reader_loop_rebuilds_the_table_without_a_rendering_thread(self):
        with tempfile.TemporaryDirectory() as directory:
            # Two hundred records and forty unknown lines in about a second.
            binary = fixture(Path(directory), f'''
                import time
                for line in {PLAYLISTS!r}:
                    print(line, flush=True)
                for count in range(1, 201):
                    print(f'Camera left: decoded {{count}} frames, 40.00 FPS', flush=True)
                    if not count % 5:
                        print(f'plugin line {{count}}', flush=True)
                    time.sleep(0.005)
                for line in {RESULTS!r}:
                    print(line, flush=True)
            ''')
            display = self.display(Terminal())
            before = set(threading.enumerate())
            builds = []
            build = decode.Display.render

            def render(self):
                builds.append((time.monotonic(), threading.current_thread(), set(threading.enumerate()) - before))
                return build(self)

            with mock.patch.object(decode.Display, 'render', render):
                began = time.monotonic()
                status = decode.supervise([str(binary)] + ARGUMENTS, display, True)
                elapsed = time.monotonic() - began
        self.assertEqual(status, 0)
        self.assertGreater(elapsed, 1.0)
        # The first frame, then one rebuild per half second of the run at most.
        self.assertGreaterEqual(len(builds), 2)
        self.assertLessEqual(len(builds), 1 + int(elapsed / 0.5))
        moments = [moment for moment, _, _ in builds]
        self.assertTrue(all(later - earlier >= 0.49 for earlier, later in zip(moments, moments[1:])), moments)
        self.assertEqual({thread for _, thread, _ in builds}, {threading.main_thread()})
        self.assertEqual([started for _, _, started in builds if started], [])  # No thread was started to draw.

    def test_supervised_run_keeps_other_lines_and_reports_success(self):
        with tempfile.TemporaryDirectory() as directory:
            binary = fixture(Path(directory), COMPLETE)
            stream = Terminal()
            status = decode.supervise([str(binary)] + ARGUMENTS, self.display(stream), True)
        self.assertEqual(status, 0)
        text = stream.getvalue()
        # Neither stream's other lines are swallowed, and brackets are not read as markup.
        for label in ('driver note on stderr', NOTE, PLAYLISTS[0]):
            self.assertIn(label, text)
        for label in ('Hardware decode results', RESULTS[2], RESULTS[3]):
            self.assertIn(label, kept(text))
        self.assertEqual(text.count('\033[?25l'), text.count('\033[?25h'))

    def test_failing_child_keeps_its_status_diagnostic_and_every_camera_s_last_count(self):
        with tempfile.TemporaryDirectory() as directory:
            binary = fixture(Path(directory), FAILING)
            stream = Terminal()
            status = decode.supervise([str(binary)] + ARGUMENTS, self.display(stream), True)
        self.assertEqual(status, 3)
        text = stream.getvalue()
        self.assertIn(FAILURE, text)
        for line in PROGRESS:
            self.assertIn(line, kept(text))
        self.assertNotIn('Hardware decode results', text)
        self.assertEqual(text.count('\033[?25l'), text.count('\033[?25h'))

    def test_a_run_that_fails_after_its_summary_keeps_the_summary(self):
        with tempfile.TemporaryDirectory() as directory:
            binary = fixture(Path(directory), f'''
                for line in {PLAYLISTS + RESULTS!r}:
                    print(line, flush=True)
                raise SystemExit(1)
            ''')
            stream = Terminal()
            status = decode.supervise([str(binary)] + ARGUMENTS, self.display(stream), True)
        self.assertEqual(status, 1)
        for line in RESULTS:
            self.assertIn(line, kept(stream.getvalue()))
        self.assertNotIn('Hardware decode results', stream.getvalue())

    def test_a_terminal_that_has_gone_leaves_the_hangup_as_the_outcome(self):
        class Hangup(Terminal):
            def write(self, text):
                # The terminal is lost in the same instant the hangup arrives.
                if bench.CANCEL_SIGNAL is not None:
                    raise OSError(errno.EIO, 'terminal closed')
                return super().write(text)

        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            binary = fixture(root, waiting(root))
            stream = Hangup()
            display = self.display(stream)
            streams = sys.stdout, sys.stderr

            def hang_up():
                deadline = time.monotonic() + 10
                while not (root / 'fixture.pid').exists() and time.monotonic() < deadline:
                    time.sleep(0.02)
                bench.CANCEL_SIGNAL = signal.SIGHUP

            closer = threading.Thread(target=hang_up)
            try:
                closer.start()
                # Closing the display meets the dead terminal; the signal is still what ended the run.
                with self.assertRaises(bench.Cancelled) as raised:
                    decode.supervise([str(binary)] + ARGUMENTS, display, True)
            finally:
                closer.join()
                bench.CANCEL_SIGNAL = None
            self.assertEqual(raised.exception.number, signal.SIGHUP)
            self.assertTrue(gone(int((root / 'fixture.pid').read_text())))
            self.assertEqual((sys.stdout, sys.stderr), streams)  # Rich's redirection is undone as well.

    def test_a_frame_the_terminal_refuses_still_shows_the_cursor_again(self):
        class Refusing(Terminal):
            refuse = False

            def write(self, text):
                if self.refuse and text != '\033[?25h':
                    raise UnicodeEncodeError('latin-1', text or ' ', 0, 1, 'ordinal not in range')
                return super().write(text)

        stream = Refusing()
        display = self.display(stream)
        display.start()
        stream.refuse = True
        with self.assertRaises(UnicodeEncodeError):
            display.stop(False)
        self.assertIsNone(display.live)
        self.assertTrue(stream.getvalue().endswith('\033[?25h'))

    def test_a_helper_holding_the_pipes_cannot_hold_the_display_open(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            binary = fixture(root, f'''
                import subprocess, sys
                from pathlib import Path
                helper = subprocess.Popen([sys.executable, '-c', 'import time; time.sleep({FOREVER})'])
                Path({str(root / 'helper.pid')!r}).write_text(str(helper.pid))
                for line in {PLAYLISTS + RESULTS!r}:
                    print(line, flush=True)
                sys.stdout.write('last words without a newline')
                sys.stdout.flush()
            ''')
            stream = Terminal()
            began = time.monotonic()
            with mock.patch.object(decode, 'DRAIN_SECONDS', 0.5):
                status = decode.supervise([str(binary)] + ARGUMENTS, self.display(stream), True)
            self.assertEqual(status, 0)
            self.assertLess(time.monotonic() - began, 20)
            self.assertIn(RESULTS[3], kept(stream.getvalue()))
            self.assertIn('last words without a newline', stream.getvalue())  # The cut drain's partial line.
            self.assertTrue(gone(int((root / 'helper.pid').read_text())))

    def test_display_needs_a_terminal_that_can_draw_it(self):
        def drawn(color=True, dumb=False, encoding='utf-8'):
            console = mock.Mock(color=color, console=mock.Mock(is_dumb_terminal=dumb))
            with mock.patch.object(bench, 'CONSOLE', console), \
                 mock.patch.object(sys, 'stdout', mock.Mock(encoding=encoding)):
                return decode.terminal_display()

        self.assertTrue(drawn())
        self.assertTrue(drawn(encoding='UTF8'))
        self.assertFalse(drawn(color=False))            # Redirected, NO_COLOR or TERM=dumb.
        self.assertFalse(drawn(dumb=True))              # TERM=unknown: Rich would draw nothing.
        self.assertFalse(drawn(encoding='iso8859-1'))   # The table's characters cannot be written.
        self.assertFalse(drawn(encoding=None))

    def test_only_a_terminal_stderr_is_drawn_above_the_table(self):
        for stream, captured in ((Terminal(), True), (io.StringIO(), False), (None, False)):
            with self.subTest(stderr=type(stream).__name__), tempfile.TemporaryDirectory() as directory:
                root = Path(directory)
                fixture(root, COMPLETE)
                with mock.patch.object(sys, 'argv', script(root)[1:]), mock.patch.object(sys, 'stderr', stream), \
                     mock.patch.dict(os.environ, {'GPU_TYPE': 'nvidia'}), \
                     mock.patch.object(decode, 'terminal_display', return_value=True), \
                     mock.patch.object(decode, 'supervise', return_value=0) as supervise:
                    decode.main()
                command, display, capture_stderr = supervise.call_args.args
                self.assertEqual(command[1:], ARGUMENTS)
                self.assertEqual((display.limit, display.seconds, display.backend), (100, 0, 'nvidia'))
                self.assertIs(capture_stderr, captured)

    def test_display_is_told_how_the_run_is_timed(self):
        for options, expected in (((), (None, 60)), (('--seconds=30',), (None, 30)), (('--seconds=7.5',), (None, 7.5)),
                                  (('--seconds=0',), (None, 0)), (('--frames=100',), (100, 0))):
            with self.subTest(options=options), tempfile.TemporaryDirectory() as directory:
                root = Path(directory)
                fixture(root, COMPLETE)
                argv = script(root, *(options or ('--game-id=example',)))[1:]
                with mock.patch.object(sys, 'argv', argv), mock.patch.dict(os.environ, {'GPU_TYPE': 'amd'}), \
                     mock.patch.object(bench, 'check_backend'), \
                     mock.patch.object(decode, 'terminal_display', return_value=True), \
                     mock.patch.object(decode, 'supervise', return_value=0) as supervise:
                    decode.main()
                display = supervise.call_args.args[1]
                self.assertEqual((display.limit, display.seconds), expected)
                self.assertEqual(display.backend, 'amd')
                self.assertFalse(hasattr(display, 'warmup'))  # The benchmark's quarter, not the display's.

    def test_a_signal_just_before_the_exec_cancels_a_redirected_run(self):
        def arriving(number):
            bench.CANCEL_SIGNAL = number

        @contextlib.contextmanager
        def redirected(root, drawing):
            """main()'s surroundings for a run whose output is not a terminal; yields what it writes."""
            with mock.patch.object(sys, 'argv', script(root)[1:]), \
                 mock.patch.dict(os.environ, {'GPU_TYPE': 'nvidia'}), \
                 mock.patch.object(sys, 'stdout', io.StringIO()) as output, \
                 mock.patch.object(decode, 'terminal_display', side_effect=drawing):
                yield output

        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            fixture(root, COMPLETE)
            try:
                # While the script works out whether to draw: the check after it catches the signal.
                with redirected(root, lambda: arriving(signal.SIGINT)) as output, \
                     self.assertRaises(bench.Cancelled) as raised:
                    decode.main()
                self.assertEqual((raised.exception.number, output.getvalue()), (signal.SIGINT, ''))
                # Just after that check, while its handlers are still in place: one more check follows them.
                checks, check = [], bench.check_cancelled

                def checked():
                    check()
                    checks.append(1)
                    if len(checks) == 1:
                        arriving(signal.SIGTERM)

                with redirected(root, lambda: False) as output, \
                     mock.patch.object(bench, 'check_cancelled', side_effect=checked), \
                     self.assertRaises(bench.Cancelled) as raised:
                    decode.main()
                self.assertEqual((raised.exception.number, output.getvalue(), len(checks)), (signal.SIGTERM, '', 1))
            finally:
                bench.CANCEL_SIGNAL = None
            self.execv.assert_not_called()
            # With no signal, the same redirected run prints its header and execs the benchmark.
            with redirected(root, lambda: False) as output, self.assertRaisesRegex(AssertionError, 'went on to exec'):
                decode.main()
            # This stand-in for stdout names no encoding, so the header's arrow is the ASCII one.
            self.assertEqual(output.getvalue().splitlines(), ['Benchmarking nvidia hardware decode'] + ASCII_HEADER)
            binary, command = self.execv.call_args.args
            self.assertEqual(command, [str(binary)] + ARGUMENTS)

    def test_a_dead_stream_cannot_change_the_exit_status(self):
        read, write = os.pipe()
        os.close(read)
        with os.fdopen(write, 'w') as stream:
            stream.write('a frame nobody can take')
            with self.assertRaises(BrokenPipeError):
                stream.flush()
            with mock.patch.object(sys, 'stdout', stream), mock.patch.object(sys, 'stderr', None):
                decode.detach_dead_streams()
            stream.flush()  # What was buffered now goes nowhere, without an error.


class DecodeScriptTest(unittest.TestCase):
    def test_terminal_run_draws_the_live_table_and_results(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            fixture(root, COMPLETE)
            status, text = ScriptRun(root).finish()
        self.assertEqual(status, 0, text)
        for label in ('Hardware decode benchmark · example · nvidia', 'Ctrl+C stops the decoders',
                      'driver note on stderr', NOTE):
            self.assertIn(label, text)
        for label in ('Hardware decode results', RESULTS[2], RESULTS[3]):
            self.assertIn(label, kept(text))
        self.assertNotIn('Benchmarking nvidia hardware decode', text)
        self.assertEqual(text.count('\033[?25l'), text.count('\033[?25h'))

    def test_redirected_output_is_the_native_lines(self):
        native = PLAYLISTS + PROGRESS + [NOTE] + RESULTS
        lines = ['Benchmarking nvidia hardware decode'] + HEADER + native
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            fixture(root, COMPLETE)
            run = subprocess.run(script(root), env=environment(GPU_TYPE='nvidia'), stdin=subprocess.DEVNULL,
                                 capture_output=True, text=True, timeout=30)
            # The script's header, then what the benchmark wrote, line for line.
            self.assertEqual((run.returncode, run.stdout, run.stderr),
                             (0, '\n'.join(lines) + '\n', 'driver note on stderr\n'))
            # A terminal that asks for no colour, cannot be redrawn or cannot show the table's
            # characters gets those lines and not the display.
            for changes in ({'NO_COLOR': '1'}, {'TERM': 'dumb'}, {'TERM': 'unknown'},
                            {'PYTHONIOENCODING': 'latin-1'}):
                with self.subTest(changes=changes):
                    status, text = ScriptRun(root, **changes).finish()
                    self.assertEqual(status, 0, text)
                    self.assertNotIn('\033', text)
                    # One that cannot show the pipeline's arrow gets the line in ASCII.
                    header = ASCII_HEADER if 'PYTHONIOENCODING' in changes else HEADER
                    self.assertEqual(sorted(text.replace('\r\n', '\n').splitlines()),
                                     sorted(lines[:1] + header + native + ['driver note on stderr']))

    def test_a_run_is_a_minute_unless_told_otherwise_and_its_warmup_is_not_an_option(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            fixture(root, 'print(" ".join(sys.argv[1:]))')

            def launched(*options):
                """What the script starts the benchmark with, or how it refuses the options."""
                run = subprocess.run(script(root, *(options or ('--game-id=example',))),
                                     env=environment(GPU_TYPE='nvidia'), stdin=subprocess.DEVNULL,
                                     capture_output=True, text=True, timeout=30)
                return run.stdout.splitlines()[-1] if run.returncode == 0 else (run.returncode, run.stderr)

            # The benchmark is given the run's length and nothing else: the warmup is its first quarter.
            self.assertEqual(launched(), '--benchmark-decode example --seconds=60')
            self.assertEqual(launched('--seconds=30'), '--benchmark-decode example --seconds=30')
            self.assertEqual(launched('--seconds=90'), '--benchmark-decode example --seconds=90')
            # The length is written as the benchmark reads it: plainly, without an exponent.
            self.assertEqual(launched('--seconds=7.5'), '--benchmark-decode example --seconds=7.5')
            self.assertEqual(launched('--seconds=0.25'), '--benchmark-decode example --seconds=0.25')
            self.assertEqual(launched('--seconds=6e1'), '--benchmark-decode example --seconds=60')
            self.assertEqual(launched('--seconds=604800'), '--benchmark-decode example --seconds=604800')
            self.assertEqual(launched('--seconds=0.000001'), '--benchmark-decode example --seconds=0.000001')
            # No time limit is the complete playlists, and a frame count is that many frames: both whole.
            self.assertEqual(launched('--seconds=0'), '--benchmark-decode example')
            self.assertEqual(launched('--frames=100'), '--benchmark-decode example --frames=100')
            for options, problem in ((('--frames=100', '--seconds=30'), 'Use either --frames or --seconds'),
                                     (('--frames=100', '--seconds=0'), 'Use either --frames or --seconds'),
                                     (('--frames=0',), '--frames must be positive'),
                                     (('--seconds=-1',), '--seconds must be 0, for the complete playlists, or up to'),
                                     (('--seconds=604801',), 'or up to 604800'),
                                     (('--seconds=nan',), '--seconds must be 0'),
                                     (('--seconds=inf',), '--seconds must be 0'),
                                     (('--seconds=soon',), 'invalid float value'),
                                     # Too short to write down for the benchmark, which takes no 0.
                                     (('--seconds=1e-7',), '--seconds must be 0, for the complete playlists, or at '
                                                           'least 0.000001'),
                                     (('--seconds=0.0000004',), 'or at least 0.000001'),
                                     # Nobody chooses a warmup: it is a quarter of the run.
                                     (('--warmup=5',), 'unrecognized arguments: --warmup=5'),
                                     (('--seconds=30', '--warmup=0'), 'unrecognized arguments: --warmup=0')):
                with self.subTest(options=options):
                    status, errors = launched(*options)
                    self.assertEqual(status, 2)
                    self.assertIn(problem, errors)

    def test_timed_terminal_run_shows_the_warmup_and_the_time(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            fixture(root, f'''
                import time
                for line in {PLAYLISTS + [TIMING, WARMING, MEASURING]!r}:
                    print(line, flush=True)
                time.sleep(1.2)  # Long enough for the table to be drawn with these rows.
                for line in {RESULTS!r}:
                    print(line, flush=True)
            ''')
            status, text = ScriptRun(root, options=('--seconds=60',)).finish()
        self.assertEqual(status, 0, text)
        shown = plain(text)
        for label in HEADER + [TIMING, 'warming up', 'measuring', 'Time ━', '/60 s', 'DEC ×2']:
            self.assertIn(label, shown)
        self.assertNotIn('Frames ━', shown)
        for label in ('Hardware decode results', RESULTS[2], RESULTS[3]):
            self.assertIn(label, kept(text))

    def test_failing_child_status_and_stderr_come_through(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            fixture(root, FAILING)
            run = subprocess.run(script(root), env=environment(GPU_TYPE='nvidia'), stdin=subprocess.DEVNULL,
                                 capture_output=True, text=True, timeout=30)
            self.assertEqual((run.returncode, run.stderr), (3, FAILURE + '\n'))
            # On a terminal the status is still the child's and its diagnostic is on screen.
            status, text = ScriptRun(root).finish()
            self.assertEqual(status, 3, text)
            self.assertIn(FAILURE, text)
            self.assertIn('hstream-cli exited with status 3', kept(text))
            # Stderr sent elsewhere receives the child's diagnostic unchanged, then the script's notice.
            with (root / 'stderr.txt').open('w') as errors:
                status, text = ScriptRun(root, stderr=errors).finish()
            self.assertEqual(status, 3, text)
            self.assertNotIn('damaged chapter', text)
            self.assertEqual((root / 'stderr.txt').read_text(), FAILURE + '\nhstream-cli exited with status 3\n')

    def test_signals_retire_the_child_and_restore_the_terminal(self):
        for number in (signal.SIGINT, signal.SIGTERM, signal.SIGHUP):
            with self.subTest(signal=number), tempfile.TemporaryDirectory() as directory:
                root = Path(directory)
                fixture(root, waiting(root))
                run = ScriptRun(root)
                child = run.decoding()
                began = time.monotonic()
                run.process.send_signal(number)
                status, text = run.finish()
                # The signal ends the run; the child would otherwise decode for minutes.
                self.assertLess(time.monotonic() - began, 15)
                self.assertEqual(status, 128 + number, text)
                self.assertTrue(gone(child))
                self.assertEqual(text.count('\033[?25l'), text.count('\033[?25h'))
                self.assertIn(PROGRESS[1], kept(text))
                self.assertIn(f'Benchmark cancelled by {number.name}', kept(text))

    def test_a_child_that_closed_its_output_is_still_watched(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            fixture(root, waiting(root, then='os.close(1); os.close(2)'))
            run = ScriptRun(root)
            child = run.decoding()
            time.sleep(1)  # Both pipes have reached their end; only the process is left to watch.
            self.assertIsNone(run.process.poll())
            began = time.monotonic()
            run.process.send_signal(signal.SIGINT)
            status, text = run.finish()
            self.assertLess(time.monotonic() - began, 15)
            self.assertEqual(status, 128 + signal.SIGINT, text)
            self.assertTrue(gone(child))
            self.assertEqual(text.count('\033[?25l'), text.count('\033[?25h'))

    def test_a_terminal_that_goes_away_exits_as_a_hangup(self):
        # The pseudo-terminal becomes the script's controlling terminal, as a shell's is.
        session = ('import fcntl, os, sys, termios\nos.setsid()\nfcntl.ioctl(1, termios.TIOCSCTTY, 0)\n'
                   'os.execv(sys.argv[1], sys.argv[1:])')
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            fixture(root, waiting(root))
            master, slave = pty.openpty()
            process = subprocess.Popen(SHELL + [sys.executable, '-c', session] + script(root), cwd=root,
                                       env=environment(GPU_TYPE='nvidia'), stdin=subprocess.DEVNULL, stdout=slave,
                                       stderr=slave)
            os.close(slave)
            try:
                shown = b''
                deadline = time.monotonic() + 30
                while time.monotonic() < deadline and not ((root / 'fixture.pid').exists() and b'45/100' in shown):
                    if select.select([master], [], [], 0.1)[0]:
                        shown += os.read(master, 65536)
                self.assertIn(b'45/100', shown)
                child = int((root / 'fixture.pid').read_text())
                began = time.monotonic()
                os.close(master)  # Nobody holds the terminal any more: the kernel hangs the session up.
                master = None
                self.assertEqual(process.wait(timeout=30), 128 + signal.SIGHUP)
                self.assertLess(time.monotonic() - began, 15)
                self.assertTrue(gone(child))
            finally:
                if master is not None:
                    os.close(master)
                if process.poll() is None:
                    process.kill()
                    process.wait()

    def test_a_terminal_that_is_not_the_controlling_one_and_goes_away_ends_the_run_with_status_1(self):
        # No session of its own here: closing this terminal hangs nobody up. The script
        # learns of it when its next draw fails.
        for stderr in ('a file', 'the terminal'):
            with self.subTest(stderr=stderr), tempfile.TemporaryDirectory() as directory:
                root = Path(directory)
                fixture(root, waiting(root))
                master, slave = pty.openpty()
                with (root / 'stderr.txt').open('w') as errors:
                    process = subprocess.Popen(script(root), cwd=root, env=environment(GPU_TYPE='nvidia'),
                                               stdin=subprocess.DEVNULL, stdout=slave,
                                               stderr=errors if stderr == 'a file' else slave)
                os.close(slave)
                try:
                    shown = b''
                    deadline = time.monotonic() + 30
                    while time.monotonic() < deadline and not ((root / 'fixture.pid').exists() and b'45/100' in shown):
                        if select.select([master], [], [], 0.1)[0]:
                            shown += os.read(master, 65536)
                    self.assertIn(b'45/100', shown)
                    child = int((root / 'fixture.pid').read_text())
                    began = time.monotonic()
                    os.close(master)
                    master = None
                    # Not 120, which an interpreter gives when its last flush fails. With stderr on the
                    # terminal too, nothing is buffered for it and the message itself cannot be written.
                    self.assertEqual(process.wait(timeout=30), 1)
                    self.assertLess(time.monotonic() - began, 15)
                    self.assertTrue(gone(child))
                    if stderr == 'a file':
                        errors = (root / 'stderr.txt').read_text()
                        self.assertIn('Input/output error', errors)
                        self.assertNotIn('Exception ignored', errors)
                finally:
                    if master is not None:
                        os.close(master)
                    if process.poll() is None:
                        process.kill()
                        process.wait()

    def test_redirected_run_cancelled_before_the_benchmark_says_nothing(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            marker = root / 'checking'
            fixture(root, COMPLETE, backend=f'import pathlib, time; pathlib.Path({str(marker)!r}).touch(); '
                                            'time.sleep(1.5)')
            process = subprocess.Popen(script(root), env=environment(GPU_TYPE='nvidia'), stdin=subprocess.DEVNULL,
                                       stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
            deadline = time.monotonic() + 30
            while not marker.exists() and time.monotonic() < deadline:
                time.sleep(0.02)
            self.assertTrue(marker.exists())
            process.send_signal(signal.SIGINT)
            output, errors = process.communicate(timeout=30)
        # As before this change: the status says it, and neither stream gets a new line.
        self.assertEqual((process.returncode, output, errors), (128 + signal.SIGINT, '', ''))

    def test_terminal_run_cancelled_before_the_benchmark_draws_nothing(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            marker = root / 'checking'
            fixture(root, COMPLETE, backend=f'import pathlib, time; pathlib.Path({str(marker)!r}).touch(); '
                                            'time.sleep(1.5)')
            run = ScriptRun(root)
            deadline = time.monotonic() + 30
            while not marker.exists() and time.monotonic() < deadline:
                time.sleep(0.02)
            self.assertTrue(marker.exists())
            run.process.send_signal(signal.SIGINT)
            status, text = run.finish()
        # The signal is seen before the display starts: no header, no panel, no child, only the notice.
        self.assertEqual(status, 128 + signal.SIGINT, text)
        self.assertNotIn('Hardware decode', text)
        self.assertNotIn('Pipeline:', text)
        self.assertNotIn('\033[?25l', text)
        self.assertIn('Benchmark cancelled by SIGINT', text)

    def test_child_ended_by_a_signal_is_reported_as_one(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            fixture(root, '''
                import os, signal
                os.kill(os.getpid(), signal.SIGKILL)
            ''')
            status, text = ScriptRun(root).finish()
        self.assertEqual(status, 128 + signal.SIGKILL, text)
        self.assertIn('hstream-cli was ended by SIGKILL', kept(text))

def amd_programs(root, body, other='raise SystemExit("the other program of the build was run")'):
    """An AMD build's two programs where --runner looks for them: `body` is the shared application's
    (hstream-cli-one), and the launcher beside it does `other`. Both answer the backend check with `amd`."""
    programs = root / 'bazel-bin/src/apps/hstream-cli'
    programs.mkdir(parents=True)
    for name, does in (('hstream-cli-one', body), ('hstream-cli', other)):
        (programs / name).write_text(
            '#!/usr/bin/env python3\nimport os, sys\nif sys.argv[1:] == ["--benchmark-backend"]:\n'
            '    print("amd")\n    raise SystemExit\n' + textwrap.dedent(does))
        (programs / name).chmod(0o755)
    (root / 'run.sh').touch()
    return programs / 'hstream-cli-one'


class SharedGraphTest(unittest.TestCase):
    """`--shared-graph`: the decode driver runs the shared application on AMD, the same native benchmark."""

    AMD_HEADER = [line.replace('NVDEC', 'VA-API') for line in HEADER]

    def test_the_shared_application_is_run_and_named_in_the_header(self):
        native = PLAYLISTS + PROGRESS + [NOTE] + RESULTS
        said = "\n    print(' '.join(sys.argv[1:]) + ' by ' + os.path.basename(sys.argv[0]), flush=True)"
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            amd_programs(root, said + COMPLETE)
            run = subprocess.run(script(root) + ['--shared-graph'], env=environment(GPU_TYPE='amd'),
                                 stdin=subprocess.DEVNULL, capture_output=True, text=True, timeout=30)
            # The header names the build and its program; then the benchmark's own command line and lines.
            self.assertEqual((run.returncode, run.stderr), (0, 'driver note on stderr\n'), run.stdout)
            self.assertEqual(run.stdout.splitlines(),
                             ['Benchmarking amd (hstream-cli-one) hardware decode'] + self.AMD_HEADER +
                             ['--benchmark-decode example --frames=100 by hstream-cli-one'] + native)

    def test_without_the_option_an_amd_build_runs_its_launcher(self):
        native = PLAYLISTS + PROGRESS + [NOTE] + RESULTS
        said = "\n    print(' '.join(sys.argv[1:]) + ' by ' + os.path.basename(sys.argv[0]), flush=True)"
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            amd_programs(root, 'raise SystemExit("the shared application was run")', said + COMPLETE)
            run = subprocess.run(script(root), env=environment(GPU_TYPE='amd'), stdin=subprocess.DEVNULL,
                                 capture_output=True, text=True, timeout=30)
            self.assertEqual((run.returncode, run.stderr), (0, 'driver note on stderr\n'), run.stdout)
            self.assertEqual(run.stdout.splitlines(),
                             ['Benchmarking amd hardware decode'] + self.AMD_HEADER +
                             ['--benchmark-decode example --frames=100 by hstream-cli'] + native)

    def test_a_terminal_names_the_shared_application_in_its_title(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            cli = amd_programs(root, COMPLETE)
            argv = script(root)[1:] + ['--shared-graph']
            with mock.patch.object(sys, 'argv', argv), mock.patch.dict(os.environ, {'GPU_TYPE': 'amd'}), \
                 mock.patch.object(decode, 'terminal_display', return_value=True), \
                 mock.patch.object(decode, 'supervise', return_value=0) as supervise:
                decode.main()
            command, display, _ = supervise.call_args.args
            self.assertEqual(command, [str(cli)] + ARGUMENTS)
            self.assertEqual(display.title,
                             f'Hardware decode benchmark · example · amd (hstream-cli-one) · {platform.node()}')
            # The stages are the build's: an AMD decoder, whichever program runs it.
            self.assertEqual(display.backend, 'amd')

    def test_the_option_changes_nothing_on_nvidia(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            cli = fixture(root, COMPLETE)
            (cli.parent / 'hstream-cli-one').write_text('#!/bin/sh\necho "the other program was run" >&2\nexit 97\n')
            (cli.parent / 'hstream-cli-one').chmod(0o755)
            runs = [subprocess.run(script(root) + option, env=environment(GPU_TYPE='nvidia'),
                                   stdin=subprocess.DEVNULL, capture_output=True, text=True, timeout=30)
                    for option in ([], ['--shared-graph'])]
            self.assertEqual((runs[0].returncode, runs[0].stdout.splitlines()[0]),
                             (0, 'Benchmarking nvidia hardware decode'))
            self.assertEqual((runs[1].returncode, runs[1].stdout, runs[1].stderr),
                             (runs[0].returncode, runs[0].stdout, runs[0].stderr))
            argv = script(root)[1:] + ['--shared-graph']
            with mock.patch.object(sys, 'argv', argv), mock.patch.dict(os.environ, {'GPU_TYPE': 'nvidia'}), \
                 mock.patch.object(decode, 'terminal_display', return_value=True), \
                 mock.patch.object(decode, 'supervise', return_value=0) as supervise:
                decode.main()
            self.assertEqual(supervise.call_args.args[0], [str(cli)] + ARGUMENTS)
            self.assertEqual(supervise.call_args.args[1].title,
                             f'Hardware decode benchmark · example · nvidia · {platform.node()}')

    def test_the_stitching_drivers_decode_records_are_this_drivers(self):
        # The shared application's source baseline in the stitching driver is this benchmark, read by the same
        # lines.
        for name in ('PLAYLIST', 'PROGRESS', 'TIMING'):
            self.assertEqual(getattr(bench, 'DECODE_' + name).pattern, getattr(decode, name).pattern, name)
        self.assertEqual(bench.DECODE_RESULT.pattern, '^' + decode.RESULT.pattern + '$')
        self.assertEqual(bench.DECODE_HEADLINE.pattern, '^' + decode.HEADLINE.pattern.replace('(.+)', '.+') + '$')
        for line in PLAYLISTS:
            self.assertTrue(bench.DECODE_PLAYLIST.fullmatch(line), line)
        for line in PROGRESS + [WARMING, MEASURING]:
            self.assertTrue(bench.DECODE_PROGRESS.fullmatch(line), line)
        self.assertTrue(bench.DECODE_TIMING.fullmatch(TIMING))
        self.assertEqual(bench.decode_rates('\n'.join(RESULTS) + '\n'), [40.0, 41.67])


if __name__ == '__main__':
    unittest.main()
