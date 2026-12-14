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

import benchmark_stitching as bench

# The native benchmark's own records. The rows show their counts and rates as written.
PLAYLIST = re.compile(r"Camera (.+?): (\d+) chapter\(s\), starting at .+")
PROGRESS = re.compile(r"Camera (.+?): decoded (\d+) frames, (\S+) FPS")
RESULT = re.compile(r"Camera (.+?): (\d+) frames in (\S+) s, (\S+) FPS")
TOTAL = re.compile(r"Total: \d+ cameras, \d+ frames in \S+ s")
HEADLINE = re.compile(r"Simultaneous decode: \S+ FPS \(slowest camera: (.+)\)")
# After the benchmark exits, a helper that inherited its pipes can hold them open.
DRAIN_SECONDS = 5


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
        except (AttributeError, OSError, ValueError):
            try:
                os.dup2(os.open(os.devnull, os.O_WRONLY), stream.fileno())
            except (AttributeError, OSError, ValueError):
                pass


class Display:
    """Show the native benchmark's lines as a live table, then as its results."""

    def __init__(self, console, title, limit=None):
        self.console, self.title, self.limit = console.console, title, limit
        self.cameras = {}
        self.total = self.headline = self.live = None
        self.started = time.monotonic()
        self.last_refresh = 0

    def start(self):
        self.console.print(Text(f"\n{self.title}", style="bold cyan"))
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
            self.camera(match[1]).update(frames=int(match[2]), fps=match[3], state="decoding", last=text)
        elif match := RESULT.fullmatch(text):
            self.camera(match[1]).update(
                frames=int(match[2]), seconds=match[3], fps=match[4], state="done", last=text)
        elif TOTAL.fullmatch(text):
            self.total = text
        elif match := HEADLINE.fullmatch(text):
            self.headline = (text, match[1])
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

    def render(self):
        parts = [Text(f"Elapsed {bench.duration(time.monotonic() - self.started)}", style="bold")]
        if self.limit and self.cameras:
            total = self.limit * len(self.cameras)
            done = sum(min(row["frames"], self.limit) for row in self.cameras.values())
            progress = Progress(TextColumn("{task.description}"), BarColumn(bar_width=None),
                                TextColumn("{task.fields[detail]}"), console=self.console, expand=True)
            progress.add_task("Frames", total=total, completed=done, detail=f"{done}/{total}")
            parts.append(progress)
        table = Table(box=box.SIMPLE, expand=True, padding=(0, 1))
        for title, justify in (("Camera", "left"), ("Chapters", "right"), ("Frames", "right"),
                               ("Average FPS", "right"), ("Status", "left")):
            table.add_column(title, justify=justify)
        for name, row in self.cameras.items():
            style = {"starting": "dim", "decoding": "bold cyan", "done": "green"}[row["state"]]
            frames = f"{row['frames']}/{self.limit}" if self.limit else str(row["frames"])
            table.add_row(name, row["chapters"], frames, row["fps"] or "—", Text(row["state"], style=style))
        if not self.cameras:
            parts.append(Text("Starting the decoders", style="dim"))
        parts.append(table)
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
            self.console.print(table)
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
    parser.add_argument("--frames", type=int, help="maximum decoded frames per camera (default: complete playlists)")
    parser.add_argument("--build", action="store_true")
    parser.add_argument("--runner", type=Path, help="run.sh beside an existing build's bazel-bin")
    parser.add_argument("--bazel", default=os.environ.get("BAZEL", "bazelisk"))
    cache = Path(os.environ.get("XDG_CACHE_HOME", Path.home() / ".cache"))
    parser.add_argument("--build-root", type=Path, default=cache / "hstream-stitching-benchmark" / platform.node())
    args = parser.parse_args()
    if args.frames is not None and args.frames < 1:
        parser.error("--frames must be positive")
    if args.build and args.runner:
        parser.error("Use either --build or --runner")
    args.gpu_type = bench.gpu_type(os.environ.get("GPU_TYPE"))
    with bench.cancellation_handlers():
        runner = bench.build_runtime(args) if args.build else args.runner or bench.REPO / "run.sh"
        binary = runner.resolve().parent / "bazel-bin/src/apps/hstream-cli/hstream-cli"
        bench.check_backend(binary, args.gpu_type)
        bench.check_cancelled()
        command = [str(binary), "--benchmark-decode", args.game_id]
        if args.frames is not None:
            command.append(f"--frames={args.frames}")
        if terminal_display():
            title = f"Hardware decode benchmark · {args.game_id} · {args.gpu_type} · {platform.node()}"
            # The child's stderr would be drawn over the table when it is a terminal; sent
            # anywhere else it stays the child's own. Python has no sys.stderr for a closed descriptor.
            status = supervise(command, Display(bench.CONSOLE, title, args.frames),
                               sys.stderr is not None and sys.stderr.isatty())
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
    # Redirected output is the native benchmark's own, line for line.
    print(f"Benchmarking {args.gpu_type} hardware decode", flush=True)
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
        sys.exit(str(error))
