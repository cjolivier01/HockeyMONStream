#!/usr/bin/env python3
"""Run the native hardware decode benchmark on the recording's selected cameras."""

import argparse
import os
from pathlib import Path
import platform
import re
import selectors
import signal
import subprocess
import sys
import time

from rich import box
from rich.console import Group
from rich.live import Live
from rich.panel import Panel
from rich.progress import BarColumn, Progress, TextColumn
from rich.table import Table
from rich.text import Text

import benchmark_pipeline as pipeline
import benchmark_stitching as bench

# The native benchmark's own records. The rows show their counts and rates as written.
PLAYLIST = re.compile(r"Camera (.+?): (\d+) chapter\(s\), starting at .+")
# Inside its warmup a camera's record ends " (warmup)" and counts the run so far.
# After it, the count and the rate are of what the result will count.
PROGRESS = re.compile(r"Camera (.+?): decoded (\d+) frames, (\S+) FPS( \(warmup\))?")
RESULT = re.compile(r"Camera (.+?): (\d+) frames in (\S+) s, (\S+) FPS")
TOTAL = re.compile(r"Total: \d+ cameras, \d+ frames in \S+ s")
HEADLINE = re.compile(r"Simultaneous decode: \S+ FPS \(slowest camera: (.+)\)")
# Printed once, as the decoders start: how long the run is and what it leaves out.
TIMING = re.compile(r"Timing: .+")
# After the benchmark exits, a helper that inherited its pipes can hold them open.
DRAIN_SECONDS = 5
# The longest run the native benchmark takes: a week.
LONGEST_SECONDS = 604800
# One run of the benchmark, in wall seconds from the start of decoding. The native
# benchmark leaves the first quarter of a timed run out of its rates, as warmup.
SECONDS = 60


def stages(backend, cameras=0):
    """The GPU stages of the run: one hardware decoder per camera, and nothing after it."""
    if cameras:
        return [pipeline.stage("DEC", backend, count=cameras, role="measured")]
    return [pipeline.stage("DEC", backend, "one per camera", role="measured")]


def pipeline_lines(backend, encoding):
    """The header's two lines: the pipeline, and what the brackets mean."""
    # The legend's second half is about a baseline run, which this benchmark does not have.
    return Text("Pipeline: ") + pipeline.line(stages(backend), encoding=encoding), \
        Text(f"          {pipeline.LEGEND.partition(';')[0]}.")


def terminal_display():
    """Whether stdout is a terminal the live display can be drawn on.

    The stitching benchmark's rule (a terminal, without NO_COLOR or TERM=dumb),
    on a terminal Rich can redraw and that can show the display's own characters.
    Everything else keeps the native benchmark's lines.
    """
    encoding = (getattr(sys.stdout, "encoding", None) or "").lower().replace("-", "").replace("_", "")
    return bench.CONSOLE.color and not bench.CONSOLE.console.is_dumb_terminal and encoding.startswith("utf")


def detach_dead_streams():
    """A terminal that has gone cannot take what is still buffered for it.

    Left alone, the interpreter's last flush fails and replaces the exit status with 120.
    """
    for stream in (sys.stdout, sys.stderr):
        try:
            stream.flush()
            # With nothing buffered the flush says nothing, and the interpreter's last write to
            # the stream fails all the same. A terminal that has hung up refuses a write of nothing.
            os.write(stream.fileno(), b"")
        except (AttributeError, OSError, ValueError):
            try:
                os.dup2(os.open(os.devnull, os.O_WRONLY), stream.fileno())
            except (AttributeError, OSError, ValueError):
                pass


class Display:
    """Show the native benchmark's lines as a live table, then as its results."""

    def __init__(self, console, title, limit=None, seconds=0, backend="nvidia"):
        self.console, self.title, self.limit = console.console, title, limit
        self.seconds, self.backend = seconds, backend
        self.cameras = {}
        self.total = self.headline = self.live = self.timed_from = None
        self.started = time.monotonic()
        self.last_refresh = 0

    def start(self):
        self.console.print(Text(f"\n{self.title}", style="bold cyan"))
        for line in pipeline_lines(self.backend, getattr(self.console.file, "encoding", None) or "utf-8"):
            self.console.print(line, soft_wrap=True)
        # Refresh by hand from the reader loop, at most twice a second: no
        # rendering thread runs beside the decoders or outlives a cancelled run.
        self.live = Live(self.render(), console=self.console, auto_refresh=False, transient=True)
        self.live.start(refresh=True)
        self.last_refresh = time.monotonic()  # The half second counts from this first frame.

    def camera(self, name):
        return self.cameras.setdefault(
            name, {"chapters": "—", "frames": 0, "fps": None, "seconds": None, "state": "starting", "last": None})

    def line(self, text):
        """Fold one of the benchmark's records into the view; print any other line as it came."""
        if match := PLAYLIST.fullmatch(text):
            self.camera(match[1])["chapters"] = match[2]
            self.show(text)  # The only record that names the recording's files.
        elif match := PROGRESS.fullmatch(text):
            # A timed run has a warmup, and what follows it is what the result counts.
            state = "warming up" if match[4] else "measuring" if self.seconds else "decoding"
            self.camera(match[1]).update(frames=int(match[2]), fps=match[3], state=state, last=text)
        elif match := RESULT.fullmatch(text):
            self.camera(match[1]).update(
                frames=int(match[2]), seconds=match[3], fps=match[4], state="done", last=text)
        elif TOTAL.fullmatch(text):
            self.total = text
        elif match := HEADLINE.fullmatch(text):
            self.headline = (text, match[1])
        elif TIMING.fullmatch(text):
            # The decoders start as this is printed: the time bar counts from here.
            self.timed_from = time.monotonic()
            self.show(text)
        else:
            self.show(text)
            return
        self.tick()

    def show(self, text):
        # Printed through the live console, so the line lands above the table.
        self.console.print(Text.from_ansi(text), soft_wrap=True)

    def tick(self, force=False):
        now = time.monotonic()
        if self.live and (force or now - self.last_refresh >= 0.5):
            self.live.update(self.render(), refresh=True)
            self.last_refresh = now

    def fits(self, table, width):
        """Whether a table can be drawn in `width` columns without narrowing a column.

        Rich narrows the widest column first and cuts a word that no longer fits with an
        ellipsis, a number as readily as a title.
        """
        # The table's own measure: Measurement.get() would clamp it to the width asked about.
        return table.__rich_measure__(self.console, self.console.options.update_width(width)).maximum <= width

    def records(self):
        """Each camera's last native record, for a terminal too narrow for a table of them."""
        return [row["last"] or f"Camera {name}: {row['state']}" for name, row in self.cameras.items()]

    def render(self):
        # What the GPU is doing: the decoders, in the colour of the stage under test.
        inside = self.console.width - 4  # The panel's border and padding.
        parts = [pipeline.diagram(stages(self.backend, len(self.cameras)), width=inside,
                                  encoding=getattr(self.console.file, "encoding", None) or "utf-8"),
                 Text(f"Elapsed {bench.duration(time.monotonic() - self.started)}", style="bold")]
        progress = Progress(TextColumn("{task.description}"), BarColumn(bar_width=None),
                            TextColumn("{task.fields[detail]}"), console=self.console, expand=True)
        if self.limit and self.cameras:
            total = self.limit * len(self.cameras)
            done = sum(min(row["frames"], self.limit) for row in self.cameras.values())
            progress.add_task("Frames", total=total, completed=done, detail=f"{done}/{total}")
            parts.append(progress)
        elif self.seconds and self.timed_from is not None:
            # The display's own clock against the time the benchmark was given; it measures nothing.
            done = min(self.seconds, time.monotonic() - self.timed_from)
            progress.add_task("Time", total=self.seconds, completed=done, detail=f"{int(done)}/{self.seconds:g} s")
            parts.append(progress)
        table = Table(box=box.SIMPLE, expand=True, padding=(0, 1))
        for title, justify in (("Camera", "left"), ("Chapters", "right"), ("Frames", "right"),
                               ("Average FPS", "right"), ("Status", "left")):
            table.add_column(title, justify=justify)
        for name, row in self.cameras.items():
            style = {"starting": "dim", "warming up": "yellow", "measuring": "bold cyan", "decoding": "bold cyan",
                     "done": "green"}[row["state"]]
            frames = f"{row['frames']}/{self.limit}" if self.limit else str(row["frames"])
            table.add_row(name, row["chapters"], frames, row["fps"] or "—", Text(row["state"], style=style))
        if not self.cameras:
            parts.append(Text("Starting the decoders", style="dim"))
        # Too narrow for the rows, the panel shows the benchmark's own records: their digits stay whole.
        parts.append(table if self.fits(table, inside) else Text("\n".join(self.records())))
        return Panel(Group(*parts), title=Text("Hardware decode", style="bold cyan"), border_style="cyan",
                     subtitle="Ctrl+C stops the decoders")

    def stop(self, complete):
        """Restore the terminal, then leave the results or the last counts in the scrollback."""
        if self.live:
            live, self.live = self.live, None
            try:
                live.stop()
            except Exception:
                # Rich keeps a frame it could not write and then fails every later
                # write, its own cursor restore included. Show the cursor without it.
                try:
                    self.console.file.write("\033[?25h")
                    self.console.file.flush()
                except Exception:
                    pass
                raise
        if not complete:
            # The live table is gone. Keep each camera's last record in its place,
            # and the summary when the benchmark got as far as printing it.
            for row in self.cameras.values():
                if row["last"]:
                    self.show(row["last"])
            for line in filter(None, (self.total, self.headline and self.headline[0])):
                self.show(line)
            return
        if any(row["seconds"] for row in self.cameras.values()):
            table = Table(title="Hardware decode results", box=box.ROUNDED, header_style="bold cyan")
            table.add_column("Camera")
            for name in ("Chapters", "Frames", "Seconds", "FPS"):
                table.add_column(name, justify="right")
            slowest = self.headline[1] if self.headline else None
            for name, row in self.cameras.items():
                table.add_row(name, row["chapters"], str(row["frames"]), row["seconds"] or "—", row["fps"] or "—",
                              style="yellow" if name == slowest else None)
            if self.fits(table, self.console.width):
                self.console.print(table)
            else:
                # Too narrow for the table: the native result lines say the same, with whole numbers.
                for line in self.records():
                    self.show(line)
        if self.total:
            self.console.print(Text(self.total), soft_wrap=True)
        if self.headline:
            self.console.print(Text(self.headline[0], style="bold green"), soft_wrap=True)


def supervise(command, display, capture_stderr):
    """Run the native benchmark under the display and return its exit status."""
    process = None
    complete = False
    try:
        display.start()
        process = subprocess.Popen(command, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                                   stderr=subprocess.PIPE if capture_stderr else None, start_new_session=True)
        with selectors.DefaultSelector() as selector:
            pending = {}
            for stream in filter(None, (process.stdout, process.stderr)):
                selector.register(stream, selectors.EVENT_READ)
                pending[stream] = b""
            exited = None
            # With nothing left to read, select() below only sleeps: the child is
            # still watched, the display still ticks and a signal is still answered.
            while selector.get_map() or process.poll() is None:
                bench.check_cancelled()
                display.tick()
                if process.poll() is not None:
                    exited = exited or time.monotonic()
                    if time.monotonic() - exited > DRAIN_SECONDS:
                        for buffer in pending.values():
                            if buffer:
                                display.line(buffer.decode("utf-8", errors="replace"))
                        break
                for key, _ in selector.select(timeout=0.25):
                    data = os.read(key.fd, 65536)
                    if not data:
                        selector.unregister(key.fileobj)
                    buffer = pending[key.fileobj] + data
                    while b"\n" in buffer or (not data and buffer):
                        line, _, buffer = buffer.partition(b"\n")
                        display.line(line.decode("utf-8", errors="replace"))
                    pending[key.fileobj] = buffer
        status = process.wait()
        bench.check_cancelled()
        complete = status == 0
        return status
    finally:
        try:
            display.stop(complete)
        except OSError:
            # The terminal has gone. The signal that came with its loss is the
            # outcome of the run, not the draw that could no longer be made.
            bench.check_cancelled()
            raise
        finally:
            # A terminal that has gone away fails the display; the child is retired regardless.
            if process is not None:
                bench.stop_group(process)
                for stream in filter(None, (process.stdout, process.stderr)):
                    stream.close()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--game-id", required=True)
    parser.add_argument("--seconds", type=float,
                        help=f"wall seconds of decoding per run, of which the first quarter is warmup and is not "
                             f"counted (default: {SECONDS}; 0 decodes the complete playlists and counts all of them)")
    parser.add_argument("--frames", type=int,
                        help="decoded frames per camera, in place of --seconds; all of them are counted")
    parser.add_argument("--build", action="store_true")
    parser.add_argument("--runner", type=Path, help="run.sh beside an existing build's bazel-bin")
    bench.add_shared_graph_option(parser)
    parser.add_argument("--bazel", default=os.environ.get("BAZEL", "bazelisk"))
    cache = Path(os.environ.get("XDG_CACHE_HOME", Path.home() / ".cache"))
    parser.add_argument("--build-root", type=Path, default=cache / "hstream-stitching-benchmark" / platform.node())
    args = parser.parse_args()
    if args.frames is not None and args.frames < 1:
        parser.error("--frames must be positive")
    if args.frames is not None and args.seconds is not None:
        parser.error("Use either --frames or --seconds")
    # A frame count is a run of its own length, measured whole.
    seconds = 0 if args.frames is not None else SECONDS if args.seconds is None else args.seconds
    if not 0 <= seconds <= LONGEST_SECONDS:
        parser.error(f"--seconds must be 0, for the complete playlists, or up to {LONGEST_SECONDS}")
    # Written without an exponent, as the benchmark reads it: 60, 7.5, 0.25.
    length = f"{seconds:.6f}".rstrip("0").rstrip(".")
    if seconds and length == "0":
        parser.error("--seconds must be 0, for the complete playlists, or at least 0.000001")
    if args.build and args.runner:
        parser.error("Use either --build or --runner")
    args.gpu_type = bench.gpu_type(os.environ.get("GPU_TYPE"))
    with bench.cancellation_handlers():
        runner = bench.build_runtime(args) if args.build else args.runner or bench.REPO / "run.sh"
        binary = runner.resolve().parent / "bazel-bin/src/apps/hstream-cli" / bench.cli_name(args)
        bench.check_backend(binary, args.gpu_type)
        # The build, and its program where that is not the build's own hstream-cli: the benchmark is the same
        # native one in both of an AMD build's programs.
        build = args.gpu_type if binary.name == "hstream-cli" else f"{args.gpu_type} ({binary.name})"
        command = [str(binary), "--benchmark-decode", args.game_id]
        if args.frames is not None:
            command.append(f"--frames={args.frames}")
        elif seconds:
            command.append("--seconds=" + length)
        drawn = terminal_display()
        # The last check under these handlers. A terminal run goes on checking in supervise().
        bench.check_cancelled()
        if drawn:
            title = f"Hardware decode benchmark · {args.game_id} · {build} · {platform.node()}"
            display = Display(bench.CONSOLE, title, args.frames, seconds, args.gpu_type)
            # The child's stderr would be drawn over the table when it is a terminal; sent
            # anywhere else it stays the child's own. Python has no sys.stderr for a closed descriptor.
            status = supervise(command, display, sys.stderr is not None and sys.stderr.isatty())
            if status < 0:
                try:
                    reason = f"was ended by {signal.Signals(-status).name}"
                except ValueError:
                    reason = f"was ended by signal {-status}"
                bench.Console(sys.stderr).write(f"hstream-cli {reason}", "1;31")
                raise SystemExit(128 - status)
            if status:
                bench.Console(sys.stderr).write(f"hstream-cli exited with status {status}", "1;31")
                raise SystemExit(status)
            return
    # A signal that arrived while those handlers were still in place. After this one only the
    # header and the exec follow, under the dispositions the interpreter runs the script with:
    # the ones it was started with, except SIGPIPE and SIGXFSZ, which Python ignores and the
    # benchmark therefore inherits ignored.
    bench.check_cancelled()
    # Redirected output is the native benchmark's own, line for line, under this header.
    print(f"Benchmarking {build} hardware decode")
    for line in pipeline_lines(args.gpu_type, getattr(sys.stdout, "encoding", None)):
        print(line.plain)
    sys.stdout.flush()
    os.execv(binary, command)


if __name__ == "__main__":
    try:
        main()
    except bench.Cancelled as error:
        # Redirected, a cancelled run says nothing more than the native benchmark did.
        if terminal_display() and sys.stderr is not None:
            try:
                bench.Console(sys.stderr).write(str(error), "1;31")
            except OSError:
                pass
        detach_dead_streams()
        raise SystemExit(128 + error.number) from None
    except (ValueError, OSError, subprocess.SubprocessError) as error:
        # A terminal that is not the script's controlling one sends no hangup when it goes
        # away: the next draw fails instead. What is still buffered for it goes nowhere.
        detach_dead_streams()
        sys.exit(str(error))
