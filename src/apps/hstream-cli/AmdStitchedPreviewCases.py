#!/usr/bin/env python3
"""The stitched playback's preview cases of the AMD lifecycle list, for the AMD launcher and for the one
application.

    AmdStitchedPreviewCases.py CLI [--one] [CASE...]

CLI is the program under test: the AMD launcher (`hstream-cli` of a ROCm build) or, with `--one`, the one
application (`hstream-cli-one`). Every case launches the desktop's Stitched playback of a saved game:
`--stitching-calibration-only` with the render sink. The panorama is the instance's own stream there. Its
output is the stitched monitor, which plays the recorded sound and keeps the source's pace where the launch
asks for normal speed; under the desktop's channels it is the channel `stitched`, and each camera's channel
shows that camera's picture.

  stitched_window           a window of the launch's own, without the desktop's channels: a quarter second to its
                            own end, and a run whose input holds two selections at the launch
  stitched_protocol         the desktop's channels (`stitched`, `source0`, `source1`): each selected and hidden,
                            no channel, the layers' command, the mute, a pause of the process, and a capture of
                            `stitched`, `main`, `program` and a hidden camera
  stitched_realtime         normal speed with the recorded sound: muted and heard again, a pause of the process,
                            and the pace against the clock
  stitched_pause            the process's pause and resume, a second stopped in between
  stitched_key_pause_paced  the application's keys `p` and `r` at normal speed with the sound
  stitched_key_pause_at_end those keys between the end of the sink that discards and the monitor's own, in a
                            run that plays to the recording's end
  stitched_discard          the sink that discards beside the render sink
  stitched_desktop_seeks    the commands of the desktop's seek check, in the desktop's order, at normal speed
                            with the sound
  stitched_rink_map         the desktop's Rink checkbox in the launch's environment: the run plays as without
                            it, and says no word of a rink map

Every preview draws into no window (HSTREAM_AMD_PREVIEW_OFFSCREEN=1), so a case needs no display, and the
recorded sound plays to a device the case defines for the run: ALSA's null device behind a wrapper that offers
linear PCM alone. The window numbers of a launch only name the desktop's channels.

What both programs are held to alike is written once. Where the answer is the launcher's own, the case names
what each program says (ANSWERS here, and the preview cases' and the pause cases' own): those are the
differences between the two, and nothing else is.

It needs HSTREAM_AMD_TEST_GAME_ID and HSTREAM_AMD_TEST_START_SECONDS for a saved, unrotated, calibrated game
under HM_GAME_DIR with half a minute and more of recording behind the start; ffprobe; and PyYAML. Every case
plays a private copy of the game. With HSTREAM_AMD_TEST_LOGS, a directory, what each launch printed is kept
there, a file a launch.

amd_stitched_preview_case_test plays every case against a stand-in program (AmdStitchedPreviewStandIn.py): no
GPU.
"""

from collections import namedtuple
from decimal import Decimal
from fractions import Fraction
import importlib.util
import json
import math
import os
from pathlib import Path
import sys
import tempfile


def preview():
    """The preview cases' file, whose steps, readings and context these cases share (AmdPreviewCases.py,
    beside this file)."""
    if not hasattr(preview, "module"):
        spec = importlib.util.spec_from_file_location("preview_cases", Path(__file__).with_name("AmdPreviewCases.py"))
        preview.module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(preview.module)
    return preview.module


def commands():
    """The pause and command cases' file, whose runner and private games the cases share."""
    return preview().commands()


def lifecycle():
    """The lifecycle harness, whose helpers the cases share."""
    return preview().lifecycle()


CASES = ["stitched_window", "stitched_protocol", "stitched_realtime", "stitched_pause", "stitched_key_pause_paced",
         "stitched_key_pause_at_end", "stitched_discard", "stitched_desktop_seeks", "stitched_rink_map"]

# The desktop's channels of a stitched playback: a window for Stitched and one for each camera.
WINDOWS = "--ui-preview-windows=stitched:1002,source0:1003,source1:1004"
STAGE = "--stitching-calibration-only"

# What each program says where the answer is the launcher's own, beside what the preview cases' table and
# the pause cases' table say of each (`first`, `armed`, `silent_mute`, `windowless`, `at_launch`, `key`).
#   size       the launcher says the size of the monitor's picture before it reads a pair, in a record of its
#              own; the application says none: its monitor opens at the first panorama
#   stage      the application says which stage it plays, as on NVIDIA; the launcher says none
#   main       a capture of `main`: the launcher's is the monitor's picture with its identity, under the request
#              the channel is shown under; the application reads the picture of the render sink there, as the
#              NVIDIA application does: a picture with no identity
#   program    a capture of `program`, which this stage has no channel for: the launcher refuses it with a
#              reason, the application without one
#   beside     the sink that discards beside the render sink: the launcher plays the monitor alone, and the
#              application gives the sink its own branch; both report every pair once
ANSWERS = {
    "launcher": dict(size="HSTREAM_AMD_STITCHED_PREVIEW width=%d height=%d\n", stage=None, main="identified",
                     program="This run has no preview of that channel"),
    "one": dict(size=None, stage="HSTREAM_PIPELINE_MODE mode=stitching-calibration-only", main="plain", program=""),
}

ABSENT = "GPU preview has not presented a frame"

# How a game and what a run leaves are read: the preview cases' readers, and the size the second camera's
# picture is displayed at.
Reads = namedtuple("Reads", "canvas camera second_camera sound mapping packets")


def stitched_case(base):
    """A case's private copy of the game and its launches, on the stitched line: the stage's flag, no
    detector's file and no model cache, which a stage without a model has no use for, and no runner's name,
    which is Program's."""

    class Stitched(base.Case):
        def line(self, sinks, *more, start=True):
            context = self.context
            place = context.start if start is True else start
            return [context.cli, "-g", context.game, "--enable-sources=URI-MULTIPLE", "--enable-sinks=" + sinks, STAGE,
                    *(["--start-time=" + place] if place else []), *more]

        def environment(self, more=None):
            env = super().environment(more)
            env.pop("HSTREAM_AMD_PROGRAM_RUNNER", None)
            return env

    return Stitched


def budget():
    """What the cases name of the desktop's preview limits, so that each channel's size is known before a run
    says anything, on a card of any size (the harness's PREVIEW_* constants)."""
    harness = lifecycle()
    return ["--options=desktop_preview.max_gpu_bytes=%d,desktop_preview.low_memory_max_gpu_bytes=%d" % (
                harness.PREVIEW_BUDGET, harness.PREVIEW_BUDGET),
            "--options=desktop_preview.max_width=%d,desktop_preview.max_height=%d" % (
                harness.PREVIEW_SIDE, harness.PREVIEW_SIDE),
            "--options=runtime.amd.output_pool_frames=%d" % harness.PREVIEW_POOL]


def held(case, run, steps, timelines=1, bounded=None, start=None):
    """What every launch of a stitched playback's preview is held to: what the preview cases hold every launch
    of a preview to, and for this stage: no track is observed, a bounded run holds ceil(length x rate) pairs,
    and each program says of the stage what is its own to say (ANSWERS). Returns the pairs' times, a list a
    timeline. With `start`, the launch's own start, the launch is held as the pause cases hold one that
    names its start and whose steps need not all be taken."""
    cases, context, name = preview(), case.context, case.name
    if start is None:
        stretches = cases.held(case, run, steps, timelines=timelines)
    else:
        stretches = [[moment for _, moment in case.held(run, None, None, start=start)]]
    text = commands().text_of(run)
    pairs = sum(len(times) for times in stretches)
    assert ("HSTREAM_AMD_COMPLETE frames=%d track-observations=0\n" % pairs) in text, (
        name, "the last record of a stage without a tracker", text[-600:])
    if bounded is not None:
        assert pairs == math.ceil(bounded * context.rate), (name, "the bounded run's pairs", pairs, bounded)
    said = context.stitched
    panorama = cases.lifecycle().native_preview_size(context.reads.canvas())
    sizes = [line for _, line in run.log if line.startswith("HSTREAM_AMD_STITCHED_PREVIEW ")]
    assert sizes == ([said["size"] % panorama] if said["size"] else []), (name, "the monitor's size", sizes, panorama)
    stages = [line for _, line in run.log if line.startswith("HSTREAM_PIPELINE_MODE ")]
    if said["stage"]:
        assert len(stages) == 1 and stages[0].startswith(said["stage"]), (name, "the stage's record", stages)
    else:
        assert not stages, (name, "the stage's record", stages)
    return stretches


def window_case(context, name):
    """A window of the launch's own, without the desktop's channels.

    The first launch plays a quarter second to its own end: it holds the pairs whose time from the first is
    less than its length, its window draws pictures and is never cleared, and it says no channel's answer.

    The second names the window (`--render-window-id`) and has a request for Stitched and one for no channel
    in its input when it is launched; it is stopped ten pairs after both are answered. None comes last, so
    that the draws of the run follow it: a refusal that hid the window would clear those draws instead of
    drawing them. The launcher answers both requests `unavailable`, before its first pair; the application
    refuses both commands, once its graph plays.
    """
    cases, base, said = preview(), commands(), context.preview
    case = stitched_case(base)(context, name)
    run = None
    try:
        run = case.launch(case.line("RENDER", "-t=0.251", *budget(), cases.SOUND), env=cases.preview_environment(case))
        stretches = held(case, run, 0, bounded=Fraction("0.251"))
        assert cases.answers_of(run) == [], (name, "a window without channels said a channel's answer")
        sizes, draws = cases.sizes_of(name, run), cases.draws_of(run)
        assert not sizes and set(draws) == {"stitched"}, (name, "the window's records", sizes, draws)
        assert draws["stitched"][0] > 0 and draws["stitched"][1] == 0, (
            name, "the window drew nothing or was cleared", draws)
        cases.drew_its_pairs(name, run, "stitched")
        pairs = len(stretches[0])
        script = cases.Script()
        refused = said["windowless"]
        if "%s" in refused:
            script.wait(refused % ("stitched", 2))
            script.wait(refused % ("none", 3))
        else:
            script.wait(refused, refused)
        script.pairs(10, then="q")
        run = case.launch(case.line("RENDER", "-t=20", "--render-window-id=1001", *budget(), cases.SOUND), script.steps,
                          first="@set-preview-active stitched 2\n@set-preview-active none 3\n",
                          env=cases.preview_environment(case))
        held(case, run, len(script.steps))
        answered = cases.answers_of(run)
        assert answered == script.answers, (
            name, "the channels' answers are not the steps' own", answered, script.answers)
        if said["at_launch"]:
            assert run.taken[1][2] == 0, (name, "a request was answered after the first pair", run.taken[1][2])
        named = cases.draws_of(run)
        assert set(named) == {"stitched"} and named["stitched"][0] > 0 and named["stitched"][1] == 0, (
            name, "the named window drew nothing or was cleared", named)
        cases.drew_its_pairs(name, run, "stitched")
        changed = case.close()
        print(json.dumps(dict(case=name, role=context.role, exit=run.code, pairs=pairs, draws=draws, named=named,
                              changed=changed)), flush=True)
    except BaseException:
        if run is not None:
            cases.printed_on_failure(run)
        raise


class Answered:
    """What a capture of a channel's window, written to `path`, was answered with, read from a run's lines:
    a picture's size, its identity where it has one, or the words it was refused with."""

    def __init__(self, channel, path):
        self.named = " channel=%s path=%s" % (channel, path)
        self.path = Path(path)
        self.size = self.request = self.time = self.refused = None

    def read(self, run):
        for _, line in run.log:
            at = line.find("runtime preview frame ")
            if at < 0 or self.named not in line:
                continue
            record = line[at:].rstrip("\n")
            words = record.split()
            if words[3] in ("unavailable", "failed"):
                self.refused = (words[3], record.split(" message=", 1)[1] if " message=" in record else "")
            elif words[3] == "identity":
                fields = dict(word.split("=", 1) for word in words[4:])
                self.request, self.time = int(fields["generation"]), int(fields["pipeline-pts-ns"])
            else:
                fields = dict(word.split("=", 1) for word in words[3:] if "=" in word)
                self.size = (int(fields["width"]), int(fields["height"]))
        return self


def protocol_case(context, name):
    """The desktop's channels over a stitched playback, while it draws.

    The run is launched as the desktop launches its Stitched playback: Stitched's window and one for each
    camera, Stitched shown. Each step waits for its answer, or for its answers in whichever order they come,
    and then sends the next command. After the run the channels' answers are compared with the steps' own, one
    for one and in their order: an answer too many, or one under another request, fails the case. Each channel
    says the size of the picture it shows, as the desktop's budget for one preview shows it, and the run says
    at its end what each channel's draws did.

    The steps: the launch's own selection and its first picture; the three layers asked for, an older
    selection of layers, and the layers switched off; the first camera, the second camera, and Stitched again;
    the same request once more; the mute and the sound heard again; no channel, and Stitched once more; a
    pause of the process, a second stopped, and the resume; the stop.

    Four captures are made while Stitched is shown, each behind a rate reset's answer, so that every record
    of the one before it has come: `stitched` is the monitor's picture with its identity, under the request the
    channel is shown under; `main` is the same window, and each program has its own answer (ANSWERS); the stage
    has no channel `program`, and each program refuses it in its own words; and the first camera's channel,
    which is hidden, has presented no picture.

    A stand-in's launch is read in step (AmdPauseCommandCases.py, play): its run stands behind each answer
    until the next command is in, so it does not reach its limit before the steps' last.
    """
    cases, base, harness = preview(), commands(), lifecycle()
    said, mine, reads = context.preview, context.stitched, context.reads
    case = stitched_case(base)(context, name)
    first = said["first"]

    def request(launcher):
        return launcher + first - 1

    def select(channel, launcher):
        return "@set-preview-active %s %d" % (channel, request(launcher))

    pictures = context.directory / (name + "-" + context.role + "-captures")
    pictures.mkdir()
    captures = {channel: Answered(channel, pictures / (channel + ".png"))
                for channel in ("stitched", "main", "program", "source0")}
    fences = iter(range(101, 200))

    def capture(channel):
        return "@capture-preview-frame %s %s\n@reset-progress-rate %d" % (
            channel, captures[channel].path, next(fences))

    def fence(number):
        return "HSTREAM_PROGRESS status=reset generation=%d " % number

    answer, ready, layers = cases.answer, cases.ready, cases.layers
    script = cases.Script()
    script.wait("HSTREAM_PREVIEW_RUNTIME status=ready channel=stitched generation=%d\n" % first)
    script.wait(answer("stitched", "activated", first) + "message=" + said["armed"] + "\n")
    script.wait(ready("stitched", first), then=capture("stitched"))
    # The four captures, each behind the answer of the one before it.
    script.wait(fence(101), then=capture("main"))
    script.wait(fence(102), then=capture("program"))
    script.wait(fence(103), then=capture("source0"))
    script.wait(fence(104), then="@set-preview-overlays 2 1 1 1")
    # The layers: the stage has no tracker and no cropper, so the players' and the play's layers find nothing
    # to draw, and the Rink layer tints the ice with the game's saved mask.
    script.wait(layers("applied", 2, 1, 1, 1), then="@set-preview-overlays 1 0 0 0")
    script.wait(layers("failed", 1, 0, 0, 0, "stale-generation"), then="@set-preview-overlays 3 0 0 0")
    script.wait(layers("applied", 3, 0, 0, 0), then=select("source0", 2))
    # The cameras' channels show each camera's picture, and the channel that was shown says that it is
    # switched off.
    script.wait(answer("stitched", "deactivated", request(2)))
    script.wait(answer("source0", "activated", request(2)))
    script.wait(ready("source0", request(2)), then=select("source1", 3))
    script.wait(answer("source0", "deactivated", request(3)))
    script.wait(answer("source1", "activated", request(3)))
    script.wait(ready("source1", request(3)), then=select("stitched", 4))
    script.wait(answer("source1", "deactivated", request(4)))
    script.wait(answer("stitched", "activated", request(4)))
    script.wait(ready("stitched", request(4)), then=select("stitched", 4))
    # The same request once more is stale. The monitor is the one branch that plays the recorded sound.
    script.wait(answer("stitched", "stale", request(4)), then="@set-render-audio-muted 1")
    script.wait("HSTREAM_RENDER_AUDIO muted=1 branches=1\n", then="@set-render-audio-muted 0")
    script.wait("HSTREAM_RENDER_AUDIO muted=0 branches=1\n", then=select("none", 5))
    script.wait(answer("stitched", "deactivated", request(5)))
    script.wait(answer("none", "deactivated", request(5)), then=select("stitched", 6))
    script.wait(answer("stitched", "activated", request(6)))
    script.wait(ready("stitched", request(6)), then="@process-pause 9")
    script.wait(base.prepared(9), then=base.stand_still(1))
    script.steps.append((base.After(context.pace.quiet), "@process-resume 9"))
    script.wait(base.resumed(9))
    script.pairs(10, then="q")
    run = case.launch(case.line("RENDER", "-t=60", WINDOWS, *budget(), "--ui-preview-active=stitched", cases.SOUND),
                      script.steps, env=cases.preview_environment(case), in_step=True)
    try:
        stretches = held(case, run, len(script.steps))
        answered = cases.answers_of(run)
        assert answered == script.answers, (
            name, "the channels' answers are not the steps' own", answered, script.answers)
        # The captures.
        for found in captures.values():
            found.read(run)
        shown = captures["stitched"]
        assert shown.refused is None and shown.request == first and shown.size and shown.path.stat().st_size > 0, (
            name, "the capture of Stitched", vars(shown))
        main = captures["main"]
        assert main.refused is None and main.size and main.path.stat().st_size > 0, (
            name, "the capture of main", vars(main))
        if mine["main"] == "identified":
            assert main.request == first and main.time >= shown.time, (name, "main is not the same window", vars(main))
        else:
            assert main.request is None, (name, "main has an identity", vars(main))
        absent = captures["program"]
        assert absent.refused == ("unavailable", mine["program"]) and not absent.path.exists(), (
            name, "the capture of a channel the stage has not", vars(absent))
        assert captures["source0"].refused == ("unavailable", ABSENT) and not captures["source0"].path.exists(), (
            name, "the capture of a hidden camera", vars(captures["source0"]))
        # No pair is reported while the process stands.
        paused = next(index for index, (when, _) in enumerate(script.steps) if when == base.prepared(9))
        case.quiet(run, paused, paused + 1)
        # Each channel says the size of the picture it shows.
        sizes, draws = cases.sizes_of(name, run), cases.draws_of(run)
        panorama = reads.canvas()
        assert sizes == {"stitched": harness.native_preview_size(panorama),
                         "source0": harness.native_preview_size(reads.camera()),
                         "source1": harness.native_preview_size(reads.second_camera())}, (
                             name, "the sizes", sizes, panorama)
        assert set(draws) == {"stitched", "source0", "source1"}, (name, "the draws", draws)
        assert all(draws[channel][0] > 0 for channel in draws), (name, "a channel that was shown drew nothing", draws)
        changed = case.close()
        print(json.dumps(dict(case=name, role=context.role, exit=run.code, pairs=sum(map(len, stretches)),
                              steps=len(script.steps), sizes=sizes, draws=draws,
                              captures={channel: [found.request, found.time, found.refused]
                                        for channel, found in captures.items()}, changed=changed)), flush=True)
    except BaseException:
        cases.printed_on_failure(run)
        raise


def realtime_case(context, name):
    """Normal speed with the recorded sound, on the monitor alone.

    The monitor keeps the source's pace on its sound's clock: the run never plays more video than the time
    that passed, but for the pictures an output holds ready. After thirty pairs the sound is muted and heard
    again, each answered by the one branch that plays it; the run is then paused, stopped a second and
    resumed, as its desktop pauses it, and goes on at the source's pace; it is stopped sixty pairs later.
    """
    cases, base = preview(), commands()
    said = context.preview
    case = stitched_case(base)(context, name)
    first = said["first"]

    def stand(process, found):
        base.stand_still(1)(process, found)
        return "@process-resume 9"

    steps = [(cases.ready("stitched", first), None), (base.More(30), "@set-render-audio-muted 1"),
             ("HSTREAM_RENDER_AUDIO muted=1 branches=1\n", "@set-render-audio-muted 0"),
             ("HSTREAM_RENDER_AUDIO muted=0 branches=1\n", None), (base.More(30), "@process-pause 9"),
             (base.prepared(9), stand), (base.resumed(9), None), (base.More(60), "q")]
    run = case.launch(case.line("RENDER", "-t=60", "--ui-preview-windows=stitched:1002", "--ui-preview-active=stitched",
                                *budget(), "--render-realtime", cases.SOUND), steps,
                      env=cases.preview_environment(case))
    try:
        stretches = held(case, run, len(steps))
        text = base.text_of(run)
        assert "refused resume" not in text, (name, "the sound's device refused the resume")
        told = base.acknowledgments(run)
        assert told == [base.prepared(9), base.resumed(9)], (name, "the acknowledgments", told)
        ahead = cases.ahead_of_source(run)
        assert ahead is not None and ahead < 0.5, (name, "the run played ahead of the source by", ahead)
        after = cases.ahead_of_source(run, run.taken[6][1])
        assert after is not None and after < 0.5, (
            name, "behind the resume the run played ahead of the source by", after)
        assert len(stretches[0]) >= 120, (name, "the run did not go on", len(stretches[0]))
        draws = cases.draws_of(run)
        assert set(draws) == {"stitched"} and draws["stitched"][0] > 0, (name, "the draws", draws)
        changed = case.close()
        print(json.dumps(dict(case=name, role=context.role, exit=run.code, pairs=len(stretches[0]),
                              ahead=round(ahead, 3), ahead_behind_the_resume=round(after, 3), draws=draws,
                              changed=changed)), flush=True)
    except BaseException:
        cases.printed_on_failure(run)
        raise


def pause_case(context, name):
    """The process's pause under the monitor, not paced, with the recorded sound.

    The run is paused as its desktop pauses it, stands still for a second and goes on, and is stopped ten
    pairs later. Held: the pause and the resume are acknowledged, the pause within the time a desktop waits
    for it; no pair is reported while the run stands; the picture the paused window shows is one picture:
    two captures of it, a moment apart, are the same image under the same identity; the run goes on.
    """
    cases, base, said = preview(), commands(), context.preview
    case, pace = stitched_case(base)(context, name), context.pace
    first = said["first"]
    pictures = context.directory / (name + "-" + context.role + "-captures")
    pictures.mkdir()
    paused = [Answered("stitched", pictures / ("paused-%d.png" % number)) for number in range(2)]

    def capture(number):
        return "@capture-preview-frame stitched %s\n@reset-progress-rate %d" % (paused[number].path, 101 + number)

    steps = [(cases.ready("stitched", first), None), (base.More(20), "@process-pause 9"),
             (base.prepared(9), base.stand_still(1)), (base.After(pace.quiet), capture(0)),
             ("HSTREAM_PROGRESS status=reset generation=101 ", None), (base.After(0.5), capture(1)),
             ("HSTREAM_PROGRESS status=reset generation=102 ", "@process-resume 9"), (base.resumed(9), None),
             (base.More(10), "q")]
    run = case.launch(case.line("RENDER", "-t=60", WINDOWS, *budget(), "--ui-preview-active=stitched", cases.SOUND),
                      steps, env=cases.preview_environment(case))
    try:
        stretches = held(case, run, len(steps))
        told = base.acknowledgments(run)
        assert told == [base.prepared(9), base.resumed(9)], (name, "the acknowledgments", told)
        case.quiet(run, 2, 7)
        after = round(run.taken[2][0] - run.taken[1][0], 3)
        assert after < pace.acknowledge, (name, "the pause was acknowledged late", after)
        # The two captures: each has its identity, and the two are one picture.
        for found in paused:
            found.read(run)
        for found in paused:
            assert found.refused is None and found.request == first and found.path.stat().st_size > 0, (
                name, "a paused capture", vars(found))
        assert paused[0].time == paused[1].time and paused[0].path.read_bytes() == paused[1].path.read_bytes(), (
            name, "a paused run changed its picture", paused[0].time, paused[1].time)
        assert len(stretches[0]) >= run.taken[7][2] + 10, (name, "the run did not go on", len(stretches[0]))
        draws = cases.draws_of(run)
        assert set(draws) == {"stitched", "source0", "source1"} and draws["stitched"][0] > 0, (name, "the draws", draws)
        changed = case.close()
        print(json.dumps(dict(case=name, role=context.role, exit=run.code, pairs=len(stretches[0]),
                              acknowledged_after=after, paused_picture_ns=paused[0].time, draws=draws,
                              changed=changed)), flush=True)
    except BaseException:
        cases.printed_on_failure(run)
        raise


def key_pause_paced_case(context, name):
    """The key `p` under the monitor at normal speed with the recorded sound: the stage's one output.

    The application takes its pipeline to PAUSED at `p` and plays again at `r`, and the monitor follows the
    pipeline: no pair is reported while the pipeline waits, the run goes on at `r`, and from there it plays no
    faster than its source. A monitor that was not paused with its pipeline lets its clock and its sound's
    device run on with nothing to show; it then finds every picture late and shows each as it comes, so the
    run plays the time it waited again in a moment. The launcher has no such keys: it says so and plays on,
    at the source's pace throughout.
    """
    cases, base = preview(), commands()
    case, pace = stitched_case(base)(context, name), context.pace
    key = context.answers["key"]
    if key is None:
        steps = [(60, "p"), (base.After(pace.settle), None), (base.After(pace.key_quiet), "r"),
                 (base.More(150), "q")]
    else:
        steps = [(60, "p"), (key, None), (base.More(150), "q")]
    run = case.launch(case.line("RENDER", "-t=20", "--ui-preview-windows=stitched:1002", "--ui-preview-active=stitched",
                                *budget(), "--render-realtime", cases.SOUND), steps,
                      env=cases.preview_environment(case))
    try:
        stretches = held(case, run, len(steps))
        text = base.text_of(run)
        waited = None
        if key is None:
            case.quiet(run, 1, 2)
            assert base.REFUSED_COMMAND not in text, (name, "the key was refused")
            waited = round(run.taken[2][0] - run.taken[0][0], 3)
        assert "refused resume" not in text, (name, "the sound's device refused the resume")
        ahead = cases.ahead_of_source(run, run.taken[-2][1])
        assert ahead is not None and ahead < 0.5, (name, "the run played ahead of the source by", ahead)
        assert len(stretches[0]) >= 210, (name, "the run did not go on", len(stretches[0]))
        draws = cases.draws_of(run)
        assert set(draws) == {"stitched"} and draws["stitched"][0] > 0, (name, "the draws", draws)
        changed = case.close()
        print(json.dumps(dict(case=name, role=context.role, exit=run.code, pairs=len(stretches[0]), waited=waited,
                              ahead=round(ahead, 3), draws=draws, changed=changed)), flush=True)
    except BaseException:
        cases.printed_on_failure(run)
        raise


def key_pause_at_end_case(context, name):
    """The keys `p` and `r` between two branches' ends on the stitched line: the monitor with the sink that
    discards beside it.

    The pause cases' and the preview cases' case of this name, for the stage whose stream is the panorama
    (AmdPauseCommandCases.py, whose readings of the bin's lines this one shares). A first launch under the
    monitor, as a desktop's child, says the recording's length and is told to end; the launch then starts
    `tail` seconds before the recording's end with no bound, since only a run that plays to the recording's
    own end reads its keys until its pipeline's end has come. The sink that discards ends when the stream's
    end reaches it, and the monitor's channel only when its output has drawn to its end, which is later; a
    key is taken up to 40 ms after it is sent, between the two ends or behind both.

    The application is given the key `p` when its sinks' bin is first given a branch's end, which GStreamer's
    own log of the bin says, and `r` after `key_quiet`: the bin forgets the end it was given and is given it
    again when the pipeline plays, and the run ends by the stream's end with every pair to the recording's
    end, its last record, and a monitor that drew and was never cleared. A launch whose keys came too late
    is played again, `tries` times in all, and one of them has to have them between two ends. The launcher
    plays the monitor alone on this line and has no such keys: it is given them at its last pair, says of
    each one it still reads that it has no such command, and ends as it does without them.

    A stand-in's launch is read in step (AmdPauseCommandCases.py, play): its two ends stand apart until the
    key that the first of them is answered with is in.
    """
    cases, base = preview(), commands()
    case, pace = stitched_case(base)(context, name), context.pace
    application = context.answers["key"] is None
    runs = []
    try:
        known = lambda line: line.startswith("HSTREAM_PROGRESS processed_ns=") and " total_ns=unknown" not in line
        run = case.launch(case.line("RENDER", *budget(), cases.SOUND), [(known, "q")],
                          env=cases.preview_environment(case, {"HSTREAM_UI_PARENT_PID": str(os.getpid())}))
        runs.append(run)
        held(case, run, 1)
        total = next(word[9:] for word in next(line for _, line in run.log if known(line)).split()
                     if word.startswith("total_ns="))
        end = Decimal(context.start) + Decimal(int(total)) / 10**9
        start = str(end - Decimal(str(pace.tail)))
        given, tries = [], pace.tries if application else 1
        for attempt in range(1, tries + 1):
            if application:
                steps = [(lambda line: (base.bin_says(line) or ("",))[0] == "end", "p"),
                         (base.After(pace.key_quiet), "r"), (base.After(pace.end_wait), "q")]
            else:
                steps = [(base.last_pair(end, context.period), "p"), (base.After(pace.key_quiet), "r")]
            run = case.launch(case.line("RENDER,FAKE", *budget(), cases.SOUND, start=start), steps,
                              env=cases.preview_environment(case, base.BIN_LOG if application else None),
                              in_step=True)
            runs.append(run)
            text = base.text_of(run)
            assert not application or len(run.taken) < 3, (
                name, "the run did not end by the stream's end: it was told to end", text[-3000:])
            stretches = held(case, run, None, start=start)
            fit = (Fraction(end) * 10**9 - stretches[0][0]) / context.period
            assert abs(fit - len(stretches[0])) <= Fraction(1, 1000), (
                name, "the pairs to the recording's end", len(stretches[0]), float(fit))
            refused = text.count(base.REFUSED_COMMAND)
            assert refused <= (0 if application else len(run.taken)), (name, "the key was refused", refused)
            draws = cases.draws_of(run)
            assert set(draws) == {"stitched"} and draws["stitched"][0] > 0 and draws["stitched"][1] == 0, (
                name, "the monitor drew nothing or was cleared", draws)
            cases.drew_its_pairs(name, run, "stitched")
            given = base.forgotten_between(run)
            if given or not application:
                break
        assert given or not application, (
            name, "the keys did not fall between two ends in any of %d launches" % tries)
        changed = case.close()
        print(json.dumps(dict(case=name, role=context.role, end=str(end), frames=len(stretches[0]),
                              launches=attempt, keys=len(run.taken), refused=refused, forgotten=given, draws=draws,
                              changed=changed)), flush=True)
    except BaseException:
        for run in runs[-2:]:
            cases.printed_on_failure(run)
        raise


def discard_case(context, name):
    """The sink that discards beside the render sink.

    A quarter second to its own end, and a run that is stopped: twenty pairs in, the stop; the run holds the
    pairs before its stop and ends in order. In both the run reports every pair once, the monitor draws, and
    the last record has the pairs' number: the stream's end waited for the monitor.
    """
    cases, base = preview(), commands()
    case = stitched_case(base)(context, name)
    run = None
    try:
        run = case.launch(case.line("RENDER,FAKE", "-t=0.251", *budget(), cases.SOUND),
                          env=cases.preview_environment(case))
        stretches = held(case, run, 0, bounded=Fraction("0.251"))
        bounded = len(stretches[0])
        draws = cases.draws_of(run)
        assert set(draws) == {"stitched"} and draws["stitched"][0] > 0 and draws["stitched"][1] == 0, (
            name, "the monitor beside the sink that discards", draws)
        steps = [(20, "q")]
        run = case.launch(case.line("RENDER,FAKE", "-t=20", *budget(), cases.SOUND), steps,
                          env=cases.preview_environment(case))
        stretches = held(case, run, len(steps))
        assert len(stretches[0]) >= 20, (name, "ended before its stop", len(stretches[0]))
        last = max(moment for moment, line in run.log if line.startswith("HSTREAM_AMD_FRAME "))
        assert last < run.taken[0][0] + 5, (name, "not stopped", last, run.taken[0][0])
        changed = case.close()
        print(json.dumps(dict(case=name, role=context.role, exit=run.code, bounded=bounded, stopped=len(stretches[0]),
                              draws=draws, changed=changed)), flush=True)
    except BaseException:
        if run is not None:
            cases.printed_on_failure(run)
        raise


def desktop_seeks_case(context, name):
    """The commands of the desktop's seek check, on the stitched line.

    The desktop's check plays at normal speed with sound, asks the runner for each displayed frame with
    `@capture-preview-frame`, jumps ten seconds forward and back while the run plays, and during a pause keeps
    its jumps and sends them as one seek once the resume is acknowledged. This case sends those commands, in
    the desktop's words and order, to a stitched playback under the desktop's channels:

      two captures half a second apart; a jump of ten seconds forward (`@seek-relative`), its answer, and two
      captures; a jump back, its answer, and two captures; a pause of the process, a second during which
      the process is stopped, the resume, and then the two jumps of ten seconds that were kept, as one seek
      to a place twenty seconds on (`@seek`), its answer, and two captures; the stop.

    Held: every capture has a picture, under the request that showed the channel; the two captures of each
    place are of two pictures, the later one later on the monitor's timeline; a seek starts that timeline
    again, so a capture's time lies within the pairs its timeline has reported and those under way; the
    acknowledged position goes forward at the jump forward, back at the jump back, and the seek at the
    resume lands on the first pair at or after its place; the channel is ready again behind each seek; and
    within each timeline the run keeps the source's pace.

    The desktop's own line is not played: it names settings of the calibration the start-up of the one
    application does not open on a playback's line.
    """
    cases, base, said = preview(), commands(), context.preview
    case = stitched_case(base)(context, name)
    first = said["first"]
    jump = 10 * 10**9
    shown = cases.ready("stitched", first)
    run = None
    try:
        pictures = context.directory / (name + "-" + context.role + "-captures")
        pictures.mkdir()
        captures = [cases.Captured(name, "stitched", pictures / ("capture-%d.png" % number)) for number in range(8)]

        def capture(number):
            return "@capture-preview-frame stitched %s" % (pictures / ("capture-%d.png" % number))

        answers = [cases.Each(cases.sought(number), shown) for number in (1, 2, 4)]
        steps = [("HSTREAM_PREVIEW_RUNTIME status=ready channel=stitched generation=%d\n" % first, None),
                 (cases.answer("stitched", "activated", first) + "message=" + said["armed"] + "\n", None),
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
            return int(found.lines[cases.sought(found.number)].split("position_ns=", 1)[1].split()[0])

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
        run = case.launch(case.line("RENDER", "-t=120", WINDOWS, *budget(), "--ui-preview-active=stitched",
                                    "--render-realtime", cases.SOUND), steps, env=cases.preview_environment(case))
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
        # A seek starts the monitor's timeline again: a capture's time lies within the pairs its timeline had
        # reported when the capture was answered and those under way, of which a paced run has no more than
        # sixteen.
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
        assert 0 <= resumed_at - target[0] < context.period, (
            name, "the seek at the resume was acknowledged at another place", resumed_at, target)
        origin = Fraction(context.start) * 10**9
        assert 0 <= stretches[3][0] - (origin + target[0]) < context.period, (
            name, "the seek landed on another pair", stretches[3][0], float(origin + target[0]))
        ahead = cases.ahead_in_timelines(run)
        assert ahead is not None and ahead < 0.5, (name, "the run played ahead of the source by", ahead)
        # What a seek costs, said and not held: from the command to its answer, and to the new place's first
        # pair.
        costs = []
        for generation, sender in ((1, "@seek-relative %d 1" % jump), (2, "@seek-relative %d 2" % -jump),
                                   (4, kept_jumps)):
            # A step's command is sent at the moment the step is taken.
            step = next(index for index, (_, act) in enumerate(steps) if act is sender or act == sender)
            costs.append(seek_cost(run, run.taken[step][0], generation))
        changed = case.close()
        print(json.dumps(dict(case=name, role=context.role, exit=run.code,
                              pairs=[len(times_) for times_ in stretches], capture_times=times,
                              positions=[forward, back, resumed_at], ahead=round(ahead, 3), seeks=costs,
                              changed=changed)), flush=True)
    except BaseException:
        if run is not None:
            cases.printed_on_failure(run)
        raise


def rink_map_case(context, name):
    """The desktop's Rink checkbox on the stitched line.

    The desktop asks for its rink map in the launch's environment (HSTREAM_UI_PREVIEW_RINK_MAP=1, with the
    run's number, the map's size and its place). A launch that only stitches has no Program and no tracked
    panorama to draw the map on, and its monitor draws none. So the line is played twice under the desktop's
    channels, with the variables and without them: each run shows its monitor, is stopped ten pairs after its
    first picture and ends in order, and neither says a word of a rink map: no record of the map's
    preparation (`HSTREAM_RINK_MAP status=...`) and none of a picture's (`HSTREAM_RINK_MAP_FRAME`). The
    monitor's answers and the size of its picture are the same in both.
    """
    cases, base, harness = preview(), commands(), lifecycle()
    said = context.preview
    case = stitched_case(base)(context, name)
    first = said["first"]
    asked = {"HSTREAM_UI_PREVIEW_RINK_MAP": "1", "HSTREAM_UI_PREVIEW_RINK_MAP_RUN": "7",
             "HSTREAM_UI_PREVIEW_RINK_MAP_SIZE": "compact", "HSTREAM_UI_PREVIEW_RINK_MAP_POSITION": "upper-right"}
    run = None
    try:
        found = []
        for more in (asked, None):
            script = cases.Script()
            script.wait("HSTREAM_PREVIEW_RUNTIME status=ready channel=stitched generation=%d\n" % first)
            script.wait(cases.answer("stitched", "activated", first) + "message=" + said["armed"] + "\n")
            script.wait(cases.ready("stitched", first))
            script.pairs(10, then="q")
            run = case.launch(case.line("RENDER", "-t=20", WINDOWS, *budget(), "--ui-preview-active=stitched",
                                        cases.SOUND), script.steps, env=cases.preview_environment(case, more))
            stretches = held(case, run, len(script.steps))
            answered = cases.answers_of(run)
            assert answered == script.answers, (
                name, "the channels' answers are not the steps' own", answered, script.answers)
            maps = [line for _, line in run.log if "HSTREAM_RINK_MAP" in line]
            assert not maps, (name, "a word of a rink map", maps[:3])
            sizes, draws = cases.sizes_of(name, run), cases.draws_of(run)
            assert sizes.get("stitched") == harness.native_preview_size(context.reads.canvas()), (
                name, "the monitor's size", sizes)
            assert draws.get("stitched", (0, 0))[0] > 0, (name, "the monitor drew nothing", draws)
            found.append(dict(asked=more is not None, pairs=len(stretches[0]), size=sizes["stitched"],
                              draws=draws["stitched"]))
        assert found[0]["size"] == found[1]["size"], (name, "the monitor's picture with the map asked for", found)
        changed = case.close()
        print(json.dumps(dict(case=name, role=context.role, exit=run.code, runs=found, changed=changed)), flush=True)
    except BaseException:
        if run is not None:
            cases.printed_on_failure(run)
        raise


def seek_cost(run, sent, generation):
    """The seconds from a seek's command to its answer and to the first pair of the place it came to."""
    answer = next((moment for moment, line in run.log
                   if moment >= sent and line.startswith("HSTREAM_SEEK status=ok generation=%d " % generation)), None)
    first = next((moment for moment, line in run.log
                  if moment >= sent and line.startswith("HSTREAM_AMD_FRAME sequence=0 ")), None)
    return dict(answer_after=None if answer is None else round(answer - sent, 3),
                first_pair_after=None if first is None else round(first - sent, 3))


def play_case(context, name):
    if name == "stitched_window":
        window_case(context, name)
    elif name == "stitched_protocol":
        protocol_case(context, name)
    elif name == "stitched_realtime":
        realtime_case(context, name)
    elif name == "stitched_pause":
        pause_case(context, name)
    elif name == "stitched_key_pause_paced":
        key_pause_paced_case(context, name)
    elif name == "stitched_key_pause_at_end":
        key_pause_at_end_case(context, name)
    elif name == "stitched_discard":
        discard_case(context, name)
    elif name == "stitched_desktop_seeks":
        desktop_seeks_case(context, name)
    elif name == "stitched_rink_map":
        rink_map_case(context, name)
    else:
        raise AssertionError(("stitched preview", "no such case", name))


def stitched_context(cli, application, game, start, directory, rate=None, patience=600, reads=None,
                     in_step=False):
    """What the cases are played with: the preview cases' context, with what each program says of this stage
    and how the second camera's picture is read. `in_step` is a stand-in's test's: its launches may be read
    in step (AmdPauseCommandCases.py, play)."""
    cases, harness = preview(), lifecycle()
    context = cases.preview_context(cli, application, game, start, directory, rate=rate, patience=patience,
                                    reads=reads, in_step=in_step)
    context.stitched = ANSWERS[context.role]
    if not hasattr(context.reads, "second_camera"):
        theirs = context.reads
        context.reads = Reads(canvas=theirs.canvas, camera=theirs.camera,
                              second_camera=lambda: harness.camera_picture(game, "right"), sound=theirs.sound,
                              mapping=theirs.mapping, packets=theirs.packets)
    return context


def main(arguments):
    if not arguments:
        print(__doc__, file=sys.stderr)
        return 2
    cli, rest = os.path.abspath(arguments[0]), arguments[1:]
    application = "--one" in rest
    names = [word for word in rest if word != "--one"] or CASES
    game = os.environ["HSTREAM_AMD_TEST_GAME_ID"]
    start = os.environ["HSTREAM_AMD_TEST_START_SECONDS"]
    with tempfile.TemporaryDirectory(prefix="amd-stitched-preview-") as directory:
        context = stitched_context(cli, application, game, start, directory)
        for name in names:
            play_case(context, name)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
