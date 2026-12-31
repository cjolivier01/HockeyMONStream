#!/usr/bin/env python3
"""The desktop's main window's lines that play, for the AMD launcher and for the one application.

    AmdWindowLineCases.py CLI [--one] [--launcher=PATH] [--finalizer=PATH] [--probe=PATH] [CASE...]

CLI is the program under test: the AMD launcher (`hstream-cli` of a ROCm build), asked for the shared graph on
Program's lines as the other cases ask it, or, with `--one`, the one application (`hstream-cli-one`). Each
case launches one line as the desktop's main window writes it for a state of its controls, word for word
and in the window's order, with the environment the window gives its runner: the lines are built from the
list of the window's words (amd_sides/WindowLine.py), which a test holds to the window's source in the places
it reads. The desktop is not started. Every control is at the value the game resolves, as an untouched control
of the window is. So a Play of Program without an archive is told to keep no scoreboard timeline, a managed
run that records names the database's directory twice, the output root's of the game and then the run's own,
which is where it records, and a launch that is no managed run is given a runtime cache.

    default_play        the window's Play as it opens: Program under the embedded windows for Stitched, Program
                        and the two cameras, Program shown, the DriveGPT database on and no export, which makes
                        it a managed run for the telemetry alone
    paced_exports       Play at normal speed with every export on: the Program archive, the 4K copy, the mobile
                        copy and the stitched archive beside the preview, a managed run. The window's structural
                        file names no scaling filter for the stitched archive: the launcher ends the launch for
                        it, and the application plays with the default filter
    render_off          Render off under the embedded windows, the database off: the render sink with no
                        channel shown and the sound muted
    exports_alone       no embedded window and Render off, the Program archive on: archives alone, managed
    nothing             no embedded window, Render off, nothing on: the sink that discards alone
    stitched            Stitching Calibration mode on the calibrated game: the stitched line under the monitor
    another_method      default_play with the Synchronization control at another method than the game is saved
                        with: the launcher plays it, the application refuses it before the game is claimed
    another_precision   default_play with the precision's box moved to the other precision than the frame the
                        game's rink mask keeps: the launcher plays it, the application refuses it before the
                        game is claimed: eight bits by the line's own word in a sentence of their own, ten
                        bits over a frame kept at eight as the mask made again
    moved_precision     default_play with the box moved to the kept frame's own precision: both play it; the
                        application reads the kept frame before the game is claimed

A launch has no limit of time, as the window's has none: a case stops it with the window's own `q` once its
pairs have come. The window's variable of its own process names the launch's parent, as either program requires:
the case's process, or, for a managed run, the finalizer that supervises it. The window itself starts its
runner under a process guard, which names itself in that variable, and supervises a managed run without a
finalizer; a case starts the program itself. The two lines the application refuses are launched without a
managed run's manifest and variables, which the window makes before it launches: the refusal comes before
either is read. What both programs are held to
alike is written once (`played`, `published`); where the answer is one program's own, the case names what each
says (ANSWERS).

A case's line has what the window writes for its state, but for three things. On it are `--show` on a line
with a preview and the stitched preview's whole group on the stitched line (unit 30e), the reference's word
(`--stitch-frame-time`) on every line of a game whose reference is not the baseline's, the stitched line among
them (unit 30b), and the variable of the scoreboard layout's frame at a directory of the case's own, as the
window names one of its own (unit 30d); a launch that is never paused keeps no picture there, and the case
holds the directory empty. Not on it, though the window writes each on a line that plays: the calibration's
owner, which the window reserves in the game's settings before every Play and names by a word
(`--clean-expected-invalidation-id`) and a variable; the failure analysis' binding, a variable of every launch;
and the output root's variable of a managed run, of whose four variables a case's supervisor, the finalizer,
gives three. And no case is a desktop, so none hands the launch a claim of the game.

With the layout's variable the application gives its cropper the reading property and the size of the layout's
preview, resolves the directory of a scoreboard timeline, prepares the recording's clock for the layout's
capture, with the cropper's timeline and origin, and on a line without a cropper configures the stitcher for
that capture. A board's corners are given to a stitcher at the launch only where a reading layout is in use, by
either program, with the variable or without. The game of these cases has no board in use, and what that leaves
of the variable is held three ways. The directory it names is empty behind every launch. No launch writes a
scoreboard timeline: a Play of Program without an archive is told to keep none, and a line that keeps one has no
reading to keep. And with `--one --launcher=PATH --probe=PATH` the line that writes the Program archive by both
programs (`exports_alone`) is launched twice more, by the launcher and by the application without the variable,
and the archive comparer (amd_sides/ArchivePairs.py) says what the application's archive differs by from each
(`BESIDE`): from its own without the variable in no picture that both archives hold, whatever rate either
launch says; from the launcher's in what the two programs' own bit rates make of the same pictures, which is
listed with both rates. Of either, the sound samples are held where the two archives decode the same count of
them.

It needs HSTREAM_AMD_TEST_GAME_ID and HSTREAM_AMD_TEST_START_SECONDS for a saved, unrotated, calibrated game
under HM_GAME_DIR whose scoreboard is switched off and that has a reviewed rink map, the finalizer
(`--finalizer=PATH`, `hstream-finalize`) for the managed runs, ffprobe, and PyYAML; with the launcher beside
the application the comparer runs ffmpeg as well. The reference's word is the game's saved text as PyYAML reads
it, which is the window's spelling for a reference of whole seconds; a reference with a fraction of a second
reads as a number and is not built. Every case plays a private copy of the game. Every preview draws into no
window, and the default sound device of a launch is one that plays nothing. With HSTREAM_AMD_TEST_LOGS, a
directory, what each launch printed is kept there.

amd_window_line_case_test plays every case against a stand-in program (AmdWindowLineStandIn.py): no GPU.
"""

import copy
import importlib.util
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import time
import traceback
import uuid


def module(name, directory=""):
    """A file beside this one, loaded once."""
    if name not in module.loaded:
        spec = importlib.util.spec_from_file_location(name, Path(__file__).parent / directory / (name + ".py"))
        module.loaded[name] = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module.loaded[name])
    return module.loaded[name]


module.loaded = {}

# The window's words (amd_sides/WindowLine.py), the recording cases, whose private game and launches these
# cases use (AmdRestCases.py), and the preview cases, whose records of a window they read (AmdPreviewCases.py).
window = module("WindowLine", "amd_sides")
rest = module("AmdRestCases")
Case, Followed, lifecycle, launches, text_of = rest.Case, rest.Followed, rest.lifecycle, rest.launches, rest.text_of


def previews():
    return module("AmdPreviewCases")


CASES = ["default_play", "paced_exports", "render_off", "exports_alone", "nothing", "stitched", "another_method",
         "another_precision", "moved_precision"]

# How many pairs a launch has reported, after its preview's first picture where it shows one, when it is told
# to stop.
STOPPED_AFTER = 30

# What each program says where the answer is one program's own.
#   refused     a line whose Synchronization control is at another method than the game is saved with, and one
#               whose precision is not the one of the frame the game's rink mask keeps: the launcher reads
#               neither key on a line that plays and plays the line (None); the application's start-up refuses
#               it before the game is claimed, with status 78 and one line, these words in it
#   stitched_archive
#               a line with the stitched archive under the window's structural file, which names no scaling
#               filter for that archive's sink: the launcher assumes none and ends the launch with status 1 in
#               these words, before a pair is played; the application takes the sink as its parser leaves it,
#               with the default filter, and plays (None)
REFUSED_AT_THE_START = "The AMD application does not yet support %s (hm::application::StartUp)"
METHOD = ("synchronizing the cameras again: the launch's options or overlay name stitching.sync_method=%s, and the "
          "settings of %s under the launch's own give %s; for another method than a game's cameras were "
          "synchronized with the application's configurator can drop the game's saved camera roles and offsets and "
          "synchronize the cameras again, which a line that plays does not")
PRECISION = ("making the rink mask again at another precision: the launch's options or overlay name "
             "pipeline.hmstitcher.properties.high-bit-depth=%s, which stitches at %s, and the rink mask of %s keeps "
             "the frame it was made from at %s (%s): the application's configurator makes the mask again for "
             "another precision, which a line that plays does not")
EIGHT_BITS = ("stitching at eight bits by the launch's own word: the launch's options or overlay name "
              "pipeline.hmstitcher.properties.high-bit-depth=%s, which stitches at eight bits, and the settings of "
              "%s under the launch's own give %s; a stitch at eight bits that a launch's own word asks for is not "
              "played yet")
NO_FILTER = ("hstream-cli: INVALID_ARGUMENT: The stitched archive needs a scaling filter: "
             "pipeline.sink5.interpolation-method")
ANSWERS = {
    "launcher": dict(refused=None, stitched_archive=NO_FILTER),
    "one": dict(refused=dict(method=METHOD, precision=PRECISION, eight_bits=EIGHT_BITS), stitched_archive=None),
}
# The two formats a rink mask's frame is kept in, and the precision each is.
KEPT = {"half4-bits": "ten bits", "rgba8": "eight bits"}
# The one case whose program is started in an empty directory of the case's own: the window starts its runner
# in its runtime root, which is no test's directory, and a launch leaves nothing where it stands.
ELSEWHERE = "render_off"
# What each case that both programs play switches in the window, from the window as it opens.
PLAYS = {
    "default_play": dict(),
    "paced_exports": dict(realtime=True, archives=list(window.ARCHIVES)),
    "render_off": dict(render=False, drivegpt=False),
    "exports_alone": dict(embedded=False, render=False, archives=["ENCODE_FILE"]),
    "nothing": dict(embedded=False, render=False, drivegpt=False),
    "stitched": dict(calibration_mode=True),
}


# The one case whose line writes an archive that both programs write: the Program archive alone. (With the
# stitched archive on the line the launcher ends the launch.)
BESIDE = "exports_alone"
# What a program says of an archive it opens: the rate it encodes at.
ARCHIVE_RATE = re.compile(r"^HSTREAM_AMD_ARCHIVE sink=\d+ width=\d+ height=\d+ bitrate-kbps=(\d+)$")
# What the archive comparer may say of two launches of one line (the names of its differences, and the facts of
# a track and of the video's stream): each launch is stopped by the window's `q` at a pair of its own, so one
# archive can be the longer, and the comparer then compares the pictures and the samples both hold. The last
# samples of the shorter are an encoder's end and need not be the longer's there: the samples are asked apart,
# where the two archives decode the same count of them. Whether the pictures both hold are the same pictures
# is asked apart as well, by the rates. The rules an archive answers by itself are no difference of two
# launches: one that a stopped launch's archive breaks is said with the pair, and not held here (they are held
# of bounded runs, by the archives' own cases).
MAY_DIFFER = ("track", "video", "times", "pictures", "sound samples")
LENGTH_FACTS = {"track": ("frames", "video_duration_ns", "audio_end_sample", "audio_frames"),
                "video": ("avg_frame_rate",)}
OWN_RULES = ("rules in A", "rules in B")


def merged(under, over):
    """A document with another's values over it, map by map."""
    result = dict(under)
    for key, value in over.items():
        result[key] = merged(result[key], value) if isinstance(value, dict) and isinstance(result.get(key), dict) \
            else value
    return result


class Line:
    """A case's private copy of the game with what the window reads of it: the settings the game resolves, by
    which an untouched control is filled; the game's reference, where it is not the baseline's; and the frame
    its rink mask keeps."""

    def __init__(self, context, name):
        import yaml
        self.context, self.name = context, name
        # The window names the structural file of its configuration root, a directory that holds the whole
        # configuration, and names that root to its runner. A test's own files hold links to a few files of
        # that directory: the file such a link names is the structural file, and its directory the root.
        self.structural = Path(os.path.realpath(context.structural))
        assert self.structural.is_file(), (
            name, "the cases need the structural file: among the rule's data, or of HM_CONFIG_ROOT",
            str(context.structural))
        self.case = Case(context, name)
        baseline = yaml.safe_load((self.structural.parent / "baseline.yaml").read_text())
        saved = yaml.safe_load((self.case.game / "_hockeymon" / "config.yaml").read_text()) or {}
        self.settings = merged(baseline, saved)
        # The one control the window still reads under its older name, where a game saves it so.
        older = ((saved.get("hstream_ui") or {}).get("camera_controls") or {}).get("Zoom_In_Aggressiveness")
        if older is not None and "zoom_in_aggressiveness" not in ((saved.get("rink") or {}).get("camera") or {}):
            self.settings["rink"]["camera"]["zoom_in_aggressiveness"] = older
        reference = self.settings["stitching"]["stitch_frame_time"]
        self.reference = reference if reference != baseline["stitching"]["stitch_frame_time"] else None
        self.method = self.settings["stitching"]["sync_method"]
        # The precision's mode the game resolves, as the settings spell a mode.
        mode = self.settings["pipeline"]["hmstitcher"]["properties"]["high-bit-depth"]
        self.mode = {True: "true", False: "false"}.get(mode, str(mode))
        frame = (saved.get("rink") or {}).get("mask_frame") or {}
        self.kept = None
        if frame.get("input_id") and frame.get("selection") != "auto":
            manifest = self.case.game / "_hockeymon" / "rink-mask-input" / frame["input_id"] / "manifest.yaml"
            self.kept = yaml.safe_load(manifest.read_text())["format"]
        self.work_root = context.directory / ("%s-%s-work" % (name, context.role))
        self.stands = context.directory / ("%s-%s-stands" % (name, context.role)) if name == ELSEWHERE else None
        # The directory the layout's variable names: the window's is one of its own, and so is the case's.
        self.layout_frames = context.directory / ("%s-%s-layout-frames" % (name, context.role))
        self.without_the_variable = False

    def play(self, **switched):
        """A state of the window for this game: its paths and its start, and what the case switches."""
        return window.Play(self.context.game, str(self.structural),
                           start=window_time(self.context.start),
                           telemetry_directory=self.work_root / self.context.game, **switched)

    def words(self, play):
        args = window.words(play, self.settings)
        if self.reference:
            # The reference's word stands behind the method's, as the window writes it, on every line.
            at = next(index for index, word in enumerate(args) if word.startswith("--options=stitching.sync_method="))
            args.insert(at + 1, "--stitch-frame-time=" + self.reference)
        return args

    def environment(self, play):
        """The window's environment for the launch, with a runtime cache of the case's own where the launch is
        no managed run, a directory of the case's own for the scoreboard layout's picture, a preview that draws
        into no window and a default sound device that plays nothing. `without_the_variable` is no line of the
        window's: the launch the application's archive is compared with."""
        cache = self.context.directory / (self.name + "-" + self.context.role + "-runtime")
        # The window's is a temporary directory of its user's own, with no bit for anybody else.
        self.layout_frames.mkdir(mode=0o700, exist_ok=True)
        env = window.environment(play, self.case.root, self.structural.parent, os.getpid(), runtime_cache=cache,
                                 layout_frames=None if self.without_the_variable else self.layout_frames)
        if window.RUNTIME_CACHE in env:
            cache.mkdir(exist_ok=True)
        # The window's line names no sound device, so a launch opens ALSA's `default`. The file is the whole of
        # ALSA's configuration for the launch and not an addition to the system's, whose own files are read
        # after an addition and name the session's sound server as `default`: the null device behind a wrapper
        # that offers linear PCM alone, as the preview's cases define theirs under a name.
        devices = self.context.directory / (self.name + "-" + self.context.role + "-asound.conf")
        devices.write_text("pcm.null { type null }\n"
                           "pcm.!default { type linear slave { pcm null format S16_LE } }\n")
        env.update(HSTREAM_AMD_PREVIEW_OFFSCREEN="1", ALSA_CONFIG_PATH=str(devices))
        return env


def window_time(seconds):
    """A start as the window writes one: hours, minutes and seconds, with thousandths where there are any."""
    thousandths = round(float(seconds) * 1000)
    whole, rest_ms = divmod(thousandths, 1000)
    text = "%02d:%02d:%02d" % (whole // 3600, whole // 60 % 60, whole % 60)
    return text + (".%03d" % rest_ms if rest_ms else "")


def shown_channel(play):
    """The channel the launch shows first, or nothing where it shows none."""
    if not (play.embedded and play.render):
        return None
    return play.active or ("stitched" if play.calibration_mode else "program")


def first_request(role, play):
    """The request a program answers its launch's own selection of a channel under."""
    return previews().ANSWERS[role]["first"]


def stopped_when(role, play):
    """Whether a run's lines so far say that it is to be told to stop: its preview's first picture, where it
    shows a channel, and STOPPED_AFTER pairs since."""
    channel = shown_channel(play)
    ready = previews().ready(channel, first_request(role, play)) if channel else None

    def when(lines):
        since = 0
        if ready:
            since = next((index for index, line in enumerate(lines) if line.startswith(ready)), None)
            if since is None:
                return False
        return sum(line.startswith("HSTREAM_AMD_FRAME ") for line in lines[since:]) >= STOPPED_AFTER
    return when


def started(line, play, args, steps=()):
    """One launch on a case's game with the window's environment for `play`, read to its end. The launcher is
    asked for the shared graph on Program's lines, as the other cases ask it; the stitched line has no
    runner's name, which is Program's."""
    case, context = line.case, line.context
    env = case.environment(context.application, line.environment(play))
    if play.calibration_mode:
        env.pop("HSTREAM_AMD_PROGRAM_RUNNER", None)
    if line.without_the_variable:
        # Whatever the caller's own environment holds: a case's environment is the caller's with the window's.
        env.pop(window.LAYOUT_FRAMES, None)
    run = launches().play(args, env, steps, context.patience)
    case.roles[id(run)] = context.role
    case.keep(text_of(run), context.role)
    return run


def launched(line, play):
    """One launch of the window's line for `play`, stopped by the window's `q`; under the finalizer where the
    window makes the launch a managed run. Returns the launch, the lines its program printed with the time
    each was read at, and, for a managed run, its number and working directory."""
    case, context = line.case, line.context
    role = context.role
    args = [context.cli, *line.words(play)]
    when = stopped_when(role, play)
    if line.stands is not None:
        # A shell that becomes the program once it stands in the case's directory: the program's parent is
        # still the case's process.
        line.stands.mkdir()
        args = ["/bin/sh", "-c", 'cd "$0" && exec "$@"', str(line.stands), *args]
    if not play.managed():
        seen = []

        def enough(text):
            seen.append(text.rstrip("\n"))
            return when(seen)
        run = started(line, play, args, [(enough, "q")])
        return run, run.log, None, None
    assert context.finalizer, (line.name, "the case needs the finalizer: --finalizer=PATH")
    run_id = "window-" + uuid.uuid4().hex
    work = line.work_root / context.game / "runs" / run_id
    # The window's last word, once it has the run's manifest: the database's directory again, the run's own.
    args = args + window.started_words(play, work)
    alone = not play.archives
    # The window's variable names its runner's parent, and either program refuses a launch whose parent is
    # another process. A managed run's runner is its supervisor's child: the window's where the window
    # supervises the run itself, and here the finalizer's, which a shell becomes once it has named its own
    # process in the variable.
    args = ["/bin/sh", "-c", 'HSTREAM_UI_PARENT_PID=$$ exec "$@"', "supervised",
            context.finalizer, "--game-dir", str(case.game), "--work-root", str(line.work_root), "--run-id", run_id,
            *(["--telemetry-only"] if alone else []), "--", *args]
    with Followed(work / "pipeline.log", [(when, "q")]) as followed:
        run = started(line, play, args, [(launches().After(0), followed.hand)])
    case.keep(followed.text, role + "-program")
    return run, followed.log, run_id, work


def played(line, play, run, log, what=""):
    """What a launch of the window's line that plays is held to, by either program: it was not refused, it was
    told to stop and ended well, its pairs are counted from the first with none left out, the first lies at
    the start, and the channel it shows said its first picture once. Returns the pairs it reported, the
    seconds from the launch to its first pair, and its last record where that was read."""
    context, name = line.context, line.name + what
    text = text_of(run) + ("" if log is run.log else "\n".join(entry for _, entry in log))
    tail = text[-3000:]
    assert "does not yet support" not in text, (name, "the line was refused", tail)
    assert run.code == 0, (name, "the status", run.code, tail)
    assert "ERROR from" not in text and "Internal data stream error" not in text, (name, "an error", tail)
    assert "MIOpen Error" not in text, (name, "MIOpen could not keep its kernels", tail)
    lines = [entry.strip() for _, entry in log]
    records = [dict(word.split("=", 1) for word in entry.split()[1:]) for entry in lines
               if entry.startswith("HSTREAM_AMD_FRAME ")]
    frames = [(int(record["sequence"]), int(record["time-ns"])) for record in records]
    assert len(frames) >= STOPPED_AFTER and [sequence for sequence, _ in frames] == list(range(len(frames))), (
        name, "the pairs", frames[:5], len(frames), tail)
    period = context.period
    start_ns = int(float(context.start) * 10**9)
    assert 0 <= frames[0][1] - start_ns < period, (name, "the first pair", frames[0], context.start)
    for index, (_, moment) in enumerate(frames):
        assert abs(moment - (frames[0][1] + index * period)) <= 1000, (
            name, "a pair is not one period after the one before it", index, moment)
    channel = shown_channel(play)
    ready = [entry for entry in lines if entry.startswith("HSTREAM_PREVIEW channel=") and " status=ready " in entry]
    if channel:
        wanted = previews().ready(channel, first_request(context.role, play))
        assert len(ready) == 1 and ready[0].startswith(wanted), (name, "the preview's first picture", ready, wanted)
    else:
        assert not ready, (name, "a channel that is not shown said a picture", ready)
    last = [entry for entry in lines if entry.startswith("HSTREAM_AMD_COMPLETE ")]
    counted = "HSTREAM_AMD_COMPLETE frames=%d " % len(frames)
    assert len(last) <= 1 and all(entry.startswith(counted) for entry in last), (
        name, "the last record", last, len(frames))
    assert not line.case.claimed(), (name, "claimed")
    assert not run.left, (name, "a process is left", run.left)
    first_pair = next(moment for moment, entry in log if entry.startswith("HSTREAM_AMD_FRAME "))
    return len(frames), round(first_pair, 3), last[0] if last else None


def published(line, play, run, run_id, work, what="", keep=None):
    """What a managed run of the window's line leaves: the receipt complete, the working directory gone, and
    in the game's directory the recording where the database is on and each archive of the line with its
    sidecar. Returns the kinds it published and what it leaves in the game's state. With `keep`, a directory,
    the archives are moved there under the names they were published with, for a comparison."""
    import yaml
    case, name = line.case, line.name + what
    receipt_name = "hstream-job-" + run_id + ".yaml"
    receipt = yaml.safe_load((case.game / "_hockeymon" / receipt_name).read_text())
    assert receipt["state"] == "complete" and not work.exists(), (name, "the receipt", receipt["state"], str(work))
    kinds = sorted(item["kind"] for item in receipt["artifacts"])
    videos = {"ENCODE_FILE": "program", "ENCODE_PROGRAM_4K_FILE": "program-4k",
              "ENCODE_PROGRAM_MOBILE_FILE": "program-mobile", "ENCODE_STITCHED_FILE": "stitched"}
    wanted = sorted(videos[sink] for sink in play.archives)
    assert sorted(kind for kind in kinds if kind in videos.values()) == wanted, (name, "the archives", kinds, wanted)
    assert kinds.count("sidecar") == len(wanted), (name, "a sidecar an archive", kinds)
    assert ("telemetry" in kinds) == play.capture_telemetry(), (name, "the recording", kinds)
    assert bool(receipt.get("telemetry_only")) == (not play.archives), (name, "the receipt's kind", receipt)
    for item in receipt["artifacts"]:
        path = Path(item["destination"])
        assert path.parent == case.game and path.stat().st_size > 0, (name, "a published file", item)
        if keep is not None and item["kind"] in videos.values():
            keep.mkdir(parents=True, exist_ok=True)
            shutil.move(str(path), str(keep / path.name))
        else:
            path.unlink()
    return kinds, [receipt_name, rest.PUBLICATION_LOCK]


def recorded(line, play, log, work, what=""):
    """Where a managed run of the window's line recorded: in the run's own directory, which is the directory
    the window names last; a launch that records nothing names no database. Returns the database's path."""
    name = line.name + what
    said = [entry.strip()[len("HSTREAM_TELEMETRY manifest="):] for _, entry in log
            if entry.strip().startswith("HSTREAM_TELEMETRY manifest=")]
    if not play.capture_telemetry():
        assert not said, (name, "a launch that records nothing named a database", said)
        return None
    assert len(said) == 1 and Path(said[0]).parent == work, (
        name, "the recording's directory is the run's own", said, str(work))
    return said[0]


def no_timeline(line, text, kinds=()):
    """No launch of these lines writes a scoreboard timeline: a Play of Program without an archive is told to
    keep none, and the game reads no board, so a line that keeps one has no reading to keep. Held where a
    timeline would show: among a managed run's artifacts (`kinds`), in the program's own record of the file,
    and as a file in the game's directory or under the case's output root. Asked while the game's copy stands."""
    name = line.name
    assert "scoreboard" not in kinds, (name, "a scoreboard timeline was published", kinds)
    said = [entry.strip() for entry in text.splitlines() if entry.strip().startswith("Scoreboard timeline: ")]
    assert not said, (name, "a scoreboard timeline was written", said)
    written = sorted(str(path) for root in (line.case.game, line.work_root) if root.exists()
                     for path in root.rglob("*_scoreboard*.jsonl"))
    assert not written, (name, "a scoreboard timeline was written", written)


def archive_pairs(context, one, other, kind):
    """The archive comparer's own account of what two directories hold of one kind (amd_sides/ArchivePairs.py
    --json): its differences by name and its numbers. A pair that could not be compared is no answer."""
    assert context.probe, ("the archives' comparison needs the clip probe: --probe=PATH")
    comparer = Path(__file__).with_name("amd_sides") / "ArchivePairs.py"
    with tempfile.TemporaryDirectory(prefix="archive-pairs-") as scratch:
        told = Path(scratch) / "pairs.json"
        done = subprocess.run([sys.executable, "-B", str(comparer), "--probe", context.probe, "--kinds", kind,
                               "--json", str(told), str(one), str(other)], capture_output=True, text=True,
                              timeout=1800)
        logs = os.environ.get("HSTREAM_AMD_TEST_LOGS")
        if logs:
            # The comparer's own lines, kept with the launches' output.
            Path(logs, "archive-pairs-%s-%s.log" % (Path(one).name, Path(other).name)).write_text(
                done.stdout + done.stderr)
        assert done.returncode in (0, 1) and told.exists(), (
            "the archives could not be compared", done.returncode, done.stdout[-1500:], done.stderr[-500:])
        return json.loads(told.read_text())


def held_beside(name, what, told, same_pictures):
    """What the comparer's account (`told`) of the Program archive of two launches of one line is held to.
    Nothing differs but what a stop at another pair explains (MAY_DIFFER; of a track the length of its pictures
    and of its sound alone, and of the video's facts the rate the container works out from that length).
    The pictures both archives hold are each at the same time. With `same_pictures` those pictures are the
    same pictures, each of them: the application's own pair always, and the launcher's where the two programs
    say one rate; at two programs' two rates they are not asked. Where the two archives decode the same count
    of sound samples, each sample is the same; where a stop at another pair makes one the longer, the samples
    are said with the pair and not held. Returns what is said of the pair."""
    numbers = told["kinds"]["program"]
    stems = tuple("DIFFERS program %s: " % kind for kind in MAY_DIFFER + OWN_RULES)
    others = [entry for entry in told["differences"] if not entry.startswith(stems)]
    for entry in told["differences"]:
        for kind, explained in LENGTH_FACTS.items():
            stem = "DIFFERS program %s: " % kind
            if entry.startswith(stem):
                facts = [fact.split(" A=", 1)[0] for fact in entry[len(stem):].split("; ")]
                if any(fact not in explained for fact in facts):
                    others.append(entry)
    assert not others, (name, "the archives differ in what no stop explains", what, others)
    shared = min(numbers["pictures_a"], numbers["pictures_b"])
    assert shared >= STOPPED_AFTER and numbers["times_apart"] == 0, (
        name, "the pictures both archives hold are at other times", what,
        numbers["pictures_a"], numbers["pictures_b"], numbers["times_apart"])
    if same_pictures:
        assert numbers["pictures_the_same"] == shared, (
            name, "the pictures both archives hold are not the same pictures", what, numbers["pictures_the_same"],
            shared, numbers.get("psnr_least"))
    said = dict(pictures=[numbers["pictures_a"], numbers["pictures_b"]], the_same=numbers["pictures_the_same"])
    if numbers.get("samples_a") is not None:
        said["samples"] = [numbers["samples_a"], numbers["samples_b"]]
        said["samples_apart"] = numbers["samples_apart"]
        if numbers["samples_a"] == numbers["samples_b"]:
            assert numbers["samples_apart"] == 0, (
                name, "the sound samples both archives hold are not the same samples", what,
                numbers["samples_apart"], numbers["samples_a"], numbers.get("samples_apart_most"))
    if numbers.get("psnr_least") is not None:
        said["least_db"] = round(numbers["psnr_least"], 2)
    rules = [entry for entry in told["differences"]
             if entry.startswith(tuple("DIFFERS program %s: " % kind for kind in OWN_RULES))]
    if rules:
        said["rules"] = rules
    return said


def nothing_kept(line):
    """The directory the layout's variable names holds nothing behind a launch: a paused run alone keeps a
    picture for the layout's editor there, and no case pauses its launch."""
    kept = sorted(path.name for path in line.layout_frames.iterdir())
    assert not kept, (line.name, "a launch that was never paused kept a picture for the layout", kept)


def ended_for_the_filter(line, play, words):
    """A line with the stitched archive by a program that assumes no scaling filter for it: the launch ends
    with status 1 in `words`, with no pair played, the game given back, no process left and no artifact of the
    calibration changed. What a supervisor leaves of a run that ended so is its own, and is said, not held."""
    case, context, name = line.case, line.context, line.name
    harness = lifecycle()
    run, log, run_id, work = launched(line, play)
    try:
        text = text_of(run) + "\n".join(entry for _, entry in log)
        assert run.code == 1, (name, "the status of a launch that ends for the filter", run.code, text[-2000:])
        said = [entry.strip() for _, entry in log if "needs a scaling filter" in entry]
        assert said == [words], (name, "the program's words for the filter", said, words)
        assert not any(entry.startswith("HSTREAM_AMD_FRAME ") for _, entry in log), (name, "a pair was played")
        assert not case.claimed() and not run.left, (name, "claimed, or a process is left", run.left)
        after = harness.saved_state(case.root, context.game)
        changed = sorted(path for path in set(case.before) | set(after) if case.before.get(path) != after.get(path))
        artifacts = [path for path in changed
                     if path.endswith((".pto", ".tif", ".png")) or path == "stitching_canvas_provenance"]
        assert not artifacts, (name, "an artifact of the calibration changed", artifacts)
        no_timeline(line, text)
        nothing_kept(line)
        print(json.dumps(dict(case=name, role=context.role, exit=run.code, played=False, words=words,
                              sinks=",".join(window.sinks(play)), changed=changed,
                              work_left=bool(work and work.exists()))), flush=True)
        shutil.rmtree(case.root, ignore_errors=True)
    except BaseException:
        print(text_of(run), file=sys.stderr)
        raise


def plays_case(line, keep=None, beside=None, **switched):
    """One line of the window's that plays, by either program; but a line with the stitched archive ends, by a
    program that assumes no scaling filter for it, in that program's own words. With `keep`, a directory, the
    launch's archives are kept there; `beside` is said with the launch where it is one a case makes beside its
    own. Returns what the launch said of itself: the rates its archives are encoded at among it."""
    context, name = line.context, line.name
    play = line.play(**switched)
    no_filter = context.answers_of_the_window["stitched_archive"]
    if no_filter and "ENCODE_STITCHED_FILE" in play.archives:
        return ended_for_the_filter(line, play, no_filter)
    run, log, run_id, work = launched(line, play)
    try:
        frames, first_pair, last = played(line, play, run, log)
        database = recorded(line, play, log, work)
        kinds, leaves = published(line, play, run, run_id, work, keep=keep) if play.managed() else ([], [])
        no_timeline(line, text_of(run) + "\n" + "\n".join(entry for _, entry in log), kinds)
        changed = line.case.close(also=leaves)
        left = sorted(path.name for path in line.stands.iterdir()) if line.stands is not None else []
        assert not left, (name, "the launch left a file where it stood", left)
        nothing_kept(line)
        told = dict(case=name, role=context.role, exit=run.code, sinks=",".join(window.sinks(play)),
                    frames=frames, first_pair_s=first_pair, last=last, published=kinds,
                    recorded_in_the_run=bool(database),
                    changed=[path for path in changed if not path.startswith("hstream-job-")])
        rates = [int(found.group(1)) for found in (ARCHIVE_RATE.match(entry.strip()) for _, entry in log) if found]
        if rates:
            told["archive_kbps"] = rates
        if beside:
            told["beside"] = beside
        print(json.dumps(told), flush=True)
        return told
    except BaseException:
        print(text_of(run), file=sys.stderr)
        raise


def beside_case(line, **switched):
    """The line that writes the Program archive by both programs, by the one application with the launcher
    beside it: the application's launch as every case's, then two more launches of the line, each on a copy
    of the game of its own, and the archive comparer's account of the application's archive against each.

    The application's own without the layout's variable, which is no line of the window's: one program, so
    every picture both archives hold has to be the same picture, whatever rate either launch says. That is what
    the variable changes of the application's pictures on a game with no board in use: nothing.

    The launcher's of the same line, with the variable: the two programs encode the window's line, which names
    no rate, at rates of their own, so their pictures are not asked to be the same; each rate is said, and what
    the comparer measures between the pictures. Where the two say one rate, the pictures have to be the same."""
    context, name = line.context, line.name
    # A stand-in's test gives the program of the launch without the variable and its own comparer.
    compare = getattr(context, "pairs_of_the_window", None) or (
        lambda one, other, kind: archive_pairs(context, one, other, kind))
    archives = context.directory / (name + "-archives")
    ours = plays_case(line, keep=archives / "one", **switched)
    control = copy.copy(context)
    control.cli = getattr(context, "without_the_variable", context.cli)
    without = Line(control, name + "-without")
    without.without_the_variable = True
    theirs = copy.copy(context)
    theirs.cli, theirs.application, theirs.role = context.launcher, False, "launcher"
    theirs.answers, theirs.answers_of_the_window = rest.ANSWERS["launcher"], ANSWERS["launcher"]
    said = dict(case=name, role=context.role, compared=True)
    for what, other, directory in (("without the layout's variable", without, archives / "without"),
                                   ("the launcher's", Line(theirs, name), archives / "launcher")):
        launch = plays_case(other, keep=directory, beside=what, **switched)
        told = compare(archives / "one", directory, "program")
        rates = [ours.get("archive_kbps"), launch.get("archive_kbps")]
        assert all(rate and len(rate) == 1 for rate in rates), (name, "the rate each launch encodes at", what, rates)
        pair = held_beside(name, what, told, other is without or rates[0] == rates[1])
        pair["kbps"] = [rates[0][0], rates[1][0]]
        said[what] = pair
    print(json.dumps(said), flush=True)
    shutil.rmtree(archives, ignore_errors=True)


def refused_case(line, words, **switched):
    """A line of the window's that the launcher plays and the application refuses before the game is claimed,
    in `words`: one line, status 78, and the game as it was, to the last byte and time."""
    context, name = line.context, line.name
    play = line.play(**switched)
    if context.answers_of_the_window["refused"] is None:
        run, log, run_id, work = launched(line, play)
        try:
            frames, first_pair, last = played(line, play, run, log)
            database = recorded(line, play, log, work)
            kinds, leaves = published(line, play, run, run_id, work) if play.managed() else ([], [])
            no_timeline(line, text_of(run) + "\n" + "\n".join(entry for _, entry in log), kinds)
            changed = line.case.close(also=leaves)
            nothing_kept(line)
            print(json.dumps(dict(case=name, role=context.role, exit=run.code, played=True, frames=frames,
                                  first_pair_s=first_pair, published=kinds, recorded_in_the_run=bool(database),
                                  changed=[path for path in changed if not path.startswith("hstream-job-")])),
                  flush=True)
        except BaseException:
            print(text_of(run), file=sys.stderr)
            raise
        return
    harness = lifecycle()
    before = harness.saved_state(line.case.root, context.game)
    listed = sorted(path.name for path in line.case.game.iterdir())
    began = time.monotonic()
    # The line is refused before anything of a managed run is read: it is launched without a supervisor and
    # without the manifest the window makes for such a run, with the window's words for it, the run's own
    # directory among them, which nothing has made.
    unmade = line.work_root / context.game / "runs" / ("window-" + uuid.uuid4().hex)
    run = started(line, play, [context.cli, *line.words(play), *window.started_words(play, unmade)])
    lasted = round(time.monotonic() - began, 3)
    try:
        text = text_of(run)
        said = [entry.strip() for _, entry in run.log if "does not yet support" in entry]
        assert run.code == 78, (name, "the status of a refused launch", run.code, text[-2000:])
        assert said == [REFUSED_AT_THE_START % words], (name, "the refusal", said, words)
        assert not any(entry.startswith("HSTREAM_AMD_FRAME ") for _, entry in run.log), (name, "a pair was played")
        assert not line.case.claimed() and not run.left, (name, "claimed, or a process is left", run.left)
        after = harness.saved_state(line.case.root, context.game)
        assert after == before, (name, "the refused launch changed the game", sorted(
            path for path in set(before) | set(after) if before.get(path) != after.get(path)))
        assert sorted(path.name for path in line.case.game.iterdir()) == listed, (name, "the game's directory")
        assert not line.work_root.exists(), (name, "a refused launch made its output directory")
        nothing_kept(line)
        line.case.close()
        print(json.dumps(dict(case=name, role=context.role, exit=run.code, played=False, refused_in_s=lasted,
                              words=words)), flush=True)
    except BaseException:
        print(text_of(run), file=sys.stderr)
        raise


def play_case(context, name):
    assert name in CASES, ("the window's lines", "no such case", name)
    line = Line(context, name)
    method, kept, game = line.method, line.kept, context.game
    if name == BESIDE and context.application and context.launcher:
        beside_case(line, **PLAYS[name])
    elif name in PLAYS:
        plays_case(line, **PLAYS[name])
    elif name == "another_method":
        other = "imu" if method != "imu" else "audio"
        refused_case(line, METHOD % (other, game, method), sync_method=other)
    elif name in ("another_precision", "moved_precision"):
        # The case is of a game whose rink mask keeps the frame it was made from: the box is moved to the
        # other precision than the kept frame's, or to the kept frame's own.
        assert kept in KEPT, (name, "the case needs a game whose rink mask keeps its frame", kept)
        ten = kept == "half4-bits"
        if name == "moved_precision":
            # The kept frame's own precision by the box, where that is ten bits; a game whose mask keeps an
            # eight-bit frame has no such line that plays: eight bits by the line's own word are refused.
            assert ten, (name, "the case needs a game whose rink mask keeps a ten-bit frame", kept)
            plays_case(line, precision="1")
        elif ten:
            refused_case(line, EIGHT_BITS % ("0", game, line.mode), precision="0")
        else:
            refused_case(line, PRECISION % ("1", "ten bits", game, KEPT[kept], kept), precision="1")


def main(arguments, context=None):
    if not arguments and context is None:
        print(__doc__, file=sys.stderr)
        return 2
    cli, others = os.path.abspath(arguments[0]), arguments[1:]
    # The role is the flag, not read from the program: the build file pairs each program with its flag.
    application = "--one" in others
    named = {}
    for word in others:
        for option in ("finalizer", "launcher", "probe"):
            if word.startswith("--%s=" % option):
                named[option] = os.path.abspath(word[len(option) + 3:])
    cases = [word for word in others if not word.startswith("--")] or CASES
    game = os.environ["HSTREAM_AMD_TEST_GAME_ID"]
    start = os.environ["HSTREAM_AMD_TEST_START_SECONDS"]
    failed = []
    with tempfile.TemporaryDirectory(prefix="amd-window-line-") as directory:
        context = rest.Context(cli, application, game, start, directory, **named)
        context.answers_of_the_window = ANSWERS[context.role]
        for name in cases:
            # Each case plays a copy of the game of its own, so one that fails does not keep the next from
            # being played.
            try:
                play_case(context, name)
            except AssertionError:
                traceback.print_exc()
                failed.append(name)
    assert not failed, ("the window's lines", "cases failed", failed)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
