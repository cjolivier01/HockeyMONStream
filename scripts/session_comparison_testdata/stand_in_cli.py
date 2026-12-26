#!/usr/bin/env python3
"""A stand-in for the NVIDIA hstream-cli, for scripts/session_comparison_test.py.

It speaks as much of the application's protocol as the recorder and the comparison need: it refuses a parent
that is not its own, claims its game, prints the application's records with other times on every start,
takes `q`, `p` and `r` each at its byte and `@` commands at their line's end, and ends as the application
ends. Its second thread reports a camera's preview size, as the thread that feeds a preview branch does: that
record comes in another place from one start to the next.

`--stand-in=WHAT` makes it behave as an application that a change broke. A session of the test names it:
    key-at-line-end     a key is acted on only when its line ends
    swap-seek-records   the seek prints its timing record after its answer
    drop-pause-answer   a process pause is not acknowledged
    seek-answer         the refused seek gives another reason
    ignore-interrupt    SIGINT is ignored
    die-of-interrupt    SIGINT ends it as a signal, with no handler of its own
    leave-child         a child process outlives it, keeps its output open and ignores an interrupt
    no-newline          its last line has no line end
    exit=N              it ends with status N as soon as it plays
    new-record          it prints a record no table knows
    crash               it dies of a signal as soon as it plays, a moment after its output has closed
    crash-slowly        its output closes as soon as it plays, and it dies of that signal only when it is interrupted
"""
import hashlib
import json
import os
import random
import resource
import select
import signal
import subprocess
import sys
import threading
import time

arguments = sys.argv[1:]
behaviours = {argument.split("=", 1)[1] for argument in arguments if argument.startswith("--stand-in=")}
write_lock = threading.Lock()


def emit(text, error=False):
    """One line. A record is framed as the application frames it: a line end before it."""
    with write_lock:
        stream = sys.stderr if error else sys.stdout
        stream.write(("\n" if text.startswith("HSTREAM_") else "") + text + "\n")
        stream.flush()


def milliseconds():
    return f"{random.uniform(0.1, 900.0):.1f}"


def fail(text, status):
    emit(text, error=True)
    sys.exit(status)


parent = os.environ.get("HSTREAM_UI_PARENT_PID")
if parent is not None and parent != str(os.getppid()):
    fail("hstream-cli refused a stale or invalid HSTREAM_UI_PARENT_PID", 78)
desktop = parent is not None

if arguments == ["--benchmark-backend"]:
    print("nvidia")
    sys.exit(0)

state_home = os.environ.get("XDG_STATE_HOME", "")
if state_home:
    os.makedirs(state_home, exist_ok=True)
    with open(os.path.join(state_home, "stand-in-environment.json"), "w") as stream:
        json.dump({"environment": dict(os.environ), "arguments": arguments, "directory": os.getcwd()}, stream)
    emit(f"HStream diagnostics: {state_home}/hstream/diagnostics/run-{time.time_ns()}-hstream-cli-{os.getpid()}")

game_name = arguments[arguments.index("-g") + 1] if "-g" in arguments else ""
game = os.path.join(os.environ.get("HM_GAME_DIR", ""), game_name)
state = os.path.join(game, "_hockeymon")
if not os.path.isdir(state):
    fail(f"NOT_FOUND: no game at {game}", 1)
claim = os.path.join(state, "game-operation.yaml")
if os.path.exists(claim):
    fail(f"FAILED_PRECONDITION: {game} is in use", 4)
with open(claim, "w") as stream:
    stream.write(f"pid: {os.getpid()}\n")


def release():
    try:
        os.unlink(claim)
    except FileNotFoundError:
        pass


emit(f"HSTREAM_TIMING scope=startup step=process ms={milliseconds()}")
emit(f"HSTREAM_TIMING scope=startup step=runtime-init ms={milliseconds()}")

if "--clean" in arguments:
    removed = 0
    for name in sorted(os.listdir(state)):
        if name.endswith((".pto", ".tif", ".png")) or name.startswith("stitching_"):
            os.unlink(os.path.join(state, name))
            removed += 1
    emit(f'Removed {removed} control-point-dependent stitch artifact file(s) from "{game}"')
    emit(f"HSTREAM_TIMING scope=calibration step=invalidate ms={milliseconds()} detail=control-points")
    emit("CANCELLED: Stitching artifacts cleaned")
    release()
    sys.exit(0)


def startup(stage, message):
    if desktop:
        emit(f"HSTREAM_STARTUP stage={stage} message={message}")


startup("configuration", "Loading game configuration and saved Left/Right video assignments")
# The application saves the game's settings again as it starts, and writes the tracker's settings by their hash.
with open(os.path.join(state, "config.yaml"), "a") as stream:
    stream.write(f"# opened {time.time_ns()}\n")
os.makedirs(os.path.join(state, "hstream-runtime"), exist_ok=True)
settings = hashlib.sha256(os.path.realpath(sys.argv[0]).encode()).hexdigest()[:15]
with open(os.path.join(state, "hstream-runtime", f"play_tracker_config-{settings}.yaml"), "w") as stream:
    stream.write("tracker: {}\n")
emit(f"HSTREAM_TIMING scope=startup step=configuration ms={milliseconds()}")
emit("HSTREAM_HIGH_BIT_DEPTH mode=auto enabled=1 sources=14 unknown=0 minimum-source-bit-depth=10")
sinks = next((argument.split("=", 1)[1] for argument in arguments if argument.startswith("--enable-sinks=")), "FAKE")
limit = int(arguments[arguments.index("-t") + 1]) if "-t" in arguments else 0
if limit:
    emit(f"Bounded run: the cameras deliver {limit * 60} pairs")
startup("video", "Opening video sources and preparing output branches")


emit(f"HSTREAM_TIMING scope=stitcher step=load-masks ms={milliseconds()}")
emit("HSTREAM_STITCHER class=CudaStitchPano cameras=2")


def camera_branch():
    time.sleep(random.uniform(0.0, 0.03))
    emit("HSTREAM_PREVIEW_RESOLUTION name=source0_gpu_preview_caps source=7680x4320 texture=7680x4320 budget-bytes=536870912")


loader = threading.Thread(target=camera_branch)
loader.start()
time.sleep(random.uniform(0.0, 0.03))
emit(f"HSTREAM_TIMING scope=startup step=video ms={milliseconds()}")
startup("frames", "Pipeline is running; waiting for the first processed frame")
emit('HSTREAM_PIPELINE_INSPECTOR {"version":1,"kind":"session","requestId":0,"status":"ok","stage":0,'
     '"generation":1,"toneControlsVersion":1}')
loader.join()
emit("** INFO: <bus_callback:522>: Pipeline ready")
emit("** INFO: <bus_callback:509>: Pipeline running")
if "new-record" in behaviours:
    emit("HSTREAM_NEW_RECORD value=1")
output = os.environ.get("HM_OUTPUT_WORK_DIR")
if output:
    os.makedirs(os.path.join(output, game_name), exist_ok=True)
    with open(os.path.join(output, game_name, "stand-in-output.log"), "w") as stream:
        stream.write("run\n")
if "leave-child" in behaviours:
    # A helper that keeps the application's output open and does not end at an interrupt.
    subprocess.Popen(["sleep", "600"], preexec_fn=lambda: signal.signal(signal.SIGINT, signal.SIG_IGN))
if "crash" in behaviours or "crash-slowly" in behaviours:
    # A crashing application's output closes before its status can be read.
    emit("*** SIGSEGV received ***", error=True)
    sys.stdout.flush()
    sys.stderr.flush()
    release()
    os.close(1)
    os.close(2)
    # The signal is the test's own doing: no core is written and no crash report is filed for it. A limit of
    # one byte is the kernel's own way to say so where cores are piped to a reporting program.
    resource.setrlimit(resource.RLIMIT_CORE, (1, 1))
    signal.signal(signal.SIGSEGV, signal.SIG_DFL)
    if "crash-slowly" in behaviours:
        # As an application that is still writing its core when it is told to stop.
        signal.signal(signal.SIGINT, lambda number, frame: os.kill(os.getpid(), signal.SIGSEGV))
        time.sleep(600)
    time.sleep(0.3)
    os.kill(os.getpid(), signal.SIGSEGV)
for behaviour in behaviours:
    if behaviour.startswith("exit="):
        emit("INTERNAL: App run failed", error=True)
        release()
        sys.exit(int(behaviour.split("=", 1)[1]))

interrupted = threading.Event()
if "ignore-interrupt" in behaviours:
    signal.signal(signal.SIGINT, signal.SIG_IGN)
elif "die-of-interrupt" in behaviours:
    signal.signal(signal.SIGINT, signal.SIG_DFL)
else:
    signal.signal(signal.SIGINT, lambda number, frame: interrupted.set())

playing = True
frames = 0
generation = 0
closed = False  # the input has ended
held = ""  # keys of a line that has not ended, for an application that waits for the line
command = None  # the text of a command whose line has not ended
processed = 0
began = time.monotonic()
next_progress = began + random.uniform(0.01, 0.05)


def finish():
    emit(f"HSTREAM_PLAYER_OVERLAY renders={frames} launches={frames} upload-bytes={frames * 4096} "
         "device-bytes=6586368 suppressed=0 rejected-commands=0", error=True)
    if "no-newline" in behaviours:
        with write_lock:
            sys.stdout.write("App run successful")
            sys.stdout.flush()
    else:
        emit("App run successful")
    release()
    sys.exit(0)


def key(byte):
    global playing
    emit("")
    if byte == "q":
        finish()
    elif byte == "p" and playing:
        playing = False
        emit("** INFO: <bus_callback:515>: Pipeline paused")
    elif byte == "r" and not playing:
        playing = True
        emit("** INFO: <bus_callback:509>: Pipeline running")


def run(line):
    """One `@` command, as the application answers it."""
    global generation
    words = line.split()
    name = words[0] if words else ""
    if name == "seek" and len(words) == 3:
        position, number = words[1], words[2]
        if "RENDER" not in sinks:
            reason = "local-render-required" if "seek-answer" in behaviours else "nonlocal-output-active"
            emit(f"HSTREAM_SEEK status=rejected generation={number} reason={reason}")
        elif not playing:
            emit(f"HSTREAM_SEEK status=rejected generation={number} reason=pipeline-not-playing")
        else:
            generation += 1
            emit("HSTREAM_SEEK_PHASE phase=sources-stop")
            emit("HSTREAM_SEEK_PHASE phase=sources-create")
            emit("HSTREAM_SEEK_TRACKER source=last-position")
            emit(f"HSTREAM_SEEK_PHASE phase=sources-ready elapsed_ms={random.randint(200, 400)}")
            emit(f"HSTREAM_SEEK_RECREATION status=published generation={number}")
            emit("** INFO: <bus_callback:509>: Pipeline running")
            timing = f"HSTREAM_SEEK_TIMING generation={number} elapsed_ms={random.randint(800, 1600)} source_pts_ns=0"
            answer = f"HSTREAM_SEEK status=ok generation={number} position_ns={position}"
            for record in (answer, timing) if "swap-seek-records" in behaviours else (timing, answer):
                emit(record)
    elif name == "process-pause" and len(words) == 2:
        if "drop-pause-answer" not in behaviours:
            emit(f"HSTREAM_PROCESS_PAUSE status=prepared generation={words[1]}")
    elif name == "process-resume" and len(words) == 2:
        emit(f"HSTREAM_PROCESS_PAUSE status=resumed generation={words[1]}")
    elif name == "reset-progress-rate" and len(words) == 2:
        emit(f"HSTREAM_PROGRESS status=reset generation={words[1]} stage=0 instance=aggregate instances=1")
    elif name == "set-render-audio-muted" and len(words) == 2 and words[1] in ("0", "1"):
        emit(f"HSTREAM_RENDER_AUDIO muted={words[1]} branches={1 if 'RENDER' in sinks else 0}")
    elif name == "set-render-audio-muted":
        emit("runtime command failed: set-render-audio-muted requires 0 or 1", error=True)
    else:
        emit(f"runtime command failed: unknown command {name}", error=True)


while True:
    if interrupted.is_set():
        emit("** ERROR: <handle_intr:4850>: User Interrupted.. ")
        finish()
    now = time.monotonic()
    if playing:
        frames += 1
        processed = int((now - began) * 1e9)
        if desktop and now >= next_progress:
            next_progress = now + random.uniform(0.01, 0.05)
            emit(f"HSTREAM_PROGRESS processed_ns={processed} total_ns=5000000000 remaining_ns=1 eta_ns=unknown "
                 f"speed_x={random.random():.6f} fps={random.uniform(50, 60):.6f} fps_avg=55.000000 "
                 f"fraction=0.100000 stage=0 instance=aggregate instances=1 generation={generation} topology=1")
        if limit and now - began >= limit * 0.05:
            finish()
    readable, _, _ = select.select([sys.stdin.fileno()], [], [], 0.005)
    if not readable:
        continue
    block = os.read(sys.stdin.fileno(), 4096)
    if not block:
        # The input was closed: the application goes on without commands.
        if not closed:
            closed = True
            emit("stand-in: the input was closed")
        time.sleep(0.005)
        continue
    for byte in block.decode(errors="replace"):
        if command is not None:
            if byte in "\r\n":
                run(command)
                command = None
            else:
                command += byte
        elif byte == "@" and not held:
            command = ""
        elif "key-at-line-end" in behaviours:
            # An application that waits for the line: the keys of a line are acted on when it ends.
            if byte in "\r\n":
                for one in held:
                    key(one)
                held = ""
            else:
                held += byte
        elif byte not in "\r\n":
            key(byte)
