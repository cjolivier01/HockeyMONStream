#!/usr/bin/env python3
"""The preview cases of the AMD lifecycle list, for the AMD launcher and for the one application.

    AmdPreviewCases.py CLI [--one] [CASE...]

CLI is the program under test: the AMD launcher (`hstream-cli` of a ROCm build), asked for the shared graph by
HSTREAM_AMD_PROGRAM_RUNNER as the desktop's case asks it, or, with `--one`, the one application
(`hstream-cli-one`), which plays that graph and is asked nothing. The cases are the lifecycle harness's
(AmdProgramLifecycleTest.py: `preview_protocol`, `preview_realtime`, `preview_rink_map`, `preview_start` and
`preview_window` as its streaming list has them, and `paced_audio`), as functions of a program and its role,
and five more: `key_pause_paced`, the application's pause key under a preview that keeps the source's pace;
`key_pause_at_end`, that key between the end of the sink that discards and the preview's own, in a run that
plays to the recording's end;
`preview_archives`, a preview beside the four archives; `frame_pairs`, a launch that asks the stitcher for
each frame's camera pair against the same launch without the word, by what each leaves in its game; and
`player_drawing`, the harness's launches with a launch's drawing switches, read by the harness's own reading.
The last reads pictures and a recording. It and `pauses_beside_preview`, the archives' pause cases with the
render sink beside their archives, are played on a device alone (DEVICE_CASES); each is named on the command
line. Three cases are a seek's under a preview: `seek_render`, a seek under each of the desktop's channels,
under none and in a window without channels; `seek_paced`, a seek forward and one back under a preview that
keeps the source's pace with its sound; and `desktop_seeks`, the commands of the desktop's seek check on a
Program launch that shows Stitched at normal speed: captures, a jump forward and one back, a pause, and the
jumps kept during it sent as one seek at the resume.

Every preview draws into no window (HSTREAM_AMD_PREVIEW_OFFSCREEN=1), so a case needs no display, and the
recorded sound plays to a device the case defines for the run: ALSA's null device behind a wrapper that offers
linear PCM alone. The window numbers of a launch only name the desktop's channels.

What both programs are held to alike is written once. Where the answer is the launcher's own, the case names
what each program says (ANSWERS): those are the differences between the two, and nothing else is.

It needs HSTREAM_AMD_TEST_GAME_ID and HSTREAM_AMD_TEST_START_SECONDS for a saved, unrotated, calibrated game
under HM_GAME_DIR that has its rink mask and, for `preview_rink_map`, a reviewed rink map; ffprobe and ffmpeg;
and PyYAML. Every case plays a private copy of the game. The model cache is HSTREAM_AMD_TEST_MODEL_CACHE where
that is set, so that a second run compiles nothing. With HSTREAM_AMD_TEST_LOGS, a directory, what each launch
printed is kept there, a file a launch. With HSTREAM_AMD_TEST_KEEP, a directory, what the cases write (their
archives and recordings) is made there and stays.

amd_preview_case_test plays every case against a stand-in program (AmdPreviewStandIn.py): no GPU.
"""

from collections import namedtuple
from decimal import Decimal
from fractions import Fraction
import importlib.util
import json
import os
from pathlib import Path
import re
import sys
import tempfile


def commands():
    """The pause and command cases' file, whose runner and private games these cases share
    (AmdPauseCommandCases.py, beside this file)."""
    if not hasattr(commands, "module"):
        spec = importlib.util.spec_from_file_location(
            "pause_commands", Path(__file__).with_name("AmdPauseCommandCases.py"))
        commands.module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(commands.module)
    return commands.module


def lifecycle():
    """The lifecycle harness, whose helpers the cases share (AmdProgramLifecycleTest.py, beside this file)."""
    return commands().lifecycle()


CASES = ["preview_protocol", "preview_realtime", "preview_rink_map", "preview_start", "preview_window",
         "paced_audio", "key_pause_paced", "key_pause_at_end", "preview_archives", "frame_pairs", "seek_render",
         "seek_paced", "desktop_seeks"]
# Cases that read pictures and a recording, which no stand-in makes: played on a device alone.
DEVICE_CASES = ["player_drawing", "pauses_beside_preview"]

# The desktop's channels of a launch: a window for Program, one for Stitched and one for the first camera. The
# second camera is given none, so its channel has no route.
WINDOWS = "--ui-preview-windows=program:1001,stitched:1002,source0:1003"
SOUND = "--options=pipeline.hmaudio.alsa-dest-device=hstream_null"
SILENT = "--options=pipeline.hmaudio.enable=0"
MAP_DRAWN = ("HSTREAM_RINK_MAP_FRAME channel=%s run=7 status=ready "
             "message=Mini-map drawing with matching playback geometry.\n")

# What each program says where the answer is the launcher's own.
#   first        the request the launch's own selection is announced and answered under. The launcher makes that
#                selection under 1. The application gives its route owner the launch's channel under 1 without
#                a word and, once its graph is asked to play, announces and selects it again under 2. A case's
#                own requests are numbered from there: each is the launcher's and `first - 1` more.
#   armed        the words of that first answer: the launcher's selection is the channel's first, the
#                application's arms a channel that is selected already
#   silent_mute  the mute in a run that plays no sound: the launcher answers with a record of no branch, the
#                application refuses the command
#   windowless   a selection in a launch without the desktop's channels: the launcher answers `unavailable`,
#                the application refuses the command
#   at_launch    whether a command that is in the input when the run is launched is answered before the
#                first pair, and the launch's own channel before its first picture is converted: the launcher
#                serves its commands and makes its selection before it reads a pair; the application reads
#                its input and arms the launch's channel once its graph plays, by when pairs can have come
#   hidden_seek  a seek while the desktop's channels show none: the launcher takes it, as it takes a seek in
#                any run that writes nothing; the application rejects it, in the words it has on either
#                backend for a window that shows nothing
ANSWERS = {
    "launcher": dict(
        first=1, armed="GPU preview branch activated",
        silent_mute="HSTREAM_RENDER_AUDIO muted=%d branches=0\n",
        windowless="HSTREAM_PREVIEW channel=%s status=unavailable generation=%d ", at_launch=True,
        hidden_seek="HSTREAM_SEEK status=ok generation=%d position_ns="),
    "one": dict(
        first=2, armed="GPU preview branch re-armed",
        silent_mute="runtime command failed: no local render-audio branch is active\n",
        windowless="runtime preview activation failed: GPU-native UI previews are not configured\n",
        at_launch=False,
        hidden_seek="HSTREAM_SEEK status=rejected generation=%d reason=local-render-disabled\n"),
}

# How a game and what a run leaves are read, where a stand-in's test gives readers of its own: the stitched
# canvas of the saved calibration; the size the first camera's picture is displayed at; the recorded sound a
# run plays, as its sample rate and its camera's start in frames; what the paced mapping wrote into
# GStreamer's log under a directory; an archive's audio as its container holds it.
Reads = namedtuple("Reads", "canvas camera sound mapping packets")


def answer(channel, status, request):
    return "HSTREAM_PREVIEW channel=%s status=%s generation=%d " % (channel, status, request)


def ready(channel, request):
    return answer(channel, "ready", request) + "message=First GPU frame presented resolution="


def layers(status, generation, players, play, rink, reason=""):
    return "HSTREAM_PREVIEW_OVERLAYS status=%s generation=%d players=%d play=%d rink=%d%s\n" % (
        status, generation, players, play, rink, reason and " reason=" + reason)


class Each:
    """A step's time: when a line has come for each of these beginnings, in whichever order. It keeps each
    line by its beginning."""

    def __init__(self, *begins):
        self.left = list(begins)
        self.lines = {}

    def __call__(self, line):
        found = next((text for text in self.left if line.startswith(text)), None)
        if found is not None:
            self.left.remove(found)
            self.lines[found] = line
        return not self.left


class Script:
    """A launch's steps, and the channels' answers they wait for, in the steps' order."""

    def __init__(self):
        self.steps, self.answers = [], []

    def wait(self, *begins, then=None):
        """A step: a line for each of these beginnings, in whichever order; then `then` is sent."""
        for text in begins:
            if text.startswith("HSTREAM_PREVIEW channel="):
                self.answers.append(told(text))
        self.steps.append((begins[0] if len(begins) == 1 else Each(*begins), then))

    def pairs(self, count, then=None):
        """A step: that many pairs more."""
        self.steps.append((commands().More(count), then))


def told(line):
    """A channel's answer as the cases compare it: the channel, what it answered, and under which request."""
    return tuple(word.split("=", 1)[1] for word in line.split()[1:4])


def answers_of(run):
    return [told(line) for _, line in run.log if line.startswith("HSTREAM_PREVIEW channel=")]


def sizes_of(name, run):
    """The size each channel says its window shows, which is one size a channel."""
    sizes = {}
    for _, line in run.log:
        if line.startswith("HSTREAM_PREVIEW channel=") and " status=ready " in line:
            channel = line.split()[1].split("=", 1)[1]
            size = tuple(int(side) for side in line.rsplit("resolution=", 1)[1].split("x"))
            assert sizes.setdefault(channel, size) == size, (name, "a channel said two sizes", channel, sizes, size)
    return sizes


def draws_of(run):
    """What each channel's draws did, which a run that draws into no window says at its end: how many let a
    picture be drawn, and how many cleared the window instead."""
    draws = {}
    for _, line in run.log:
        if line.startswith("HSTREAM_AMD_PREVIEW_DRAWN "):
            words = dict(word.split("=", 1) for word in line.split()[1:])
            draws[words["channel"]] = (int(words["pictures"]), int(words["cleared"]))
    return draws


def drew_its_pairs(name, run, window):
    """A window that is shown from its launch's first pair to its last drew every pair of the run's last
    record, and at most two pictures more. A preview that stops drawing behind its first picture fails here;
    "more than none" let it pass. The bound is the kept launches': in each of the 83 that these cases accepted,
    on both Radeons and by both programs, the window drew its pairs and one picture more, or two. A run that
    says no last record has no count to hold its draws to."""
    last = [line for _, line in run.log if line.startswith("HSTREAM_AMD_COMPLETE ") and " frames=" in line]
    if last:
        pairs, pictures = int(last[-1].split(" frames=", 1)[1].split()[0]), draws_of(run)[window][0]
        assert pictures >= pairs, (name, "the window drew fewer pictures than the run's pairs", window, pictures, pairs)
        assert pictures <= pairs + 2, (
            name, "the window drew more than two pictures beyond the run's pairs", window, pictures, pairs)


def pair_time(line):
    return int(next(word[8:] for word in line.split() if word.startswith("time-ns=")))


def held(case, run, steps, timelines=1, first=None):
    """What every launch of a preview is held to. Returns its pairs' times, a list for each timeline: a seek
    starts another, whose pairs count from nought again. `first` is the time of the run's first pair where
    the launch names another start than the cases' own."""
    context, name = case.context, case.name
    text = commands().text_of(run)
    tail = text[-3000:]
    # (1) The status, no error of the graph, and a kernel cache MIOpen could keep.
    assert run.code == 0, (name, "the status", run.code, tail)
    assert "ERROR from" not in text and "Internal data stream error" not in text, (name, "an error", tail)
    assert "MIOpen Error" not in text, (name, "MIOpen could not keep its kernels", tail)
    # (2) Every step of the case was taken.
    assert len(run.taken) == steps, (name, "the preview stopped answering at step", len(run.taken), tail)
    # (3) In each timeline the frame records count from nought with no gap, and one last record has the
    # number of them all.
    stretches = []
    for _, line in run.log:
        if not line.startswith("HSTREAM_AMD_FRAME "):
            continue
        record = dict(word.split("=", 1) for word in line.split()[1:])
        if int(record["sequence"]) == 0:
            stretches.append([])
        assert stretches and int(record["sequence"]) == len(stretches[-1]), (
            name, "the pairs do not count from nought", line.strip(), tail)
        stretches[-1].append(int(record["time-ns"]))
    assert len(stretches) == timelines, (name, "the run's timelines", len(stretches), timelines, tail)
    pairs = sum(len(times) for times in stretches)
    complete = [line.strip() for _, line in run.log if line.startswith("HSTREAM_AMD_COMPLETE ")]
    assert len(complete) == 1 and re.fullmatch(
        r"HSTREAM_AMD_COMPLETE frames=%d track-observations=\d+" % pairs, complete[0]), (
            name, "the last record", complete, pairs, tail)
    # (4) The first pair lies at or after the start and less than one period after it, and in a timeline each
    # pair one period after the one before it: both programs play the same pairs.
    if first is None:
        assert 0 <= stretches[0][0] - Fraction(context.start) * 10**9 < context.period, (
            name, "the first pair", stretches[0][0], context.start)
    else:
        assert stretches[0][0] == first, (name, "the first pair", stretches[0][0], first)
    for times in stretches:
        for index, moment in enumerate(times):
            assert abs(moment - (times[0] + index * context.period)) <= 1000, (
                name, "a pair is not one period after the one before it", index, moment, times[0])
    # (5) The game is not claimed any more, and no process of the launch is left.
    assert not (case.root / context.game / "_hockeymon" / "game-operation.yaml").exists(), (name, "claimed")
    assert not run.left, (name, "a process is left", run.left)
    return stretches


def ahead_of_source(run, since=0):
    """How far a run played ahead of its source, in seconds. Within each stretch of pairs whose times go up,
    which a seek ends: the video since the stretch's first pair less the time that passed since that pair was
    reported, at its most. `since`: the line of the run's log to read from."""
    first, last, ahead = None, None, None
    for moment, line in run.log[since:]:
        if not line.startswith("HSTREAM_AMD_FRAME "):
            continue
        at = pair_time(line)
        if first is None or at < last:
            first = (moment, at)
        last = at
        ahead = max(ahead or 0.0, (at - first[1]) / 1e9 - (moment - first[0]))
    return ahead


def preview_words():
    """What the cases name of the desktop's preview limits and of Program's size, so that each channel's size
    is known before a run says anything, on a card of any size (the harness's PREVIEW_* constants)."""
    harness = lifecycle()
    return ["--options=desktop_preview.max_gpu_bytes=%d,desktop_preview.low_memory_max_gpu_bytes=%d" % (
                harness.PREVIEW_BUDGET, harness.PREVIEW_BUDGET),
            "--options=desktop_preview.max_width=%d,desktop_preview.max_height=%d" % (
                harness.PREVIEW_SIDE, harness.PREVIEW_SIDE),
            "--options=runtime.amd.output_pool_frames=%d" % harness.PREVIEW_POOL,
            "--options=runtime.amd.output.width=%d,runtime.amd.output.height=%d" % harness.PREVIEW_PROGRAM]


def preview_environment(case, more=None):
    """What a launch with a preview is given beside the case's own environment: no window to draw into, and
    the device that plays nothing."""
    devices = case.context.directory / (case.name + "-" + case.context.role + "-asound.conf")
    devices.write_text("</usr/share/alsa/alsa.conf>\n"
                       "pcm.hstream_null { type linear slave { pcm null format S16_LE } }\n")
    env = {"HSTREAM_AMD_PREVIEW_OFFSCREEN": "1", "ALSA_CONFIG_PATH": str(devices)}
    env.update(more or {})
    return env


def printed_on_failure(run):
    print(commands().text_of(run), file=sys.stderr)


def protocol_case(context, name):
    """The preview answers the desktop's protocol while it draws.

    The run is launched as the desktop launches it. Each step waits for its answer, or for its answers in
    whichever order they come, and then sends the next command. After the run the channels' answers are
    compared with the steps' own, one for one and in their order: an answer too many, or one under another
    request, fails the case. Each channel says the size of the picture it shows, as the desktop's budget for
    one preview shows it, and the run says at its end what each channel's draws did.

    `preview_protocol` plays the recorded sound: the selections of Program, Stitched and the first camera, a
    camera without a window, the layers with the Rink layer's mask, an older selection of layers, a pause, a
    seek, the shown channel asked for again, the same request once more, the mute, and no channel.

    `preview_realtime` paces the pictures to the source clock, as the desktop's normal-speed playback asks.
    Its first launch plays the recorded sound to the device that keeps no time and is paused, stopped and
    resumed, and paused and resumed again: it acknowledges each and ends when it is asked to. Its second
    plays no sound, starts on Stitched with the three layers, so that Program keeps the pace without being
    shown, and takes the other case's steps from Program's first picture on; over its pairs it never plays
    more video than the time that passed.

    A stand-in's launch of `preview_protocol` is read in step (AmdPauseCommandCases.py, play): its run stands
    behind each answer until the next command is in, so it does not reach its limit before the steps' last.
    """
    base, harness, said, reads = commands(), lifecycle(), context.preview, context.reads
    case = base.Case(context, name)
    paced = name == "preview_realtime"
    first = said["first"]

    def request(launcher):
        return launcher + first - 1

    def select(channel, launcher):
        return "@set-preview-active %s %d" % (channel, request(launcher))

    def muted(value):
        if not paced:
            return "HSTREAM_RENDER_AUDIO muted=%d branches=1\n" % value
        return said["silent_mute"] % value if "%d" in said["silent_mute"] else said["silent_mute"]

    mask = "HSTREAM_PREVIEW_OVERLAY channel=%s rink-mask=" + str(
        case.root / context.game / "_hockeymon" / "rink_mask_0.png") + " status=loaded\n"
    words = ["-t=20", WINDOWS, *preview_words()]
    run = None
    try:
        if paced:
            # The paced playback with its sound, to the device that keeps no time, through two pauses. On a
            # device without a clock every picture has left the preview's renderer when the pause comes.
            def stand(process, found):
                base.stand_still(1)(process, found)
                return "@process-resume 9"
            pauses = [(12, "@process-pause 9"), (base.prepared(9), stand), (base.resumed(9), None),
                      (base.More(10), "@process-pause 10"), (base.prepared(10), "@process-resume 10\nq")]
            run = case.launch(case.line("RENDER", *words, "--ui-preview-active=program", "--render-realtime", SOUND),
                              pauses, env=preview_environment(case))
            stretches = held(case, run, len(pauses))
            assert len(stretches[0]) >= 22, (name, "the paced run with sound did not go on", len(stretches[0]))
            assert "refused resume" not in base.text_of(run), (name, "the sound's device refused the resume")
        script = Script()
        if paced:
            # The run starts on Stitched with its three layers, as the desktop starts one.
            script.wait("HSTREAM_PREVIEW_RUNTIME status=ready channel=stitched generation=%d\n" % first)
            script.wait(answer("stitched", "activated", first) + "message=" + said["armed"] + "\n")
            script.wait(ready("stitched", first), then=select("program", 2))
            script.wait(answer("stitched", "deactivated", request(2)))
            script.wait(answer("program", "activated", request(2)))
            script.wait(ready("program", request(2)), then="@set-preview-overlays 2 1 0 0")
        else:
            # The protocol is announced, the first selection is taken, and its first picture is drawn.
            script.wait("HSTREAM_PREVIEW_RUNTIME status=ready channel=program generation=%d\n" % first)
            script.wait(answer("program", "activated", first) + "message=" + said["armed"] + "\n")
            script.wait(ready("program", first), then="@set-preview-overlays 2 1 0 0")
        script.wait(layers("applied", 2, 1, 0, 0), then=select("stitched", 3))
        # Stitched shows the panorama, with the boxes, and Program says that it is switched off. The Play
        # layer is drawn with them, and then the Rink layer, whose mask the run reads when the layer is first
        # asked for. Stitched is the channel shown, and says that it has the mask once it has tinted a
        # picture, and the run that the layers are applied, in whichever order. Where the layers are on from
        # the start, Stitched has said so by its first pictures. An older selection of layers is refused.
        script.wait(answer("program", "deactivated", request(3)))
        script.wait(answer("stitched", "activated", request(3)))
        script.wait(ready("stitched", request(3)), then="@set-preview-overlays 4 1 1 0")
        script.wait(layers("applied", 4, 1, 1, 0), then="@set-preview-overlays 5 1 1 1")
        if paced:
            script.wait(layers("applied", 5, 1, 1, 1), then="@set-preview-overlays 4 0 0 0")
        else:
            script.wait(layers("applied", 5, 1, 1, 1), mask % "stitched", then="@set-preview-overlays 4 0 0 0")
        script.wait(layers("failed", 4, 0, 0, 0, "stale-generation"), then=select("source0", 5))
        # The first camera's channel shows that camera's picture. The second camera has no window, so its
        # channel has no route: it is unavailable, and the channel that was shown says that it is switched
        # off. Asked for again, that channel is shown again.
        script.wait(answer("stitched", "deactivated", request(5)))
        script.wait(answer("source0", "activated", request(5)))
        script.wait(ready("source0", request(5)), then=select("source1", 6))
        script.wait(answer("source0", "deactivated", request(6)))
        script.wait(answer("source1", "unavailable", request(6)), then=select("source0", 7))
        script.wait(answer("source0", "activated", request(7)))
        script.wait(ready("source0", request(7)), then=select("stitched", 8))
        script.wait(answer("source0", "deactivated", request(8)))
        script.wait(answer("stitched", "activated", request(8)))
        script.wait(ready("stitched", request(8)), then="@process-pause 9")
        script.wait(base.prepared(9), then="@process-resume 9")
        # A seek starts the previews' timelines again, and the selection is ready again once it has drawn,
        # under the request that selected it. The two come in whichever order: the launcher answers a seek
        # before the new place's first pair, and the application once it has seen that pair's picture, which
        # its window draws about then (AmdSeekCases.py holds each program to its own).
        script.wait(base.resumed(9), then="@seek 0 10")
        script.wait("HSTREAM_SEEK status=ok generation=10 position_ns=", ready("stitched", request(8)),
                    then=select("stitched", 11))
        # The shown channel asked for again is armed again, and is ready again under the new request. The
        # same request once more is stale.
        script.wait(answer("stitched", "activated", request(11)))
        script.wait(ready("stitched", request(11)), then=select("program", 12))
        script.wait(answer("stitched", "deactivated", request(12)))
        script.wait(answer("program", "activated", request(12)))
        script.wait(ready("program", request(12)), then=select("program", 12))
        script.wait(answer("program", "stale", request(12)), then="@set-preview-overlays 13 0 0 0")
        # The preview is the one branch that plays the recorded sound, where the run has any. With no channel
        # shown, the one that was shown says that it is switched off, and then the request is answered.
        script.wait(layers("applied", 13, 0, 0, 0), then="@set-render-audio-muted 1")
        script.wait(muted(1), then="@set-render-audio-muted 0")
        script.wait(muted(0), then=select("none", 14))
        script.wait(answer("program", "deactivated", request(14)))
        script.wait(answer("none", "deactivated", request(14)), then="q")
        if paced:
            run = case.launch(
                case.line("RENDER", *words, "--ui-preview-active=stitched", "--render-realtime", SILENT),
                script.steps, env=preview_environment(case, {"HSTREAM_UI_PREVIEW_OVERLAYS": "players,play,rink"}))
        else:
            run = case.launch(case.line("RENDER", *words, "--ui-preview-active=program", SOUND), script.steps,
                              env=preview_environment(case), in_step=True)
        stretches = held(case, run, len(script.steps), timelines=2)
        # Every answer about a channel, in the order the run gave them, is one the steps waited for, and no
        # other: the channel, what it answered, and the request it answered under.
        answered = answers_of(run)
        assert answered == script.answers, (
            name, "the channels' answers are not the steps' own", answered, script.answers)
        ahead = None
        if paced:
            # A paced run plays no faster than the source, but for the pictures an output holds ready: half
            # a second covers those. A host that works slower than the source cannot tell a paced run from
            # one that is not.
            ahead = ahead_of_source(run)
            assert ahead is not None and ahead < 0.5, (name, "the run played ahead of the source by", ahead)
        # Each channel says the size of the picture it shows: Program's picture, the stitcher's panorama or
        # the first camera's picture, each as the desktop's preview budget shows it.
        sizes, draws = sizes_of(name, run), draws_of(run)
        panorama, camera = reads.canvas(), reads.camera()
        assert sizes == {"program": harness.native_preview_size(harness.PREVIEW_PROGRAM),
                         "stitched": harness.native_preview_size(panorama),
                         "source0": harness.native_preview_size(camera)}, (name, "the sizes", sizes, panorama, camera)
        assert set(draws) == {"program", "stitched", "source0"}, (name, "the draws", draws)
        assert all(draws[channel][0] > 0 for channel in draws), (name, "a channel that was shown drew nothing", draws)
        # Each of the two previews that tint the ice said once that it has the Rink layer's mask.
        text = base.text_of(run)
        for channel in ("program", "stitched"):
            count = sum(line == mask % channel for _, line in run.log)
            assert count == 1, (name, channel, "the preview did not say once that it has the Rink layer's mask",
                                count, text[-2000:])
        changed = case.close()
        print(json.dumps(dict(case=name, role=context.role, exit=run.code, pairs=sum(map(len, stretches)),
                              steps=len(script.steps), sizes=sizes, draws=draws,
                              ahead=None if ahead is None else round(ahead, 3), changed=changed)), flush=True)
    except BaseException:
        if run is not None:
            printed_on_failure(run)
        raise


def rink_map_case(context, name):
    """The desktop's Rink checkbox, for a game with a reviewed rink map.

    The run says that the map is ready for the run the desktop named. Each of Program and Stitched says once
    whether its map is drawn, for the first picture it converts, and again only if that changes: each says
    once that it is, before it answers that its window has drawn a picture. Another launch plays one pair
    with Stitched shown from the start: Program and Stitched each convert that one picture, and each says
    that its map is drawn on it.
    """
    base, harness, said, reads = commands(), lifecycle(), context.preview, context.reads
    case = base.Case(context, name)
    first = said["first"]
    saved = case.root / context.game / "_hockeymon" / "rink-map.yaml"
    assert saved.exists(), "The preview's rink map needs a game with a reviewed rink map: " + str(saved)
    env = preview_environment(case, {
        "HSTREAM_UI_PREVIEW_RINK_MAP": "1", "HSTREAM_UI_PREVIEW_RINK_MAP_RUN": "7",
        "HSTREAM_UI_PREVIEW_RINK_MAP_SIZE": "compact", "HSTREAM_UI_PREVIEW_RINK_MAP_POSITION": "upper-right"})
    words = [WINDOWS, *preview_words(), SOUND]
    run = None
    try:
        # One pair, with Stitched shown from the start. Program converts every picture and Stitched the ones
        # it shows, so each converts this one, and its record is that picture's.
        run = case.launch(case.line("RENDER", "-t=0.001", *words, "--ui-preview-active=stitched"), env=env)
        stretches = held(case, run, 0)
        maps = sorted(line for _, line in run.log if line.startswith("HSTREAM_RINK_MAP_FRAME "))
        assert sum(map(len, stretches)) == 1, (name, "the one-pair run", stretches)
        assert maps == [MAP_DRAWN % "program", MAP_DRAWN % "stitched"], (name, "the first picture's map", maps)
        # The map is prepared before the run starts. Each of the two channels says that its map is drawn
        # before it answers that its window has drawn a picture: the picture is converted, with its map,
        # before it is drawn.
        script = Script()
        script.wait("HSTREAM_RINK_MAP status=ready teams=unknown run=7\n")
        if said["at_launch"]:
            # The launcher selects the launch's channel before it reads a pair.
            script.wait(answer("program", "activated", first))
            script.wait(MAP_DRAWN % "program")
        else:
            # The application converts its first picture as its graph starts to play, which is when it arms
            # the launch's channel too: the two come in either order.
            script.wait(answer("program", "activated", first), MAP_DRAWN % "program")
        script.wait(ready("program", first), then="@set-preview-active stitched %d" % (first + 1))
        script.wait(answer("program", "deactivated", first + 1))
        script.wait(answer("stitched", "activated", first + 1))
        script.wait(MAP_DRAWN % "stitched")
        script.wait(ready("stitched", first + 1), then="q")
        run = case.launch(case.line("RENDER", "-t=20", *words, "--ui-preview-active=program"), script.steps, env=env)
        stretches = held(case, run, len(script.steps))
        # A host that cannot prepare the map, for want of Hugin's tools, says so at once.
        text = base.text_of(run)
        assert "HSTREAM_RINK_MAP status=unavailable" not in text, (name, "the map could not be prepared")
        answered = answers_of(run)
        assert answered == script.answers, (
            name, "the channels' answers are not the steps' own", answered, script.answers)
        # Each channel said once whether its map is drawn, and that it is.
        maps = [line for _, line in run.log if line.startswith("HSTREAM_RINK_MAP_FRAME ")]
        assert maps == [MAP_DRAWN % "program", MAP_DRAWN % "stitched"], (name, "the maps drawn", maps)
        sizes, draws = sizes_of(name, run), draws_of(run)
        panorama = reads.canvas()
        assert sizes == {"program": harness.native_preview_size(harness.PREVIEW_PROGRAM),
                         "stitched": harness.native_preview_size(panorama)}, (name, "the sizes", sizes, panorama)
        assert set(draws) == {"program", "stitched", "source0"}, (name, "the draws", draws)
        assert draws["program"][0] > 0 and draws["stitched"][0] > 0, (name, "the draws", draws)
        changed = case.close()
        print(json.dumps(dict(case=name, role=context.role, exit=run.code, pairs=sum(map(len, stretches)),
                              steps=len(script.steps), sizes=sizes, draws=draws, changed=changed)), flush=True)
    except BaseException:
        if run is not None:
            printed_on_failure(run)
        raise


def start_case(context, name):
    """A run the desktop starts with no channel shown.

    Program keeps the run's pace and draws no picture. Stitched draws once it is selected, and the camera's
    channel, never selected, converts and draws nothing.
    """
    base, harness, said, reads = commands(), lifecycle(), context.preview, context.reads
    case = base.Case(context, name)
    first = said["first"]
    script = Script()
    script.wait("HSTREAM_PREVIEW_RUNTIME status=ready channel=none generation=%d\n" % first)
    script.wait(answer("none", "deactivated", first))
    # After ten pairs Stitched is asked for, and the run is stopped once Stitched has drawn.
    script.pairs(10, then="@set-preview-active stitched %d" % (first + 1))
    script.wait(answer("stitched", "activated", first + 1))
    script.wait(ready("stitched", first + 1), then="q")
    run = case.launch(case.line("RENDER", "-t=20", WINDOWS, *preview_words(), SOUND, "--ui-preview-active=none"),
                      script.steps, env=preview_environment(case))
    try:
        stretches = held(case, run, len(script.steps))
        answered = answers_of(run)
        assert answered == script.answers, (
            name, "the channels' answers are not the steps' own", answered, script.answers)
        sizes, draws = sizes_of(name, run), draws_of(run)
        panorama = reads.canvas()
        assert sizes == {"stitched": harness.native_preview_size(panorama)}, (name, "the sizes", sizes, panorama)
        assert set(draws) == {"program", "stitched", "source0"}, (name, "the draws", draws)
        # Program was never shown: it took every picture and its window drew none. Stitched drew once it was
        # selected. The camera's channel, never selected, gave its window nothing.
        assert draws["program"][0] == 0 and draws["program"][1] > 0, (
            name, "Program, never shown, drew a picture or took none", draws)
        assert draws["stitched"][0] > 0, (name, "Stitched, selected, drew nothing", draws)
        assert draws["source0"] == (0, 0), (name, "the camera's channel, never selected, gave its window something",
                                            draws)
        changed = case.close()
        print(json.dumps(dict(case=name, role=context.role, exit=run.code, pairs=sum(map(len, stretches)),
                              steps=len(script.steps), sizes=sizes, draws=draws, changed=changed)), flush=True)
    except BaseException:
        printed_on_failure(run)
        raise


def window_case(context, name):
    """A window launched without the desktop's channels: it has none to select.

    A request for Program and one for no channel are in the run's input when it is launched; the run is
    stopped ten pairs after both are answered. None comes last, so that the draws of the run follow it: a
    refusal that hid the window would clear those draws instead of drawing them. The window draws pictures and
    is never cleared, whichever program plays. The launcher answers both requests `unavailable`, before its
    first pair; the application refuses both commands, once its graph plays.
    """
    base, said = commands(), context.preview
    case = base.Case(context, name)
    script = Script()
    refused = said["windowless"]
    if "%s" in refused:
        script.wait(refused % ("program", 2))
        script.wait(refused % ("none", 3))
    else:
        script.wait(refused, refused)
    script.pairs(10, then="q")
    run = case.launch(case.line("RENDER", "-t=20", *preview_words(), SOUND), script.steps,
                      first="@set-preview-active program 2\n@set-preview-active none 3\n",
                      env=preview_environment(case))
    try:
        stretches = held(case, run, len(script.steps))
        answered = answers_of(run)
        assert answered == script.answers, (
            name, "the channels' answers are not the steps' own", answered, script.answers)
        if said["at_launch"]:
            # Both requests were answered before the first pair, the refusal of none last.
            assert run.taken[1][2] == 0, (name, "a request was answered after the first pair", run.taken[1][2])
        sizes, draws = sizes_of(name, run), draws_of(run)
        assert not sizes and set(draws) == {"program"}, (name, "the window's records", sizes, draws)
        assert draws["program"][0] > 0 and draws["program"][1] == 0, (
            name, "the window drew nothing or was cleared", draws)
        drew_its_pairs(name, run, "program")
        changed = case.close()
        print(json.dumps(dict(case=name, role=context.role, exit=run.code, pairs=sum(map(len, stretches)),
                              steps=len(script.steps), draws=draws, changed=changed)), flush=True)
    except BaseException:
        printed_on_failure(run)
        raise


def key_pause_paced_case(context, name):
    """The key `p` under a preview that keeps the source's pace and plays the recorded sound.

    The application takes its pipeline to PAUSED at `p` and plays again at `r`, and its preview's output
    follows the pipeline: no pair is reported while the pipeline waits, the run goes on at `r`, and from
    there it plays no faster than its source. An output that was not paused with its pipeline lets its clock
    and its sound's device run on with nothing to show; it then finds every picture late and shows each as
    it comes, so the run plays the time it waited again in a moment. The launcher has no such keys: it says
    so and plays on, at the source's pace throughout.
    """
    base = commands()
    case, pace = base.Case(context, name), context.pace
    key = context.answers["key"]
    if key is None:
        steps = [(60, "p"), (base.After(pace.settle), None), (base.After(pace.key_quiet), "r"),
                 (base.More(150), "q")]
    else:
        steps = [(60, "p"), (key, None), (base.More(150), "q")]
    run = case.launch(case.line("RENDER", "-t=20", WINDOWS, *preview_words(), "--ui-preview-active=program",
                                "--render-realtime", SOUND), steps, env=preview_environment(case))
    try:
        stretches = held(case, run, len(steps))
        text = base.text_of(run)
        waited = None
        if key is None:
            case.quiet(run, 1, 2)
            assert base.REFUSED_COMMAND not in text, (name, "the key was refused")
            waited = round(run.taken[2][0] - run.taken[0][0], 3)
        assert "refused resume" not in text, (name, "the sound's device refused the resume")
        # From the key that lets the run go on, or from the launcher's refusal, the run plays no faster than
        # its source, but for the pictures an output holds ready.
        ahead = ahead_of_source(run, run.taken[-2][1])
        assert ahead is not None and ahead < 0.5, (name, "the run played ahead of the source by", ahead)
        assert len(stretches[0]) >= 210, (name, "the run did not go on", len(stretches[0]))
        draws = draws_of(run)
        assert set(draws) == {"program", "stitched", "source0"} and draws["program"][0] > 0, (name, "the draws", draws)
        changed = case.close()
        print(json.dumps(dict(case=name, role=context.role, exit=run.code, pairs=sum(map(len, stretches)),
                              waited=waited, ahead=round(ahead, 3), draws=draws, changed=changed)), flush=True)
    except BaseException:
        printed_on_failure(run)
        raise


def key_pause_at_end_case(context, name):
    """The keys `p` and `r` between two branches' ends under a preview: the render sink with the sink that
    discards beside it.

    The pause cases' case of this name, for a launch without an archive (AmdPauseCommandCases.py, whose
    readings of the bin's lines this one shares): a first launch asks the recording's end, and the launch
    starts `tail` seconds before it with no bound, since only a run that plays to the recording's own end
    reads its keys until its pipeline's end has come. The sink that discards ends when the stream's end
    reaches it, and the preview's channel only when its output has drawn to its end, which is later; a key
    is taken up to 40 ms after it is sent, between the two ends or behind both.

    The application is given the key `p` when its sinks' bin is first given a branch's end, which GStreamer's
    own log of the bin says, and `r` after `key_quiet`: the bin forgets the end it was given and is given it
    again when the pipeline plays, and the run ends by the stream's end with every pair to the recording's
    end, its last record, and a window that drew and was never cleared. A launch whose keys came too late
    for its bin to forget an end between two is played again, `tries` times in all, and one of them has to
    have them there. The launcher has no such keys: it is given them at its last pair, says of each one it
    still reads that it has no such command, and ends as it does without them.

    A stand-in's launch is read in step (AmdPauseCommandCases.py, play): its two ends stand apart until the
    key that the first of them is answered with is in.
    """
    base = commands()
    case, pace = base.Case(context, name), context.pace
    application = context.answers["key"] is None
    runs = []
    try:
        end = case.recording_end()
        start = str(end - Decimal(str(pace.tail)))
        given, tries = [], pace.tries if application else 1
        for attempt in range(1, tries + 1):
            if application:
                steps = [(lambda line: (base.bin_says(line) or ("",))[0] == "end", "p"),
                         (base.After(pace.key_quiet), "r"), (base.After(pace.end_wait), "q")]
            else:
                steps = [(base.last_pair(end, context.period), "p"), (base.After(pace.key_quiet), "r")]
            run = case.launch(case.line("RENDER,FAKE", *preview_words(), SOUND, start=start), steps,
                              env=preview_environment(case, base.BIN_LOG if application else None), in_step=True)
            runs.append(run)
            text = base.text_of(run)
            assert not application or len(run.taken) < 3, (
                name, "the run did not end by the stream's end: it was told to end", text[-3000:])
            frames = case.held(run, None, None, start=start)
            fit = (Fraction(end) * 10**9 - frames[0][1]) / context.period
            assert abs(fit - len(frames)) <= Fraction(1, 1000), (
                name, "the pairs to the recording's end", len(frames), float(fit))
            refused = text.count(base.REFUSED_COMMAND)
            assert refused <= (0 if application else len(run.taken)), (name, "the key was refused", refused)
            draws = draws_of(run)
            assert set(draws) == {"program"} and draws["program"][0] > 0 and draws["program"][1] == 0, (
                name, "the window drew nothing or was cleared", draws)
            drew_its_pairs(name, run, "program")
            given = base.forgotten_between(run)
            if given or not application:
                break
        assert given or not application, (
            name, "the keys did not fall between two ends in any of %d launches" % tries)
        changed = case.close()
        print(json.dumps(dict(case=name, role=context.role, end=str(end), frames=len(frames), launches=attempt,
                              keys=len(run.taken), refused=refused, forgotten=given, draws=draws,
                              changed=changed)), flush=True)
    except BaseException:
        for run in runs[-2:]:
            printed_on_failure(run)
        raise


def preview_archives_case(context, name):
    """A preview beside the four archives: the Program archive, the 4K copy, the mobile copy and the stitched
    archive, each an output of its own beside Program's preview and the desktop's channels.

    The run is paused as its desktop pauses it, stands still for a second and goes on, and is stopped ten
    pairs later. Held: the pause is acknowledged and no pair is reported while the run stands; every archive
    is whole and holds as many pictures as pairs were reported, so the stream's end waited for every output,
    the preview among them; the preview drew pictures, and the run ended with status 0 and its last record.
    """
    base, said = commands(), context.preview
    case, pace = base.Case(context, name), context.pace
    first = said["first"]
    paths = [context.directory / ("%s-%s-%s.mp4" % (name, context.role, kind))
             for kind in ("program", "4k", "mobile", "stitched")]
    words = ["--options=video_out.output_video_path=" + str(paths[0]),
             "--options=pipeline.sink6.output-file=" + str(paths[1]),
             "--options=pipeline.sink7.output-file=" + str(paths[2]),
             "--options=pipeline.sink5.output-file=" + str(paths[3]),
             "--options=pipeline.sink5.interpolation-method=default"]
    steps = [(ready("program", first), None), (base.More(20), "@process-pause 9"),
             (base.prepared(9), base.stand_still(1)), (base.After(pace.quiet), "@process-resume 9"),
             (base.resumed(9), None), (base.More(10), "q")]
    run = case.launch(case.line(
        "RENDER,ENCODE_FILE,ENCODE_PROGRAM_4K_FILE,ENCODE_PROGRAM_MOBILE_FILE,ENCODE_STITCHED_FILE", "-t=20", WINDOWS,
        *preview_words(), "--ui-preview-active=program", SOUND, *words), steps, env=preview_environment(case))
    try:
        stretches = held(case, run, len(steps))
        pairs = len(stretches[0])
        told = base.acknowledgments(run)
        assert told == [base.prepared(9), base.resumed(9)], (name, "the acknowledgments", told)
        case.quiet(run, 2, 3)
        assert pairs >= run.taken[4][2] + 10, (name, "the run did not go on", pairs, run.taken[4][2])
        for path in paths:
            context.archive(path, pairs)
        draws = draws_of(run)
        assert set(draws) == {"program", "stitched", "source0"} and draws["program"][0] > 0, (name, "the draws", draws)
        changed = case.close()
        after = round(run.taken[2][0] - run.taken[1][0], 3)
        assert after < pace.acknowledge, (name, "the pause was acknowledged late", after)
        print(json.dumps(dict(case=name, role=context.role, exit=run.code, pairs=pairs, acknowledged_after=after,
                              draws=draws, changed=changed)), flush=True)
    except BaseException:
        printed_on_failure(run)
        raise


# The pause cases of a run into archives (AmdPauseCommandCases.py), by their names there.
PAUSES = ["pause_quit", "pause_desktop_quit", "pause_sigint", "pause_long", "pause_four", "pause_twice",
          "pause_before_first", "pause_at_end"]


def pauses_beside_preview_case(context, name):
    """The archives' pause cases, each line with the render sink beside its archives.

    No sink of a sinks' bin waits for a picture at a change of state, with a render sink or without; beside a
    preview that keeps the source's pace that lets a pause arrive. The eight pause cases of a run into archives
    are each played by their own function, as they are written, with a preview into no window beside the
    archives, which plays the recorded sound to the device that plays nothing. What each holds, it holds here:
    the acknowledgments, no pair while the run is paused, a run that goes on, no output opened while the run
    is paused, the status, and every archive whole with as many pictures as pairs were reported.
    """
    base = commands()

    class Beside(base.Case):
        def line(self, sinks, *more, start=True):
            return super().line("RENDER," + sinks, *more, SOUND, start=start)

        def environment(self, more=None):
            return super().environment(preview_environment(self, more))

    plain = base.Case
    base.Case = Beside
    try:
        for pause in PAUSES:
            base.pause_case(context, pause)
    finally:
        base.Case = plain
    print(json.dumps(dict(case=name, role=context.role, exit=0, played=PAUSES)), flush=True)


# The stitcher's word for each frame's two camera frames, as a line names it.
FRAME_PAIRS = "--options=pipeline.hmstitcher.private-properties.emit-frame-pair-meta=1"
# The two files of a game's saved state that hold what is the copy's own, and differ between two copies a
# launch played alike: the generation's identity binds the copy's files by their inodes and times, and the
# inventory names the process that wrote it last.
COPYS_OWN = {"stitching_generation_id", "manifest.json"}


def frame_pairs_case(context, name):
    """A launch that asks the stitcher for each frame's two camera frames leaves its game as the same launch
    without the word leaves it.

    The stitcher says a frame's camera pair where its private property `emit-frame-pair-meta` asks, and a
    preview's capture names the pair in its receipt. The launcher asks its stitcher itself. A launch of the
    one application names the property on its line, as an NVIDIA launch does, which makes the stitcher's
    private properties a map of the command line's own rank; and the application's configurator decides what
    it writes into a game by a setting's rank as well as by its value.

    So the same quarter second is played into a preview twice, each time on a private copy of the game of
    its own: as it is, and, by the one application, with the property named. The two copies are then
    compared path by path: each path of the saved state is in both and holds the same bytes in both, but for
    the two files that hold a copy's own numbers (COPYS_OWN). The launcher plays the same line twice, which
    shows what two copies differ in when nothing was named.
    """
    base, harness = commands(), lifecycle()
    bounded = Fraction("0.251")

    def played(kind, *more):
        case = base.Case(context, "%s-%s" % (name, kind))
        run = case.launch(case.line("RENDER", "-t=0.251", *preview_words(), SOUND, *more), env=preview_environment(case))
        try:
            frames = case.held(run, bounded, 0)
        except BaseException:
            printed_on_failure(run)
            raise
        # What the copy holds now: a file's size and bytes, and any other path's kind.
        left = {path: (entry[0], entry[1], entry[3]) if entry[0] == "file" else entry
                for path, entry in harness.saved_state(case.root, context.game).items()}
        return case, len(frames), left

    plain, frames, without = played("plain")
    named, with_frames, with_it = played("pairs", *([FRAME_PAIRS] if context.application else []))
    assert frames == with_frames > 0, (name, "the two runs' pairs", frames, with_frames)
    differ = sorted(path for path in set(without) | set(with_it) if without.get(path) != with_it.get(path))
    assert set(differ) <= COPYS_OWN, (
        name, "the two launches left other games", [(path, without.get(path), with_it.get(path)) for path in differ
                                                    if path not in COPYS_OWN][:4])
    changed = plain.close()
    also = named.close()
    assert also == changed, (name, "the two launches changed other paths", changed, also)
    print(json.dumps(dict(case=name, role=context.role, exit=0, frames=frames, differ=differ, changed=changed)),
          flush=True)


# The bitrate of the drawing case's archives, bits a second: about four times what either program gives a
# Program picture of 3840 by 2160 at sixty pictures a second from the cameras' own rate.
DRAWING_BITRATE = 110000000


def player_drawing_case(context, name):
    """A launch's drawing switches, by the lifecycle harness's `player_drawing` launches and its reading.

    Four archives of the same quarter second, each on the case's private copy of the game: a plain one, one
    launched with the players' switch, which records its telemetry, one with the debug switch and one with
    the moving boxes' switch. The harness's reading places every tracked player of the recording in the
    Program picture, by the Program camera of the player's frame, and holds: each player the picture shows
    has its box drawn as an outline, nothing is drawn away from the boxes, and the strokes are coloured where
    the picture under them is near grey.

    The debug switch gives the cropper the players' boxes and turns on the play tracker's own drawing and
    the cropper's play tracking; the moving boxes' switch turns on the last two alone. The play tracker's
    drawing goes with each frame as marks a preview's Play layer shows, and no archive has it: the debug
    archive is the players' one, which the harness's reading holds, and the moving boxes' archive is the
    plain one. Both hold for either program.
    """
    base, harness = commands(), lifecycle()
    case = base.Case(context, name)
    bounded = Fraction("0.251")
    recordings = context.directory / ("%s-%s-recordings" % (name, context.role))
    recorded = "lifecycle-drawing"
    settings = "--options=pipeline.ds-playtracker.private-properties."

    def archive(kind, *extra):
        path = context.directory / ("%s-%s-%s.mp4" % (name, context.role, kind))
        run = case.launch(case.line(
            "ENCODE_FILE", "-t=0.251", "--options=video_out.output_video_path=" + str(path),
            # One bitrate for every archive of the case, and a high one. An archive nobody names a rate for
            # has its program's own, the two programs' differ by a part in three hundred, and at that rate
            # the encoder carries a stroke a pixel further across the edge of a square in one program's
            # archive than in the other's: the reading counts squares, and one beside a box's own stroke
            # was then over its level in one program alone.
            "--options=video_out.bit_rate=%d" % DRAWING_BITRATE,
            # The three canonical switches are named by every launch, so none depends on what the game
            # saved; a launch's own switch stands after them and is the one read. The reading takes the
            # Program picture as the camera's rectangle cut from the panorama and not turned, so the crop
            # and the fixed-edge angle are named too.
            *base.DRAWINGS_OFF, "--options=apply_camera.crop_output_image=true",
            "--options=rink.camera.fixed_edge_rotation_angle=0", *extra))
        try:
            frames = case.held(run, bounded, 0)
            context.archive(path, len(frames))
        except BaseException:
            printed_on_failure(run)
            raise
        return path, len(frames)

    plain, frames = archive("plain")
    boxed, with_boxes = archive("players", "--options=plot.plot_individual_player_tracking=true",
                                settings + "telemetry-db-dir=" + str(recordings),
                                settings + "telemetry-game-id=" + recorded)
    debugged, with_debug = archive("debug", "--options=plot.debug_play_tracker=true")
    moving, with_moving = archive("moving", "--options=plot.plot_moving_boxes=true")
    assert frames == with_boxes == with_debug == with_moving > 0, (
        name, "the four runs' pairs", frames, with_boxes, with_debug, with_moving)
    database = recordings / (recorded + "_telemetry-1.db")
    read = harness.player_drawing_read(name, plain, boxed, debugged, database, frames)
    # The moving boxes' switch draws on no archive: no square of its picture differs from the plain one's by
    # more than two plain archives of the same pairs do.
    _, _, beside = harness.tile_levels(moving, plain, harness.PLAYER_DRAWING_TILE, harness.PLAYER_DRAWING_OVER)
    apart = max(max(levels) for levels in beside)
    assert apart <= harness.PLAYER_DRAWING_LEVEL, (name, "the moving boxes' switch changed the archive", apart)
    changed = case.close()
    print(json.dumps(dict(read, role=context.role, moving=apart, changed=changed)), flush=True)


class Timeline:
    """A step's time in `paced_audio`: when a timeline has reported this many pairs and the preview has said
    that it drew a picture of it. It keeps the time of each pair it saw, and whether the preview had drawn
    before the second pair was reported, which is not held: the draw races the pair's work."""

    def __init__(self, pairs, drawn):
        self.pairs, self.drawn = pairs, drawn
        self.times, self.ready_at = [], None

    def __call__(self, line):
        if line.startswith("HSTREAM_AMD_FRAME "):
            self.times.append(pair_time(line))
        elif line.startswith(self.drawn) and self.ready_at is None:
            self.ready_at = len(self.times)
        return len(self.times) >= self.pairs and self.ready_at is not None


class Sought(Timeline):
    """The same for the timeline a seek starts, as a step that begins when the seek is sent. Its pairs count
    from the new place's first one, which the frame records number 0: the pairs of the old place that are
    still reported behind the command are not its own. The seek's answer has to have come as well, wherever
    it comes: the launcher answers before the new place's first pair, the application once it has seen that
    pair's picture."""

    def __init__(self, pairs, drawn, generation):
        super().__init__(pairs, drawn)
        self.answer = "HSTREAM_SEEK status=ok generation=%d " % generation
        self.answered = self.began = False

    def __call__(self, line):
        if line.startswith(self.answer):
            self.answered = True
        elif line.startswith("HSTREAM_AMD_FRAME "):
            if " sequence=0 " in line:
                self.began, self.times = True, []
            if self.began:
                self.times.append(pair_time(line))
        elif line.startswith(self.drawn) and self.ready_at is None:
            self.ready_at = len(self.times)
        return self.answered and len(self.times) >= self.pairs and self.ready_at is not None


def paced_audio_case(context, name):
    """A paced preview shows each picture with that picture's own sound, and an archive keeps the sound it had.

    A paced preview with sound presents a picture once it has the sound up to the picture's end. Read to the
    sample nearest that end, a pair's sound can stop a part of a sample short of its picture: at 60000/1001
    pairs a second and 48 kHz one pair position in five is given 800 samples for a picture of 800.8. The paced
    preview is given every sample that begins before the picture ends. Every other output keeps the nearest
    sample.

    The first launch plays a paced preview with the recorded sound and a discard output beside it that takes
    the same track. GStreamer's log of the paced mapping (GST_DEBUG=paced-playback:6) has every picture the
    preview was given and every end of sound it admitted. For each picture but the last three of a timeline
    there is an admitted end at or past the picture's end and no more than a sample past it: the picture's
    own sound let it through. An output refuses sound that does not follow what it holds, so the run ends
    without an error only if the preview and the discard output beside it each took every sample once.

    The launch seeks five times, to five pair positions one after the other two seconds into the run, and
    plays ten pairs at each: where the game's rates repeat every five pairs, at least one of the five landed
    on a place whose first picture the nearest sample would have left short.

    Two more launches write an archive of six pairs from that short place, where the sixth pair is short
    again: one alone, and one beside the paced preview, where the archive takes the sample the preview was
    given early with the pair after it, and after the last pair not at all. Each archive's sound ends before
    its pictures do, as the nearest sample leaves it, which also shows that the place is a short one; and the
    two hold the same sound packets with the same times. The mapping's log of the run beside the preview has
    each of its six pictures let through by its own sound, the first of them short.
    """
    base, said, reads = commands(), context.preview, context.reads
    case = base.Case(context, name)
    fps, period = context.rate, context.period
    sample_rate, track_start = reads.sound()
    sample = Fraction(10**9, sample_rate)
    track_start = round(track_start * period)
    first_request = said["first"]

    def nearest(at):
        """The sample the recorded track is read to for a time on its clock: the nearest, a half rounded up."""
        return (at * sample_rate + 500000000) // 10**9

    def short_of(begins, end):
        """Whether the samples up to the one nearest a picture's end are fewer than those that begin before
        it: `begins` is where the timeline's sound begins on the track's clock, `end` the picture's end on the
        timeline."""
        return nearest(begins + end) - nearest(begins) < -(-end * sample_rate // 10**9)

    def let_through(timelines, firsts, unheld):
        """Holds the mapping's log of a run to the rule: each picture's own sound let it through.

        `firsts` has the source time of each timeline's first pair, and the last `unheld` pictures of a
        timeline are left out. Returns how many pictures were held, how many of them the nearest sample would
        have left short, and which timelines began with such a picture.
        """
        assert len(timelines) == len(firsts), (
            name, "the mapping's log has other timelines", len(timelines), len(firsts))
        window = sample + 2
        kept = short = 0
        began_short = []
        for index, (pictures, admitted) in enumerate(timelines):
            assert len(pictures) > unheld, (
                name, "a timeline has too few pictures in the mapping's log", index, pictures)
            begins = firsts[index] + track_start
            for start_ns, end in pictures[:len(pictures) - unheld]:
                covering = [at for at in admitted if end <= at <= end + window]
                assert covering, (name, "a picture's own audio did not let it through", index, start_ns, end,
                                  [at for at in admitted if abs(at - end) < 4 * period][:6])
                kept += 1
                if short_of(begins, end):
                    short += 1
                    if start_ns == 0:
                        began_short.append(index)
        return kept, short, began_short

    # Whether five pair positions in a row hold every way a pair can lie on the sample clock, and some lie short.
    repeats = (5 * sample_rate * fps.denominator) % fps.numerator == 0
    fractional = (sample_rate * fps.denominator) % fps.numerator != 0
    preview = ["--render-realtime", "--ui-preview-windows=program:1001", "--ui-preview-active=program", SOUND]
    drawn = ready("program", first_request)
    origin = Fraction(context.start) * 10**9
    run = None

    def logged(directory):
        directory.mkdir()
        return preview_environment(case, {"GST_DEBUG": "paced-playback:6", "GST_DEBUG_NO_COLOR": "1",
                                          "GST_DEBUG_FILE": str(directory / "%p.log")})

    try:
        mapping = context.directory / (name + "-" + context.role + "-mapping")
        # Five places one pair apart, two seconds into the run. A seek goes to the first pair at or after its
        # position, so each is asked for half a pair early. Each timeline plays ten pairs, so that its first
        # pictures' sound has been admitted before the next seek flushes what is still on its way; and a seek
        # is sent behind the answer of the one before it, which the application gives once it has seen the
        # new place's first picture.
        timelines = [Timeline(10, drawn)] + [Sought(10, drawn, number) for number in range(1, 6)]
        places = []

        def seek(number):
            def act(_process, _found):
                places.append(timelines[0].times[0] + (119 + number) * period)
                return "@seek %d %d" % (round(places[-1] - period / 2 - origin), number)
            return act
        steps = [(timelines[number - 1], seek(number)) for number in range(1, 6)]
        steps.append((timelines[5], "q"))
        run = case.launch(case.line("RENDER,FAKE", "-t=60", *preview), steps, env=logged(mapping))
        stretches = held(case, run, len(steps), timelines=6)
        text = base.text_of(run)
        assert "HSTREAM_SEEK status=failed" not in text and "HSTREAM_SEEK status=rejected" not in text, (
            name, "a seek failed")
        landed = [times[0] for times in stretches[1:]]
        for number, (at, place) in enumerate(zip(landed, places)):
            assert abs(at - place) < period / 4, (
                name, "the seek landed on another pair", number, at, float(place))
        checked, short, began_short = let_through(reads.mapping(mapping), [stretches[0][0]] + landed, 3)
        short_first = [index - 1 for index in began_short if index]
        drawn_first = [timeline.ready_at < 2 for timeline in timelines[1:]]
        if repeats and fractional:
            assert short_first, (name, "none of five pair positions in a row was short", landed)
        result = dict(case=name, role=context.role, exit=run.code, pictures=checked, short=short,
                      short_first=short_first, drawn_before_second_pair=drawn_first)
        if not short_first:
            # The game's rates leave no first pair short within five places: there is no such place to archive.
            result["changed"] = case.close()
            print(json.dumps(result), flush=True)
            return
        # Six pairs from the short place: the limit ends the run at the pair that completes five and a half.
        place = landed[short_first[0]]
        clip = ["--start-time=%.9f" % float((place - period / 2) / 10**9), "-t=%.9f" % float(5.5 * period / 10**9)]
        archives = {}
        started = context.directory / (name + "-" + context.role + "-mapping-start")
        for kind, sinks, extra, env in (("alone", "ENCODE_FILE", [], None),
                                        ("beside", "RENDER,ENCODE_FILE", preview, logged(started))):
            path = context.directory / ("%s-%s-%s.mp4" % (name, context.role, kind))
            run = case.launch(case.line(sinks, "--options=video_out.output_video_path=" + str(path), *clip, *extra,
                                        start=False), env=env)
            stretches = held(case, run, 0, first=place)
            assert len(stretches[0]) == 6, (name, kind, "not six pairs from the short place", stretches[0], place)
            video = context.archive(path, 6)
            stream, packets = reads.packets(path)
            # The nearest sample to the sixth picture's end is short of it, and the archive's sound ends there.
            if repeats and fractional:
                assert Fraction(stream["duration"]) < Fraction(video["duration"]), (
                    name, kind, "the archive's audio does not end before its pictures: an archive past the "
                    "nearest sample, or a place the case took for short that is not", stream, video["duration"])
            archives[kind] = (stream, packets)
        # The run beside the preview began on the short place: its first picture, and every one of the six,
        # was let through by its own sound.
        at_start = let_through(reads.mapping(started), [place], 0)
        assert at_start[0] == 6 and at_start[2] == [0], (name, "the run that starts on the short place", at_start)
        assert archives["alone"] == archives["beside"], (
            name, "an archive beside a paced preview does not hold the audio of one made alone",
            archives["alone"][0], archives["beside"][0])
        result["archive"] = dict(audio=archives["alone"][0]["duration"], packets=len(archives["alone"][1]))
        result["changed"] = case.close()
        print(json.dumps(result), flush=True)
    except BaseException:
        if run is not None:
            printed_on_failure(run)
        raise


def sought(generation):
    """The answer to a seek that was taken."""
    return "HSTREAM_SEEK status=ok generation=%d position_ns=" % generation


def ahead_in_timelines(run):
    """How far a run played ahead of its source within each of its timelines, in seconds, at its most: the
    video since a timeline's first pair less the time that passed since that pair was reported. A seek
    starts a timeline, whose pairs count from nought again."""
    first, ahead = None, None
    for moment, line in run.log:
        if not line.startswith("HSTREAM_AMD_FRAME "):
            continue
        at = pair_time(line)
        if first is None or " sequence=0 " in line:
            first = (moment, at)
        ahead = max(ahead or 0.0, (at - first[1]) / 1e9 - (moment - first[0]))
    return ahead


def landed(context, name, stretches, places):
    """Each seek that was taken landed on the first pair at or after its place: `places` are nanoseconds from
    the run's start, one for each timeline behind the first."""
    origin = Fraction(context.start) * 10**9
    assert len(places) == len(stretches) - 1, (name, "the seeks that were taken", len(stretches) - 1, places)
    for number, (times, place) in enumerate(zip(stretches[1:], places)):
        assert 0 <= times[0] - (origin + place) < context.period, (
            name, "the seek landed on another pair", number, times[0], float(origin + place))


def seek_render_case(context, name):
    """A seek under each of the desktop's channels, under none, and in a window without channels.

    The first launch plays Program into a window under the desktop's channels with the recorded sound, not
    paced. A seek is sent while Program is shown, while Stitched is, while the first camera is, while no
    channel is, and once more under Program. Under a shown channel the seek is taken: a new run of pairs
    begins at the first pair at or after the place, and the channel that is shown says `ready` again, under
    the request that selected it, once its window has drawn that place; a channel that is not shown says
    nothing. A camera's channel stands outside the sources a seek replaces, and answers as the others. With no
    channel shown each program has its own answer (ANSWERS). The channels' answers of the whole run are the
    steps' own, one for one: a seek adds the one `ready` and nothing else.

    The second launch is a window without the desktop's channels: its seek is taken, its window draws on, and
    it says no channel's answer, for nothing armed it.
    """
    base, said = commands(), context.preview
    case = base.Case(context, name)
    first = said["first"]
    places = {1: 2 * 10**9, 2: 5 * 10**8, 3: 3 * 10**9, 4: 10**9, 5: 0}

    def request(launcher):
        return launcher + first - 1

    def select(channel, launcher):
        return "@set-preview-active %s %d" % (channel, request(launcher))

    def seek(number):
        return "@seek %d %d" % (places[number], number)

    run = None
    try:
        script = Script()
        script.wait("HSTREAM_PREVIEW_RUNTIME status=ready channel=program generation=%d\n" % first)
        script.wait(answer("program", "activated", first) + "message=" + said["armed"] + "\n")
        script.wait(ready("program", first), then=seek(1))
        # The seek's answer and the shown channel's `ready` come in whichever order: the launcher answers a
        # seek before the new place's first pair, the application once it has seen that pair's picture.
        script.wait(sought(1), ready("program", first), then=select("stitched", 2))
        script.wait(answer("program", "deactivated", request(2)))
        script.wait(answer("stitched", "activated", request(2)))
        script.wait(ready("stitched", request(2)), then=seek(2))
        script.wait(sought(2), ready("stitched", request(2)), then=select("source0", 3))
        script.wait(answer("stitched", "deactivated", request(3)))
        script.wait(answer("source0", "activated", request(3)))
        script.wait(ready("source0", request(3)), then=seek(3))
        script.wait(sought(3), ready("source0", request(3)), then=select("none", 4))
        script.wait(answer("source0", "deactivated", request(4)))
        script.wait(answer("none", "deactivated", request(4)), then=seek(4))
        # No channel is shown: each program's own answer.
        script.wait(said["hidden_seek"] % 4, then=select("program", 5))
        script.wait(answer("program", "activated", request(5)))
        script.wait(ready("program", request(5)), then=seek(5))
        script.wait(sought(5), ready("program", request(5)))
        script.pairs(6, then="q")
        run = case.launch(case.line("RENDER", "-t=30", WINDOWS, *preview_words(), "--ui-preview-active=program",
                                    SOUND), script.steps, env=preview_environment(case))
        hidden = said["hidden_seek"].startswith("HSTREAM_SEEK status=ok")
        taken = [places[number] for number in sorted(places) if number != 4 or hidden]
        stretches = held(case, run, len(script.steps), timelines=1 + len(taken))
        landed(context, name, stretches, taken)
        answered = answers_of(run)
        assert answered == script.answers, (
            name, "the channels' answers are not the steps' own", answered, script.answers)
        draws = draws_of(run)
        assert set(draws) == {"program", "stitched", "source0"}, (name, "the draws", draws)
        assert all(draws[channel][0] > 0 for channel in draws), (name, "a channel that was shown drew nothing", draws)
        pairs = sum(map(len, stretches))
        # A window without the desktop's channels.
        steps = [(12, "@seek 2000000000 1"), (sought(1), None), (base.More(12), "q")]
        run = case.launch(case.line("RENDER", "-t=30", *preview_words(), SOUND), steps,
                          env=preview_environment(case))
        stretches = held(case, run, len(steps), timelines=2)
        landed(context, name, stretches, [2 * 10**9])
        assert answers_of(run) == [], (name, "a window without channels said a channel's answer", answers_of(run))
        window = draws_of(run)
        assert set(window) == {"program"} and window["program"][0] > 0, (
            name, "the window without channels drew nothing behind its seek", window)
        changed = case.close()
        print(json.dumps(dict(case=name, role=context.role, exit=run.code, pairs=pairs, seeks=len(taken),
                              draws=draws, window=window, changed=changed)), flush=True)
    except BaseException:
        if run is not None:
            printed_on_failure(run)
        raise


def seek_paced_case(context, name):
    """A preview that keeps the source's pace, with its sound, across a seek forward and a seek back.

    Program plays into a window at normal speed with the recorded sound, to the device that keeps no time.
    After thirty pairs the run seeks five seconds in, plays thirty pairs there, seeks back to one second in
    and plays thirty more. Each seek is taken and lands on the first pair at or after its place; the window
    draws each place, which a paced preview does once the picture's own sound has come, so the channel says
    `ready` again each time; and within each of the three timelines the run never plays more video than the
    time that passed, but for the pictures an output holds ready: an output whose clock ran on while the
    sources were replaced would find every picture of the new place late, and show each as it came.
    """
    base, said = commands(), context.preview
    case = base.Case(context, name)
    drawn = ready("program", said["first"])
    places = [5 * 10**9, 10**9]
    run = None
    try:
        timelines = [Timeline(30, drawn), Sought(30, drawn, 1), Sought(30, drawn, 2)]
        steps = [(timelines[0], "@seek %d 1" % places[0]), (timelines[1], "@seek %d 2" % places[1]),
                 (timelines[2], "q")]
        run = case.launch(case.line("RENDER", "-t=60", "--ui-preview-windows=program:1001",
                                    "--ui-preview-active=program", "--render-realtime", SOUND),
                          steps, env=preview_environment(case))
        stretches = held(case, run, len(steps), timelines=3)
        text = base.text_of(run)
        assert "HSTREAM_SEEK status=failed" not in text and "HSTREAM_SEEK status=rejected" not in text, (
            name, "a seek failed")
        assert "refused resume" not in text, (name, "the sound's device refused the resume")
        landed(context, name, stretches, places)
        ahead = ahead_in_timelines(run)
        assert ahead is not None and ahead < 0.5, (name, "the run played ahead of the source by", ahead)
        changed = case.close()
        print(json.dumps(dict(case=name, role=context.role, exit=run.code, pairs=[len(times) for times in stretches],
                              ahead=round(ahead, 3), changed=changed)), flush=True)
    except BaseException:
        if run is not None:
            printed_on_failure(run)
        raise


class Captured:
    """A step's time: when a capture of a channel's window, written to `path`, has been answered with its
    identity. It keeps the request the picture was shown under and the picture's time on its preview's
    timeline. A capture that is answered without a picture fails the case there."""

    def __init__(self, name, channel, path):
        self.name, self.named = name, " channel=%s path=%s" % (channel, path)
        self.request = self.time = None

    def __call__(self, line):
        at = line.find("runtime preview frame ")
        if at < 0 or self.named not in line:
            return False
        words = line[at:].split()
        assert words[3] not in ("unavailable", "failed"), (self.name, "a capture has no picture", line.strip())
        if words[3] != "identity":
            return False
        fields = dict(word.split("=", 1) for word in words[4:])
        self.request, self.time = int(fields["generation"]), int(fields["pipeline-pts-ns"])
        return True


def desktop_seeks_case(context, name):
    """The commands of the desktop's seek check, on a Program launch that shows Stitched.

    The desktop's check plays at normal speed with sound, asks the runner for each displayed frame with
    `@capture-preview-frame`, jumps ten seconds forward and back while the run plays, and during a pause keeps
    its jumps and sends them as one seek once the resume is acknowledged. This case sends those commands, in
    the desktop's words, to a Program launch under the desktop's channels with Stitched as the launch's own
    channel:

      two captures half a second apart; a jump of ten seconds forward (`@seek-relative`), its answer, and two
      captures; a jump back, its answer, and two captures; a pause of the process, a second during which
      the process is stopped, the resume, and then the two jumps of ten seconds that were kept, as one seek
      to a place twenty seconds on (`@seek`), its answer, and two captures; the stop.

    Held: every capture has a picture, under the request that showed the channel; the two captures of each
    place are of two pictures, the later one later on the preview's timeline; a seek starts that timeline
    again, so a capture's time lies within the pairs its timeline has reported and those under way; the
    acknowledged position goes forward at the jump forward, back at the jump back, and the seek at the
    resume lands on the first pair at or after its place; the channel is ready again behind each seek; and
    within each timeline the run keeps the source's pace.
    """
    base, said = commands(), context.preview
    case = base.Case(context, name)
    first = said["first"]
    jump = 10 * 10**9
    shown = ready("stitched", first)
    run = None
    try:
        pictures = context.directory / (name + "-" + context.role + "-captures")
        pictures.mkdir()
        captures = [Captured(name, "stitched", pictures / ("capture-%d.png" % number)) for number in range(8)]

        def capture(number):
            return "@capture-preview-frame stitched %s" % (pictures / ("capture-%d.png" % number))

        answers = [Each(sought(number), shown) for number in (1, 2, 4)]
        steps = [("HSTREAM_PREVIEW_RUNTIME status=ready channel=stitched generation=%d\n" % first, None),
                 (answer("stitched", "activated", first) + "message=" + said["armed"] + "\n", None),
                 (shown, capture(0)), (captures[0], None), (base.More(30), capture(1)),
                 (captures[1], "@seek-relative %d 1" % jump),
                 (answers[0], capture(2)), (captures[2], None), (base.More(30), capture(3)),
                 (captures[3], "@seek-relative %d 2" % -jump),
                 (answers[1], capture(4)), (captures[4], None), (base.More(30), capture(5)),
                 (captures[5], "@process-pause 3")]

        def stand(process, found):
            base.stand_still(1)(process, found)
            return "@process-resume 3"

        def position(found):
            return int(found.lines[sought(found.number)].split("position_ns=", 1)[1].split()[0])

        for number, found in zip((1, 2, 4), answers):
            found.number = number
        target = []

        def kept_jumps(_process, _found):
            # The desktop adds a jump made during a pause to the place it holds, which is the last one the
            # runner acknowledged, and sends the sum when the resume is acknowledged.
            target.append(position(answers[1]) + 2 * jump)
            return "@seek %d 4" % target[0]

        steps += [(base.prepared(3), stand), (base.resumed(3), kept_jumps),
                  (answers[2], capture(6)), (captures[6], None), (base.More(30), capture(7)),
                  (captures[7], "q")]
        run = case.launch(case.line("RENDER", "-t=120", WINDOWS, *preview_words(), "--ui-preview-active=stitched",
                                    "--render-realtime", SOUND), steps, env=preview_environment(case))
        stretches = held(case, run, len(steps), timelines=4)
        text = base.text_of(run)
        assert "HSTREAM_SEEK status=failed" not in text and "HSTREAM_SEEK status=rejected" not in text, (
            name, "a seek failed")
        assert "refused resume" not in text, (name, "the sound's device refused the resume")
        times = [found.time for found in captures]
        assert all(found.request == first for found in captures), (
            name, "a capture is not under the request that showed the channel", [found.request for found in captures])
        for early, late in ((0, 1), (2, 3), (4, 5), (6, 7)):
            assert times[late] > times[early], (name, "the picture did not advance between two captures", times)
        # A seek starts the preview's timeline again: a capture's time lies within the pairs its timeline
        # had reported when the capture was answered, the first capture behind a seek as any other.
        # Stitched's picture of a pair is drawn before that pair is out at the sinks, which is when its
        # frame record is said: a capture can be the pairs under way ahead of the records, and no more
        # than sixteen are under way in a paced run.
        under_way = 16
        for number, found in enumerate(captures):
            step = next(index for index, (when, _) in enumerate(steps) if when is found)
            reported = 0
            for _, line in run.log[:run.taken[step][1]]:
                if line.startswith("HSTREAM_AMD_FRAME "):
                    reported = 1 if " sequence=0 " in line else reported + 1
            assert times[number] <= (reported + under_way) * context.period, (
                name, "a capture behind a seek is not of the new timeline", number, times[number], reported)
        forward, back, resumed_at = (position(found) for found in answers)
        assert forward >= jump, (name, "the jump forward went back", forward)
        assert forward - jump <= back < forward, (name, "the jump back did not go back ten seconds", forward, back)
        # The seek at the resume: its place as the desktop reckoned it, and where the run then stands.
        assert 0 <= resumed_at - target[0] < context.period, (
            name, "the seek at the resume was acknowledged at another place", resumed_at, target)
        origin = Fraction(context.start) * 10**9
        assert 0 <= stretches[3][0] - (origin + target[0]) < context.period, (
            name, "the seek landed on another pair", stretches[3][0], float(origin + target[0]))
        ahead = ahead_in_timelines(run)
        assert ahead is not None and ahead < 0.5, (name, "the run played ahead of the source by", ahead)
        changed = case.close()
        print(json.dumps(dict(case=name, role=context.role, exit=run.code,
                              pairs=[len(times_) for times_ in stretches], capture_times=times,
                              positions=[forward, back, resumed_at], ahead=round(ahead, 3), changed=changed)),
              flush=True)
    except BaseException:
        if run is not None:
            printed_on_failure(run)
        raise


def play_case(context, name):
    if name in ("preview_protocol", "preview_realtime"):
        protocol_case(context, name)
    elif name == "preview_rink_map":
        rink_map_case(context, name)
    elif name == "preview_start":
        start_case(context, name)
    elif name == "preview_window":
        window_case(context, name)
    elif name == "paced_audio":
        paced_audio_case(context, name)
    elif name == "key_pause_paced":
        key_pause_paced_case(context, name)
    elif name == "key_pause_at_end":
        key_pause_at_end_case(context, name)
    elif name == "preview_archives":
        preview_archives_case(context, name)
    elif name == "frame_pairs":
        frame_pairs_case(context, name)
    elif name == "seek_render":
        seek_render_case(context, name)
    elif name == "seek_paced":
        seek_paced_case(context, name)
    elif name == "desktop_seeks":
        desktop_seeks_case(context, name)
    elif name == "player_drawing":
        player_drawing_case(context, name)
    elif name == "pauses_beside_preview":
        pauses_beside_preview_case(context, name)
    else:
        raise AssertionError(("preview", "no such case", name))


def preview_context(cli, application, game, start, directory, rate=None, patience=600, archive=None, reads=None,
                    in_step=False):
    """What the cases are played with: the pause and command cases' context, with what each program says
    about a preview and how a game and a run's leavings are read. `in_step` is a stand-in's test's: its
    launches may be read in step (AmdPauseCommandCases.py, play)."""
    base, harness = commands(), lifecycle()
    context = base.Context(cli, application, game, start, directory, rate=rate,
                           pace=base.PACE._replace(patience=patience), archive=archive, in_step=in_step)
    context.preview = ANSWERS[context.role]
    context.reads = reads or Reads(
        canvas=lambda: harness.saved_canvas(game), camera=lambda: harness.camera_picture(game, "left"),
        sound=lambda: harness.recording_audio(game), mapping=harness.paced_mapping_log,
        packets=harness.audio_packets)
    return context


def main(arguments):
    if not arguments:
        print(__doc__, file=sys.stderr)
        return 2
    cli, rest = os.path.abspath(arguments[0]), arguments[1:]
    application = "--one" in rest
    cases = [word for word in rest if word != "--one"] or CASES
    game = os.environ["HSTREAM_AMD_TEST_GAME_ID"]
    start = os.environ["HSTREAM_AMD_TEST_START_SECONDS"]
    kept = os.environ.get("HSTREAM_AMD_TEST_KEEP")
    if kept:
        # What the cases write (their archives, their recordings) is made there and stays.
        os.makedirs(kept, exist_ok=True)
        context = preview_context(cli, application, game, start, kept)
        for name in cases:
            play_case(context, name)
        return 0
    with tempfile.TemporaryDirectory(prefix="amd-preview-") as directory:
        context = preview_context(cli, application, game, start, directory)
        for name in cases:
            play_case(context, name)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
