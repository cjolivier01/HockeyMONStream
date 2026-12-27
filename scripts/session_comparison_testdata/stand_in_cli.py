#!/usr/bin/env python3
"""A stand-in for the NVIDIA hstream-cli, for scripts/session_comparison_test.py.

It speaks as much of the application's protocol as the sessions of scripts/sessions ask for, with the records
the application prints: the launches that answer and end, a clean, a bounded run, the keys each at its byte
and the `@` commands at their line's end, a seek and its phases, the mute command, the desktop's pause and
preview channels, a browser preview with its status timer, and a camera's chapter that is gone. It refuses a
parent that is not its own, claims its game, prints other times on every start, and ends as the application
ends. Every launch argument a session gives changes something it prints or leaves. The first launch on a game
in a new runtime cache prints the two lines GStreamer's plugin scanner complains with while the registry is
built, as the application's first launch in a new work directory does on the RTX 4090's host, and a desktop
launch asks the kernel for SIGTERM at its parent's death, as the application does. It writes down what it finds
in its home and in the engine cache it is given.

`--stand-in=WHAT` makes it behave as an application that a change broke. A case of the test names it:
    key-at-line-end      a key is acted on only when its line ends
    swap-seek-records    the seek prints its timing record after its answer
    drop-pause-answer    a process pause is not acknowledged
    seek-answer          the refused seek gives another reason
    take-refused-seek    a seek that the discard sink refuses, and is answered so, moves the run all the same
    seek-generation      a seek's records name another generation than the command's
    lose-a-picture       a bounded run draws one picture fewer than its pairs
    other-tracker        the tracker's settings are another document
    long-horizon         progress reports a playback horizon one second longer
    stale-progress       after a seek, progress names the topology the run had before it
    far-progress         after a seek, progress says the run is a hundred seconds past where it landed
    wrong-fraction       progress gives a fraction that is not its position over its horizon
    new-progress         progress has a field no recording has
    speed-at-once        the first progress record of a start already has a speed
    eos-twice            the first camera's end reaches the mux twice, and the second camera's never
    critical             GLib complains of a programming error at every seek and at the end
    other-handler        the pipeline's state is printed by another function
    other-own-line       a line of its own that no rule keeps says something else
    write-beside         it writes a file into the game, beside the state
    write-settings       it writes a settings file
    remove-chapter       it removes one of the game's chapter links
    late-accepted        a browser's seek is answered `accepted` after it is completed
    device               the launch that names the GPU names one that is a device's
    say-signals          it says which of the interrupt and the quit it was started ignoring
    ignore-interrupt     SIGINT is ignored
    slow-interrupt       it takes a second from SIGINT to its end
    slow-start           it takes a second before it does anything
    hang                 once it has reported progress, or plays where it reports none, it hangs: it prints nothing, reads
                         nothing and takes no signal it can refuse
    die-of-interrupt     SIGINT ends it as a signal, with no handler of its own
    leave-child          a child process outlives it, keeps its output open and ignores an interrupt
    leave-bare-child     the same child, started with an environment of its own: it has none of the application's
    leave-session-child  the same child, in a session and a process group of its own
    leave-stopped-child  a child in a session of its own that is stopped, and that says so when an interrupt ends it
    leave-slow-child     a child in a session of its own that takes a third of a second from an interrupt to its end,
                         and says that it ended by it
    leave-threaded-child a child in its process group whose first thread has ended while another runs: it reads as
                         a process that has ended and is none
    helper-complains     a helper process of its own complains as GLib does, under the helper's name
    early-critical       GLib complains of a programming error before the program has its name: under `process`
    scanner-plugin       the plugin scanner, in the launch that builds the registry, says that a plugin of the build
                         itself does not load
    scanner-critical     the plugin scanner, in that launch, complains of a programming error
    write-home           it leaves a preferences file and a cache in its home, as a first launch in a new home does
    write-model          it writes a lock beside the models it finds in its home
    add-engine           it adds an engine to the engine cache it is given
    no-newline           its last line has no line end
    exit=N               it ends with status N as soon as it plays
    no-claim-release     it ends without giving up its claim on the game
    new-record           it prints a record no table knows
    crash                it dies of a signal as soon as it plays, a moment after its output has closed
    crash-slowly         its output closes as soon as it plays, and it dies of that signal only when it is interrupted
"""
import ctypes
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
# What a case reads to know how the recorder started this process.
started_ignoring = [name for name, number in (("interrupt", signal.SIGINT), ("quit", signal.SIGQUIT))
                    if signal.getsignal(number) is signal.SIG_IGN]
write_lock = threading.Lock()


def emit(text, error=False):
    """One line. A record is framed as the application frames it: a line end before it."""
    with write_lock:
        stream = sys.stderr if error else sys.stdout
        stream.write(("\n" if text.startswith("HSTREAM_") else "") + text + "\n")
        stream.flush()


def complaint(library, text, process=None, level="CRITICAL"):
    """What GLib and GStreamer print of a programming error: the process, the library, the time of day."""
    now = time.time()
    emit(f"\n({process or f'hstream-cli:{os.getpid()}'}): {library}-{level} **: "
         f"{time.strftime('%H:%M:%S', time.localtime(now))}.{int(now * 1000) % 1000:03d}: {text}", error=True)


def milliseconds():
    return f"{random.uniform(0.1, 900.0):.1f}"


def fail(text, status):
    emit(text, error=True)
    sys.exit(status)


def value(name, default=None):
    """The value of `NAME=VALUE` among the arguments."""
    return next((argument.split("=", 1)[1] for argument in arguments if argument.startswith(name + "=")), default)


options = {}
for argument in arguments:
    if argument.startswith("--options="):
        for pair in argument.split("=", 1)[1].split(","):
            key, _, setting = pair.partition("=")
            options[key] = setting

if "slow-start" in behaviours:
    time.sleep(1.0)
parent = os.environ.get("HSTREAM_UI_PARENT_PID")
if parent is not None and parent != str(os.getppid()):
    fail("hstream-cli refused a stale or invalid HSTREAM_UI_PARENT_PID", 78)
desktop = parent is not None
if desktop:
    # The application asks for this itself in a desktop launch, in place of what its starter asked for.
    ctypes.CDLL(None).prctl(1, int(signal.SIGTERM), 0, 0, 0)

if [argument for argument in arguments if not argument.startswith("--stand-in=")] == ["--benchmark-backend"]:
    print("nvidia")
    sys.exit(0)

state_home = os.environ.get("XDG_STATE_HOME", "")
if state_home:
    os.makedirs(state_home, exist_ok=True)
    home = os.environ.get("HOME", "")
    models = os.path.join(home, ".hstream", "models")
    engines = os.environ.get("HSTREAM_TENSORRT_CACHE_DIR", "")
    with open(os.path.join(state_home, "stand-in-environment.json"), "w") as stream:
        json.dump({"environment": dict(os.environ), "arguments": arguments, "directory": os.getcwd(),
                   # What it finds where the application looks for its models and its engines.
                   "home": sorted(os.listdir(home)) if os.path.isdir(home) else None,
                   "models": sorted(os.listdir(models)) if os.path.isdir(models) else None,
                   "engines": sorted(os.listdir(engines)) if os.path.isdir(engines) else None}, stream)
    if "write-home" in behaviours:
        os.makedirs(os.path.join(home, ".nv", "ComputeCache"), exist_ok=True)
        for name in (".hstream/hstream.yaml", ".nv/ComputeCache/index"):
            with open(os.path.join(home, name), "w") as stream:
                stream.write("first launch\n")
    if "write-model" in behaviours:
        with open(os.path.join(models, "detector.onnx.lock"), "w") as stream:
            stream.write("lock\n")
    if "add-engine" in behaviours:
        with open(os.path.join(engines, f"built-by-{os.getpid()}.engine"), "w") as stream:
            stream.write("engine\n")
    emit(f"HStream diagnostics: {state_home}/hstream/diagnostics/run-{time.time_ns()}-hstream-cli-"
         + "".join(random.choice("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789") for _ in range(6)))
    if "say-signals" in behaviours:
        emit(f"stand-in: started ignoring {' and '.join(started_ignoring) or 'no signal'}")

if "--version-all" in arguments:
    emit("deepstream-app version 9.2.0")
    emit("DeepStreamSDK 9.2.0")
    emit("CUDA Driver Version: 13.2")
    sys.exit(0)
if "--tensorrt-runtime-info" in arguments:
    emit("DeepStream TensorRT library: /lib/x86_64-linux-gnu/libnvinfer.so.10")
    # A device's identifier is 32 hexadecimal digits. The one that is nobody's is the recorder's placeholder.
    device = "9f8e7d6c" * 4 if "device" in behaviours else "0123456789abcdef" * 2
    emit(f"HSTREAM_TENSORRT_RUNTIME version=101601 gpu_uuid={device} gpu_name=Stand_In_GPU")
    sys.exit(0)

# What an interrupt does is settled before the game is claimed: one that comes at the claim is taken as one that
# comes later is, and an application that takes it gives its claim up.
interrupted = threading.Event()
if "ignore-interrupt" in behaviours:
    signal.signal(signal.SIGINT, signal.SIG_IGN)
elif "die-of-interrupt" in behaviours:
    signal.signal(signal.SIGINT, signal.SIG_DFL)
else:
    signal.signal(signal.SIGINT, lambda number, frame: interrupted.set())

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
    if "no-claim-release" in behaviours:
        return
    try:
        os.unlink(claim)
    except FileNotFoundError:
        pass


registry = os.path.join(os.environ.get("HSTREAM_RUNTIME_CACHE_DIR", ""), "stand-in-registry.bin")
if os.environ.get("HSTREAM_RUNTIME_CACHE_DIR") and not os.path.exists(registry):
    # The registry of plugins is built once in a runtime cache. The scanner that builds it is another process,
    # and complains of the two copies of the SDK's inference-server plugin, which do not load on the host.
    for plugin in ("/opt/nvidia/deepstream/deepstream/lib/gst-plugins/libnvdsgst_inferserver.so",
                   "/usr/lib/x86_64-linux-gnu/gstreamer-1.0/deepstream/libnvdsgst_inferserver.so"):
        complaint("GStreamer", f"Failed to load plugin '{plugin}': libgrpcclient.so: cannot open shared object file: "
                  "No such file or directory", process=f"gst-plugin-scanner:{os.getpid() + 1}", level="WARNING")
    if "scanner-plugin" in behaviours:
        complaint("GStreamer", "Failed to load plugin '/build/bin/src/gst-plugins/gst-fieldmask/libnvdsgst_dsfieldmask.so': "
                  "undefined symbol: _ZN2hm9fieldmask4LoadEv", process=f"gst-plugin-scanner:{os.getpid() + 1}", level="WARNING")
    if "scanner-critical" in behaviours:
        complaint("GLib-GObject", "g_object_class_install_property: assertion 'class->set_property != NULL' failed",
                  process=f"gst-plugin-scanner:{os.getpid() + 1}")
    with open(registry, "w") as stream:
        stream.write("registry\n")

if "early-critical" in behaviours:
    # GLib names a process `process` until the program has set its name.
    complaint("GLib-GObject", "g_object_unref: assertion 'G_IS_OBJECT (object)' failed", process=f"process:{os.getpid()}")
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


def position(seconds):
    """A time as the cameras' readers print it."""
    whole = int(seconds)
    return f"{whole // 3600}:{whole % 3600 // 60:02d}:{whole % 60:02d}.{int(round((seconds - whole) * 1e9)):09d}"


if value("--enable-sources") != "URI-MULTIPLE":
    release()
    fail("INVALID_ARGUMENT: no source is enabled", 3)
sinks = value("--enable-sinks", "")
start = float(value("--start-time", "0"))
limit = int(arguments[arguments.index("-t") + 1]) if "-t" in arguments else 0
windows = dict(pair.split(":") for pair in value("--ui-preview-windows", "").split(",") if pair)
shown = value("--ui-preview-active") if windows and "--show" in arguments else None
browser = value("--web-preview-run-id")
audio = options.get("pipeline.hmaudio.enable") == "1" or "ENCODE" in sinks
low_memory = options.get("runtime.gpu_memory_profile") == "low"
# The cameras' chapters, by camera: the game's links, as the application reads them at its start.
chapters = {}
for name in sorted(os.listdir(game)):
    if name.endswith(".MP4"):
        chapters.setdefault(name[-8:-4], []).append(name)
cameras = [chapters[camera] for camera in sorted(chapters)][:2]

startup("configuration", "Loading game configuration and saved Left/Right video assignments")
# Lines of the application's own that no record repeats and no rule keeps.
emit("Auto: using other optics." if "other-own-line" in behaviours else "Auto: using the saved experiment optics snapshot.")
# The application saves the game's settings again as it starts, and writes the tracker's settings under a
# name made from a hash of that document: the same document, the same name.
with open(os.path.join(state, "config.yaml"), "a") as stream:
    stream.write(f"# opened {time.time_ns()}\n")
os.makedirs(os.path.join(state, "hstream-runtime"), exist_ok=True)
tracker = "tracker: {}\n" + ("# another document\n" if "other-tracker" in behaviours else "")
settings = hashlib.sha256(tracker.encode()).hexdigest()[:15]
with open(os.path.join(state, "hstream-runtime", f"play_tracker_config-{settings}.yaml"), "w") as stream:
    stream.write(tracker)
emit(f"HSTREAM_TIMING scope=startup step=configuration ms={milliseconds()}")
emit("HSTREAM_HIGH_BIT_DEPTH mode=auto enabled=1 sources=14 unknown=0 minimum-source-bit-depth=10")
output = os.environ.get("HM_OUTPUT_WORK_DIR")
if output:
    os.makedirs(os.path.join(output, game_name), exist_ok=True)
archive = os.path.join(output or game, game_name, "program_4k_output-with-audio.mkv")
if "ENCODE_PROGRAM_4K_FILE" in sinks:
    emit("HSTREAM_ARCHIVE_BITRATE_REFERENCE route=program bitrate=118022000 width=7680 height=4320 "
         f"ratio=295055/82944 source={os.path.join(game, cameras[-1][-1] if cameras else 'none')}")
    emit(f"HSTREAM_OUTPUT type=archive sink=6 kind=program-4k existed=0 size=-1 mtime-ms=-1 codec=hevc path={archive}")
emit("Enabled bins: ")
bins = ["ds-fieldmask", "ds-playtracker", "hmplaycropper", "hmstitcher", "primary-gie", "source0", "source1", "tracker"]
bins += ["hmaudio0"] if audio else []
bins += [{"FAKE": "sink1", "RENDER": "sink0", "WEBRTC": "sink4", "ENCODE_PROGRAM_4K_FILE": "sink6"}.get(sink, "sink9")
         for sink in sinks.split(",") if sink]
for name in sorted(bins):
    emit("  " + name)
if low_memory:
    emit("GPU memory profile: low (GPU 0, 24082 MiB)")
startup("models", "Preparing TensorRT models and engine caches")
emit(f'TensorRT engine cache hit: "{os.environ.get("HSTREAM_TENSORRT_CACHE_DIR", "/trt")}/0940-93ca-Stand_In_GPU/'
     f'hm_roles-0940_Stand_In_GPU.onnx_{"b1_gpu0_fp16" if low_memory else "b2_gpu0_fp32"}.engine"')
if limit:
    emit(f"Bounded run: the cameras deliver {limit * 60} pairs")
startup("video", "Opening video sources and preparing output branches")
if "RENDER" in sinks and not windows and "--headless-render-video" not in arguments:
    release()
    fail("FAILED_PRECONDITION: the render sink has no window", 9)
emit(f"HSTREAM_TIMING scope=stitcher step=load-masks ms={milliseconds()}")
emit("HSTREAM_STITCHER class=CudaStitchPano cameras=2")
emit("Stitched canvas size: 12348 x 3258")


def camera_branches():
    """Each camera's preview branch reports its size on the thread that feeds it."""
    def report(camera):
        time.sleep(random.uniform(0.0, 0.02))
        emit(f"HSTREAM_PREVIEW_RESOLUTION name=source{camera}_gpu_preview_caps source=7680x4320 texture=7680x4320 "
             "budget-bytes=536870912")

    threads = [threading.Thread(target=report, args=(camera,)) for camera in (0, 1)]
    for thread in threads:
        thread.start()
    for thread in threads:
        thread.join()


def positioned():
    for camera in (0, 1):
        emit(f"URI-playlist source {camera} selected chapter 0 at local position "
             f"{position(start + (0.017729161 if camera == 0 else 0.0))}")


if shown:
    emit("HSTREAM_PREVIEW_MEMORY per-route-budget-bytes=536870912 routes=4")
    camera_branches()
positioned()
if "ENCODE_PROGRAM_4K_FILE" in sinks:
    emit("HSTREAM_ARCHIVE_BITRATE bitrate=29505500 width=3840 height=2160")
emit(f"HSTREAM_TIMING scope=startup step=video ms={milliseconds()}")
startup("decoding", "Starting decoders and waiting for the first frame")
emit(f"HSTREAM_TIMING scope=startup step=decoding ms={milliseconds()}")
startup("frames", "Pipeline is running; waiting for the first processed frame")
topology = 1
emit('HSTREAM_PIPELINE_INSPECTOR {"version":1,"kind":"session","requestId":0,"status":"ok","stage":0,'
     f'"generation":{topology},"toneControlsVersion":1}}')

# --- The browser's session ---------------------------------------------------------------------------------
operation = 1
route = "program"
layers = {"generation": "0", "players": False, "play": False, "rink": False}
due = []  # (when, artifact): what the status timer reports once a picture of the route has been painted
known = []  # the artifacts reported for the route as it is


def compact(document):
    return json.dumps(document, separators=(",", ":"))


def session_of():
    return {"version": 1, "run": browser, "stage": 0, "topology": str(topology)}


def presentation():
    emit("HSTREAM_PREVIEW_PRESENTATION " + compact(dict(
        session_of(), operation=str(operation), channel=route, channels=["program", "source0", "source1", "stitched"],
        overlays=layers, rinkMiniMapVersion=1, width=1600, height=900, seek=True,
        receiptLimits={"maxFrames": 512, "maxAgeMs": 3000})))


def artifact(kind):
    document = dict(session_of(), operation=str(operation), channel=route)
    if kind == "rink-mask":
        document.update(generation=layers["generation"], artifact=kind, status="ready", reason="")
    else:
        document.update(generation="0", artifact=kind, status="unavailable",
                        reason="Review and save a rink map for this calibration before restarting playback.")
    emit("HSTREAM_PREVIEW_OVERLAY_ARTIFACT " + compact(document))


def paint(*kinds):
    """The route changed: its artifacts are reported when a picture of it has been painted."""
    del known[:]
    for delay, kind in enumerate(kinds, 1):
        due.append((time.monotonic() + 0.04 * delay, kind))


if browser:
    if "WEBRTC" not in sinks or "pipeline.sink4.webrtc-port" not in options:
        release()
        fail("FAILED_PRECONDITION: Could not construct selectable preview: no signalling port", 9)
    emit(f" *** HStream: WebRTC preview signaling on http://0.0.0.0:{options['pipeline.sink4.webrtc-port']}/ ***")
    presentation()
    emit("HSTREAM_WEB_PLAYER_DRAWING " + compact(dict(session_of(), requestId="0", status="state", reason="", layers=0)))
    paint("rink-mini-map")

# --- The desktop's preview channels ------------------------------------------------------------------------
SIZES = {"program": "5792x3258", "stitched": "12348x3258", "source0": "7680x4320", "source1": "7680x4320"}


def first_picture(channel, number):
    emit(f"HSTREAM_PREVIEW channel={channel} status=initialized generation={number} message=GPU-resident renderer ready")
    emit(f"HSTREAM_PREVIEW channel={channel} status=ready generation={number} message=first GPU frame presented "
         f"resolution={SIZES.get(channel, '0x0')}")


if shown:
    emit(f"HSTREAM_PREVIEW_RUNTIME status=ready channel={shown} generation=2")
    emit(f"HSTREAM_PREVIEW channel={shown} status=activated generation=2 message=GPU preview branch re-armed")


def state(name):
    """The pipeline's state, as the application's bus handler prints it."""
    where = "state_changed:77" if "other-handler" in behaviours else {
        "ready": "bus_callback:522", "running": "bus_callback:509", "paused": "bus_callback:515"}[name]
    emit(f"** INFO: <{where}>: Pipeline {name}")




state("ready")
for _ in cameras:
    emit("WARNING from src_elem: No decoder available for type 'meta/x-gst-fourcc-gpmd'.")
state("running")
emit("Scoreboard overlay disabled by config reload")
emit(f"HSTREAM_TIMING scope=startup step=first-batch ms={milliseconds()}")
if shown:
    first_picture(shown, 2)
if "new-record" in behaviours:
    emit("HSTREAM_NEW_RECORD value=1")
if output:
    with open(os.path.join(output, game_name, "stand-in-output.log"), "w") as stream:
        stream.write("run\n")
    if options.get("telemetry.enabled") != "0":
        with open(os.path.join(output, game_name, "telemetry.db"), "w") as stream:
            stream.write("telemetry\n")
if "write-beside" in behaviours:
    with open(os.path.join(game, "left-in-the-game.txt"), "w") as stream:
        stream.write("stray\n")
if "write-settings" in behaviours:
    os.makedirs(os.path.join(os.environ["XDG_CONFIG_HOME"], "hstream-ui"), exist_ok=True)
    with open(os.path.join(os.environ["XDG_CONFIG_HOME"], "hstream-ui", "defaults.yaml"), "w") as stream:
        stream.write("stray: true\n")
if "remove-chapter" in behaviours:
    os.unlink(os.path.join(game, cameras[0][0]))
if "leave-child" in behaviours:
    # A helper that keeps the application's output open and does not end at an interrupt.
    subprocess.Popen(["sleep", "600"], preexec_fn=lambda: signal.signal(signal.SIGINT, signal.SIG_IGN))
if "leave-bare-child" in behaviours:
    # The same helper, as a program that gives its child a clean environment starts it: in the application's
    # process group, with nothing of the application's environment.
    subprocess.Popen(["sleep", "600"], env={"PATH": "/usr/bin:/bin"},
                     preexec_fn=lambda: signal.signal(signal.SIGINT, signal.SIG_IGN))
if "leave-session-child" in behaviours:
    # The same, as a guarded helper of the application's is started: in a session of its own, where a signal
    # to the application's process group does not reach it.
    helper = subprocess.Popen(["sleep", "600"], start_new_session=True,
                              preexec_fn=lambda: signal.signal(signal.SIGINT, signal.SIG_IGN))
    with open(os.path.join(state_home, "stand-in-helper"), "w") as stream:
        stream.write(str(helper.pid))
if "leave-stopped-child" in behaviours:
    # A helper in a session of its own that the application left stopped. It says so when an interrupt ends it,
    # which it can take only once something lets it run again.
    # The interrupt is held back until the helper waits for it: one that arrives at any moment before is taken
    # then, and none is lost between a look for it and a sleep.
    said = os.path.join(state_home, "stand-in-helper-said")
    helper = subprocess.Popen([sys.executable, "-c", (
        "import os, signal, sys\n"
        "signal.pthread_sigmask(signal.SIG_BLOCK, {signal.SIGINT})\n"
        "os.kill(os.getpid(), signal.SIGSTOP)\n"
        "signal.sigwait({signal.SIGINT})\n"
        "open(sys.argv[1], 'w').write('interrupted')\n"
        "os._exit(0)\n"), said], start_new_session=True)
    while True:
        with open(f"/proc/{helper.pid}/stat") as stream:
            if stream.read().rsplit(")", 1)[1].split()[0] == "T":
                break
        time.sleep(0.01)
    with open(os.path.join(state_home, "stand-in-helper"), "w") as stream:
        stream.write(str(helper.pid))
if "leave-slow-child" in behaviours:
    # A helper in a session of its own that takes a moment from an interrupt to its end, and says that the
    # interrupt ended it. It is there once it can take one.
    said, ready = os.path.join(state_home, "stand-in-helper-said"), os.path.join(state_home, "stand-in-helper")
    subprocess.Popen([sys.executable, "-c", (
        "import os, signal, sys, time\n"
        "signal.pthread_sigmask(signal.SIG_BLOCK, {signal.SIGINT})\n"
        "open(sys.argv[2], 'w').write(str(os.getpid()))\n"
        "signal.sigwait({signal.SIGINT})\n"
        "time.sleep(0.3)\n"
        "open(sys.argv[1], 'w').write('interrupted')\n"
        "os._exit(0)\n"), said, ready], start_new_session=True)
    while not os.path.exists(ready) or not open(ready).read():
        time.sleep(0.01)
if "leave-threaded-child" in behaviours:
    # A helper in the application's process group whose first thread ends while a second runs on. Under its own
    # number `/proc` then reads as it does for a process that has ended; its second thread says that it is none.
    # It ends at an interrupt, and is there once its first thread is gone.
    helper = subprocess.Popen([sys.executable, "-c", (
        "import ctypes, signal, threading, time\n"
        "signal.signal(signal.SIGINT, signal.SIG_DFL)\n"
        "threading.Thread(target=time.sleep, args=(600,)).start()\n"
        "ctypes.CDLL(None).pthread_exit(0)\n")])
    while True:
        with open(f"/proc/{helper.pid}/stat") as stream:
            if stream.read().rsplit(")", 1)[1].split()[0] == "Z":
                break
        time.sleep(0.01)
    with open(os.path.join(state_home, "stand-in-helper"), "w") as stream:
        stream.write(str(helper.pid))
if "helper-complains" in behaviours:
    complaint("GLib", "g_strdup: assertion 'str != NULL' failed", process=f"stand-in-helper:{os.getpid() + 2}")
if "crash" in behaviours or "crash-slowly" in behaviours:
    # A crashing application's output closes before its status can be read.
    emit("*** SIGSEGV received ***", error=True)
    sys.stdout.flush()
    sys.stderr.flush()
    release()
    os.close(1)
    os.close(2)
    # The signal is the test's own doing: no core is written and no crash report is filed for it. A limit of
    # one byte is the kernel's own way to say so where cores are piped to a reporting program, and it is asked
    # for where the limit this process was started under allows one: under a hard limit of nothing, which is
    # what a shell's `ulimit -c 0` leaves, the limit stays nothing. The process also says, just before the
    # signal, that it is not to be dumped, which holds whatever its limits are.
    hard = resource.getrlimit(resource.RLIMIT_CORE)[1]
    allowed = 1 if hard == resource.RLIM_INFINITY or hard >= 1 else 0
    resource.setrlimit(resource.RLIMIT_CORE, (allowed, allowed))
    signal.signal(signal.SIGSEGV, signal.SIG_DFL)

    def crash(*_):
        ctypes.CDLL(None).prctl(4, 0, 0, 0, 0)  # PR_SET_DUMPABLE: no
        os.kill(os.getpid(), signal.SIGSEGV)

    if "crash-slowly" in behaviours:
        # As an application that is still writing its core when it is told to stop.
        signal.signal(signal.SIGINT, crash)
        time.sleep(600)
    time.sleep(0.3)
    crash()
for behaviour in behaviours:
    if behaviour.startswith("exit="):
        emit("INTERNAL: App run failed", error=True)
        release()
        sys.exit(int(behaviour.split("=", 1)[1]))

# The run. Pictures come at a steady rate while the pipeline plays, so that a bounded run draws its pairs and
# no more, and a run that a key ends draws as many as the host got to.
RATE = 2000.0
# A run that begins this close to the end of a camera's first chapter comes to the next one.
HANDOFF = int((768.768 - start) * 60) if start >= 700 else None
playing = True
frames = 0
played = 0.0  # seconds of playing, in the host's time
resumed = time.monotonic()
generation = 0  # the progress generation
muted = os.environ.get("HSTREAM_RENDER_AUDIO_MUTED", "0")
closed = False  # the input has ended
held = ""  # keys of a line that has not ended, for an application that waits for the line
command = None  # the text of a command whose line has not ended
next_progress = time.monotonic() + random.uniform(0.01, 0.03)
ticked = time.monotonic()
longest_gap = 0.0  # the longest time this process did not run, since the desktop said it would pause it
handed_off = False
landed_ns = 0  # where the run last landed: its start, or a seek's position
reported = 0  # how many progress records it has printed since it landed there
speedless = "speed-at-once" not in behaviours  # the next progress record has no speed to give yet
sought = False  # a seek has landed


def hang():
    """An application that hangs: it takes no signal it can refuse, and does nothing more."""
    for number in (signal.SIGINT, signal.SIGTERM, signal.SIGHUP, signal.SIGQUIT):
        signal.signal(number, signal.SIG_IGN)
    while True:
        time.sleep(3600)


def stood_still():
    """Notes how long this process did not run since it last looked. Returns the time."""
    global longest_gap, ticked
    now = time.monotonic()
    longest_gap = max(longest_gap, now - ticked)
    ticked = now
    return now


def drawn():
    return limit * 60 - (1 if "lose-a-picture" in behaviours else 0) if limit and frames >= limit * 60 else frames


def finish(status=0):
    if browser:
        emit(f"HSTREAM_PREVIEW_TRANSPORT run={browser} topology={topology} admitted={frames // 3 + 1} "
             f"encoded={frames // 3} packetized={frames // 3} presented=0 rejected-presented=0 probe-failures=0", error=True)
    if "critical" in behaviours:
        complaint("GLib-GObject", "g_object_unref: assertion 'G_IS_OBJECT (object)' failed")
    for camera in (0, 0) if "eos-twice" in behaviours else random.sample((0, 1), 2):
        emit(f"nvstreammux: Successfully handled EOS for source_id={camera}")
    emit(f"HSTREAM_PLAYER_OVERLAY renders={drawn()} launches={drawn()} upload-bytes={drawn() * 4096} "
         "device-bytes=6586368 suppressed=0 rejected-commands=0", error=True)
    if "ENCODE_PROGRAM_4K_FILE" in sinks:
        with open(archive, "w") as stream:
            stream.write("archive\n")
    if status:
        emit("App run failed")
    elif "no-newline" in behaviours:
        with write_lock:
            sys.stdout.write("App run successful")
            sys.stdout.flush()
    else:
        emit("App run successful")
    release()
    sys.exit(status)


def key(byte):
    global playing, played, resumed
    emit("")
    if byte == "q":
        finish()
    elif byte == "p" and playing:
        playing = False
        played += time.monotonic() - resumed
        state("paused")
    elif byte == "r" and not playing:
        playing = True
        resumed = time.monotonic()
        state("running")


def seek(target, number, answer=None):
    """A seek that the sinks allow: the sources are replaced, the pipeline runs again, the answer follows."""
    global topology, landed_ns, reported, speedless, sought
    said = str(int(number) + 100) if "seek-generation" in behaviours else number
    emit("HSTREAM_SEEK_PHASE phase=sources-stop")
    if random.random() < 0.3:
        # One complaint of GStreamer's comes and goes at a seek.
        complaint("GStreamer", "gst_segment_clip: assertion 'segment->format == format' failed")
    if "critical" in behaviours:
        complaint("GLib-GObject", "g_object_unref: assertion 'G_IS_OBJECT (object)' failed")
    emit("HSTREAM_SEEK_PHASE phase=sources-create")
    emit("gstnvtracker: Successfully removed stream 0.")
    emit("gstnvtracker: Successfully removed stream 1.")
    emit("HSTREAM_SEEK_TRACKER source=last-position")
    if shown:
        emit("HSTREAM_PREVIEW_MEMORY per-route-budget-bytes=536870912 routes=4")
        camera_branches()
    emit(f"HSTREAM_SEEK_PHASE phase=sources-ready elapsed_ms={random.randint(200, 400)}")
    emit(f"HSTREAM_SEEK_RECREATION status=published generation={said}")
    topology += 1
    emit('HSTREAM_PIPELINE_INSPECTOR {"version":1,"kind":"session","requestId":0,"status":"ok","stage":0,'
         f'"generation":{topology},"toneControlsVersion":1}}')
    if answer:
        answer("published")
    for _ in cameras:
        emit("WARNING from src_elem: No decoder available for type 'meta/x-gst-fourcc-gpmd'.")
    positioned()
    state("running")
    if random.random() < 0.5:
        # The detector's first answer after a flush is the one from before it, or it is not.
        emit("HSTREAM_SEEK_INFERENCE element=primary_gie first-buffer-result=ok")
    # The run goes on from where the seek landed, and has no speed to give until it has played from there.
    landed_ns, reported, speedless, sought = int(target), 0, True, True
    timing = f"HSTREAM_SEEK_TIMING generation={said} elapsed_ms={random.randint(800, 1600)} source_pts_ns=0"
    done = f"HSTREAM_SEEK status=ok generation={said} position_ns={target}"
    for record in (done, timing) if "swap-seek-records" in behaviours else (timing, done):
        emit(record)


def graph(request, number):
    """The pipeline's graph, with the cameras' decoders numbered as GStreamer happened to number them."""
    nodes = [{"id": "0:8:pipeline", "appIndex": 0, "path": "8:pipeline", "parentId": "", "name": "pipeline",
              "factory": "pipeline", "type": "GstPipeline", "state": "PLAYING" if playing else "PAUSED", "bin": True},
             {"id": "0:8:pipeline/11:hmstitcher0", "appIndex": 0, "path": "8:pipeline/11:hmstitcher0",
              "parentId": "0:8:pipeline", "name": "hmstitcher0", "factory": "hmstitcher", "type": "GstHmStitcher",
              "state": "PLAYING" if playing else "PAUSED", "bin": False}]
    edges = []
    for camera, decoder in enumerate(random.sample(("0", "1"), 2)):
        source = f"0:8:pipeline/9:src_elem{camera}"
        element = f"{source}/14:nvv4l2decoder{decoder}"
        nodes.append({"id": source, "appIndex": 0, "path": source[2:], "parentId": "0:8:pipeline",
                      "name": f"src_elem{camera}", "factory": "uridecodebin", "type": "GstURIDecodeBin",
                      "state": "PLAYING" if playing else "PAUSED", "bin": True})
        nodes.append({"id": element, "appIndex": 0, "path": element[2:], "parentId": source,
                      "name": f"nvv4l2decoder{decoder}", "factory": "nvv4l2decoder", "type": "nvv4l2decoder",
                      "state": "PLAYING" if playing else "PAUSED", "bin": False})
        edges.append({"source": element, "sourcePad": "src", "sink": "0:8:pipeline/11:hmstitcher0", "sinkPad": f"sink_{camera}"})
    random.shuffle(nodes)
    emit("HSTREAM_PIPELINE_INSPECTOR " + compact({"version": 1, "kind": "graph", "requestId": int(request), "status": "ok",
                                                 "stage": 0, "generation": int(number), "nodes": nodes, "edges": edges}))


def request_of(text):
    try:
        document = json.loads(text)
    except ValueError:
        return None
    return document if isinstance(document, dict) and document.get("run") == browser else None


def run(line):
    """One `@` command, as the application answers it."""
    global generation, route, operation, layers, shown, muted, longest_gap, ticked, topology, landed_ns, reported
    name, _, rest = line.partition(" ")
    words = rest.split()
    if name in ("seek", "seek-relative") and len(words) == 2:
        target, number = words
        if name == "seek-relative":
            # A jump lands where playback had come to plus the jump, and no sooner than the start.
            target = str(max(0, int(played * 1e9) + int(target)))
        if "RENDER" not in sinks:
            reason = "local-render-required" if "seek-answer" in behaviours else "nonlocal-output-active"
            emit(f"HSTREAM_SEEK status=rejected generation={number} reason={reason}")
            if "take-refused-seek" in behaviours:
                # It says that it refused the seek, and goes where the seek asked all the same.
                landed_ns, reported = int(target), 0
        elif not playing:
            emit(f"HSTREAM_SEEK status=rejected generation={number} reason=pipeline-not-playing")
        else:
            seek(target, number)
    elif name == "inspect-pipeline" and len(words) == 3:
        graph(words[0], words[2])
    elif name == "process-pause" and len(words) == 1:
        longest_gap, ticked = 0.0, time.monotonic()
        if "drop-pause-answer" not in behaviours:
            emit(f"HSTREAM_PROCESS_PAUSE status=prepared generation={words[0]}")
    elif name == "process-resume" and len(words) == 1:
        # Not a line of the application's: what a case reads to know that the session did stop the process.
        emit(f"stand-in: the process {'was' if longest_gap >= 0.25 else 'was not'} stopped")
        emit(f"HSTREAM_PROCESS_PAUSE status=resumed generation={words[0]}")
    elif name == "reset-progress-rate" and len(words) == 1:
        generation = int(words[0])
        emit(f"HSTREAM_PROGRESS status=reset generation={words[0]} stage=0 instance=aggregate instances=1")
    elif name == "set-render-audio-muted" and len(words) == 1 and words[0] in ("0", "1"):
        muted = words[0]
        emit(f"HSTREAM_RENDER_AUDIO muted={muted} branches={1 if audio and 'RENDER' in sinks else 0}")
    elif name == "set-render-audio-muted":
        emit("runtime command failed: set-render-audio-muted requires 0 or 1", error=True)
    elif name == "set-preview-active" and len(words) == 2 and windows and "--show" in arguments:
        channel, number = words
        if shown:
            emit(f"HSTREAM_PREVIEW channel={shown} status=deactivated generation={number} "
                 "message=GPU renderer released and quiesced")
        if channel == "none":
            shown = None
            emit(f"HSTREAM_PREVIEW channel=none status=deactivated generation={number} "
                 "message=all GPU preview branches are inactive")
        elif channel in windows:
            shown = channel
            emit(f"HSTREAM_PREVIEW channel={channel} status=activated generation={number} "
                 "message=GPU preview branch activated")
            first_picture(channel, number)
        else:
            emit(f"HSTREAM_PREVIEW channel={channel} status=unavailable generation={number} message=no such channel")
    elif name == "set-preview-overlays" and len(words) == 4:
        emit(f"HSTREAM_PREVIEW_OVERLAYS status=applied generation={words[0]} players={words[1]} play={words[2]} rink={words[3]}")
    elif name == "set-player-drawing" and len(words) == 2:
        emit(f"HSTREAM_PLAYER_DRAWING status=applied generation={words[0]} layers={words[1]}")
    elif name == "set-property" and len(words) == 2:
        if words[0] in ("playcropper0", "hmstitcher0", "dsplaytracker0"):
            emit(f"runtime property {words[0]} {words[1]}", error=True)
        else:
            emit(f"runtime command failed: no element is named {words[0]}", error=True)
    elif name == "preview-route" and browser and request_of(rest):
        request = request_of(rest)
        operation, route = int(request["operation"]), request["channel"]
        emit("HSTREAM_PREVIEW_ROUTE " + compact(dict(session_of(), operation=str(operation), channel=route,
                                                    requestId=request["requestId"], status="activated",
                                                    reason="GPU preview branch activated")))
        paint("rink-mini-map")
    elif name == "preview-overlays" and browser and request_of(rest):
        request = request_of(rest)
        layers = {"generation": request["generation"], "players": request["players"], "play": request["play"],
                  "rink": request["rink"]}
        emit("HSTREAM_PREVIEW_OVERLAY_STATE " + compact(dict(session_of(), requestId=request["requestId"],
                                                            generation=layers["generation"], status="applied",
                                                            reason="", state=layers)))
        if layers["rink"]:
            due.append((time.monotonic() + 0.04, "rink-mask"))
    elif name == "preview-overlays-query" and browser and request_of(rest):
        request = request_of(rest)
        emit("HSTREAM_PREVIEW_OVERLAY_STATE " + compact(dict(session_of(), requestId=request["requestId"],
                                                            status="state", reason="", state=layers)))
        # The query's answer is followed by what is known of the route's artifacts, the mask first.
        for kind in sorted(known, key=lambda kind: kind != "rink-mask"):
            artifact(kind)
    elif name == "preview-seek" and browser and request_of(rest):
        request = request_of(rest)
        before = topology

        def answered(status, **more):
            emit("HSTREAM_PREVIEW_SEEK " + compact(dict(
                {"version": 1, "run": browser, "stage": 0, "topology": str(before)}, requestId=request["requestId"],
                status=status, reason="", resultTopology=str(topology if status == "completed" else before),
                positionNs=more.get("position"), sourcePtsNs=more.get("pts"))))

        del due[:]
        if "late-accepted" not in behaviours:
            answered("accepted")

        def published(_):
            global operation
            operation += 2
            presentation()

        seek(request["positionNs"], request["requestId"], published)
        answered("completed", position=request["positionNs"], pts="0")
        if "late-accepted" in behaviours:
            answered("accepted")
        paint(*(["rink-mask"] if layers["rink"] else []), "rink-mini-map")
    else:
        emit(f"runtime command failed: unknown command {name}", error=True)


while True:
    if interrupted.is_set():
        emit("** ERROR: <handle_intr:4850>: User Interrupted.. ")
        if "slow-interrupt" in behaviours:
            time.sleep(1.0)
        finish()
    now = stood_still()
    while due and due[0][0] <= now:
        _, kind = due.pop(0)
        known.append(kind)
        artifact(kind)
    if playing:
        frames = int((played + now - resumed) * RATE)
        if desktop and now >= next_progress and frames:
            next_progress = now + random.uniform(0.01, 0.03)
            horizon = (limit * 1000000000 if limit else 5187457837505) + (1000000000 if "long-horizon" in behaviours else 0)
            # Where the run is: where it landed and what it has played since, a twentieth of a second for each
            # progress record. That does not follow the host's clock, so a host that stalls this process does
            # not move the run.
            reported += 1
            at = landed_ns + reported * 50000000
            if sought and "far-progress" in behaviours:
                at += 100000000000
            fraction = 0.999999 if "wrong-fraction" in behaviours else at / horizon
            # The first record of a start and of a seek has no speed yet and no time left to give, as the application's.
            speed = "eta_ns=unknown speed_x=0.000000" if speedless else (
                f"eta_ns={random.randint(3000000000000, 4000000000000)} speed_x={random.uniform(1.0, 1.5):.6f}")
            speedless = False
            emit(f"HSTREAM_PROGRESS processed_ns={at} total_ns={horizon} remaining_ns={max(0, horizon - at)} {speed} "
                 f"fps={random.uniform(50, 60):.6f} fps_avg={random.uniform(50, 60):.6f} "
                 f"fraction={fraction:.6f} stage=0 instance=aggregate instances=1 generation={generation} "
                 f"topology={topology - 1 if sought and 'stale-progress' in behaviours else topology}"
                 + (" stalled=0" if "new-progress" in behaviours else ""))
            if "hang" in behaviours:
                hang()
        if "hang" in behaviours and not desktop and frames:
            # A launch that is not the desktop's reports no progress: it hangs once it plays.
            hang()
        if limit and frames >= limit * 60:
            finish()
        if HANDOFF is not None and frames >= HANDOFF and not handed_off:
            # The cameras come to the end of their first chapter, one after the other, and open the next.
            handed_off = True
            for camera, names in enumerate(cameras):
                following = os.path.join(game, names[1]) if len(names) > 1 else None
                emit(f"HSTREAM_URI_PLAYLIST_HANDOFF source={camera} next_uri=1 drain_ms={random.randint(20, 30)}")
                if following is None or not os.path.exists(following):
                    emit("ERROR from source: Resource not found.")
                    emit(f"Source file error: source={camera} path={following} gst-domain=gst-resource-error-quark gst-code=3")
                    emit("ERROR from src_elem: Could not start the next camera chapter")
                    frames = HANDOFF
                    finish(13)
                emit("WARNING from src_elem: No decoder available for type 'meta/x-gst-fourcc-gpmd'.")
                state("running")
        if HANDOFF is not None and frames >= HANDOFF + 600:
            # The end of the recording.
            frames = HANDOFF + 600
            finish()
    readable, _, _ = select.select([sys.stdin.fileno()], [], [], 0.005)
    # A process that was stopped while it waited here reads what was sent meanwhile only after this.
    stood_still()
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
