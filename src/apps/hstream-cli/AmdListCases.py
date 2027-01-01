#!/usr/bin/env python3
"""The stop, clip and output cases of the AMD lifecycle lists, for the AMD launcher and for the one application.

    AmdListCases.py CLI [--one] [--outputs] [--finalizer=PATH] [CASE...]

CLI is the program under test: the AMD launcher (`hstream-cli` of a ROCm build), asked for the shared graph by
HSTREAM_AMD_PROGRAM_RUNNER as the desktop's case asks it, or, with `--one`, the one application
(`hstream-cli-one`), which plays that graph and is asked nothing. The cases are the lifecycle harness's
(AmdProgramLifecycleTest.py, its two lists) that no other file plays by a program's role, each as a function of
a program and its role.

A start that names no case plays the stops and the clips: an archive of one pair (`limit_one`); an archive's
run stopped by `q` at its first pair and at its twentieth and by an interrupt (`quit_one`, `desktop_quit`,
`sigint`); a paused run whose input ends (`paused_eof`); a run that is terminated, and one that is stopped,
terminated, interrupted and continued (`sigterm`, `abort_then_stop`); and the six clips: one that ends at its
boundary, with its start and its file named by options and by a settings overlay, one that is stopped, one
that ends at the recording's end, one whose stop is in the launch's input, and one that is terminated while
its outputs are finished (`clip_boundary`, `clip_settings_overlay`, `clip_interrupted`, `clip_source_eos`,
`clip_queued_quit`, `clip_drain_abort`).

With `--outputs` it plays what a run writes, which has rules of its own in the build file so that each set
stands inside its rule's time: three archives of named sizes and codecs (`archive_codecs`), the same
terminated (`archives_abort`), an archive's run that is sent the desktop's commands (`archive_controls`), an
archive's run to the recording's end (`source_eos`), an archive without sound (`video_only`), the stitched archive
beside Program's, alone and terminated (`stitched`, `stitched_only`, `stitched_abort`), and one the lists have
not: a managed run that an interrupt stops (`managed_sigint`), whose program is sent the interrupt under the
finalizer, and then whose finalizer is. `--finalizer=PATH` is `hstream-finalize`, for that case.

What both programs are held to alike is written once. Where the answer is the launcher's own, the case names
what each program says (ANSWERS): those are the differences between the two, and nothing else is. A
termination is where they differ most: the launcher takes the signal, says that it is cancelled, ends with
status 143 and leaves nothing under an archive's name and no claim; the one application has no handler for
the signal in a playing stage and dies by it, with each archive's file as far as it was written and its claim
left on the game, by which the next launch of the game is refused (docs/ownership-recovery.md). `sigterm`
makes that next launch, once.

Every case plays a private copy of the game, writes into a directory of its own and is given a working
output root of its own, and says what its launches left in each. A case that leaves its copy claimed removes
the copy with the claim. A start plays every case it was asked for, whatever the one before it came to: a
case that is refused says so in a line of its own, and the start then ends with status 1.

It needs HSTREAM_AMD_TEST_GAME_ID and HSTREAM_AMD_TEST_START_SECONDS for a saved, unrotated, calibrated game
under HM_GAME_DIR with at least twenty-one seconds of recording behind the start, ffprobe and ffmpeg, and
PyYAML. The model cache is HSTREAM_AMD_TEST_MODEL_CACHE where that is set, so that a second run compiles
nothing. With HSTREAM_AMD_TEST_LOGS, a directory, what each launch printed is kept there, a file a launch.

amd_list_case_test plays every case against a stand-in program (AmdListStandIn.py): no GPU.
"""

from collections import namedtuple
from decimal import Decimal
from fractions import Fraction
import importlib.util
import json
import math
import os
from pathlib import Path
import re
import shutil
import signal
import sys
import tempfile
import threading
import time
import uuid


def module(name):
    """A file beside this one, loaded once: the lifecycle harness (AmdProgramLifecycleTest.py), whose readers
    the cases share, and the pause cases (AmdPauseCommandCases.py), whose reader of a launch they use."""
    if name not in module.loaded:
        spec = importlib.util.spec_from_file_location(name, Path(__file__).with_name(name + ".py"))
        module.loaded[name] = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module.loaded[name])
    return module.loaded[name]


module.loaded = {}


def lifecycle():
    return module("AmdProgramLifecycleTest")


def launches():
    return module("AmdPauseCommandCases")


CASES = ["limit_one", "quit_one", "desktop_quit", "sigint", "paused_eof", "sigterm", "abort_then_stop",
         "clip_boundary", "clip_settings_overlay", "clip_interrupted", "clip_source_eos", "clip_queued_quit",
         "clip_drain_abort"]

# What a run writes, which a start plays with `--outputs` where it names no case.
OUTPUT_CASES = ["archive_codecs", "archives_abort", "archive_controls", "source_eos", "video_only", "stitched",
                "stitched_only", "stitched_abort", "managed_sigint"]

# How long a case waits where it waits: `quiet` is how long a paused run whose input has ended is watched for
# a pair it must not report and for an end it must not take; `end_wait` how long a run may take to end by
# itself where its program ends it (the launcher behind its input's end), after which it is told to end,
# which fails its case; `patience` how long a launch may take before it is killed and its case fails.
Pace = namedtuple("Pace", "quiet end_wait patience")
PACE = Pace(quiet=2.0, end_wait=30.0, patience=600)

# The archives a line may name: each kind's sink, the option that names its file, and its codec.
ARCHIVES = {
    "program": ("ENCODE_FILE", "video_out.output_video_path", "hevc"),
    "program-4k": ("ENCODE_PROGRAM_4K_FILE", "pipeline.sink6.output-file", "hevc"),
    "program-mobile": ("ENCODE_PROGRAM_MOBILE_FILE", "pipeline.sink7.output-file", "h264"),
    "stitched": ("ENCODE_STITCHED_FILE", "pipeline.sink5.output-file", "hevc"),
}
# The stitched archive's scaling filter, which a launch of the launcher's standard program has to name.
STITCHED_FILTER = "--options=pipeline.sink5.interpolation-method=default"
# The sizes the three-archive cases name: Program as named, the 4K copy inside 3840x2160, and the mobile copy
# inside its bound. Program is larger than both copies, so a copy that stands in for it cannot pass; the two
# copies are one size, and their codecs tell them apart.
NAMED_SIZES = {"program": (4096, 2304), "program-4k": (3840, 2160), "program-mobile": (3840, 2160)}
NAMED_SIZE_WORDS = ["--options=runtime.amd.output.width=%d,runtime.amd.output.height=%d" % NAMED_SIZES["program"],
                    "--options=video_out.program_mobile.max_width=%d,video_out.program_mobile.max_height=%d"
                    % NAMED_SIZES["program-mobile"]]

# What each program says where the answer is the launcher's own.
#   records       a playback record a pair, with the launcher's fields in their order; the application prints
#                 its records an interval, and only as a desktop's child or under a browser: none in a
#                 launch of these cases but the one that asks the recording's length
#   word          the word of a run that ended in order: the application's own, said once, before its last
#                 record; the launcher has none
#   beside        what a program leaves beside an archive it was told to write, by the ending of its name:
#                 the application's configurator keeps its lock's file there, as on NVIDIA
#   terminated    a run that is terminated while it writes: the launcher takes the signal, says that it is
#                 cancelled (a line that begins with `words`), ends with status 143 and leaves nothing under
#                 an archive's name and no claim on the game; the application has no handler for the signal
#                 in a playing stage: the process dies by it and says nothing, each archive's file stands as
#                 far as it was written, and its claim is left
#   later         the next launch of a game whose run was terminated: the launcher's game is free, and the
#                 launch plays; the application's claim refuses it, with these words in a line and this
#                 status, nothing played and the claim as it was
#   eof_paused    the input ends while the run is paused: the launcher cancels the run, with this line and
#                 this status, and nothing stands under the archive's name; to the application the input's
#                 end is nothing (None): it reports no pair and does not end while the case watches it,
#                 which is `Pace.quiet` seconds, and is then interrupted
#   queued_stop   a stop that is in the input when an archive's run is launched: the launcher reads its
#                 input before it plays a pair and cancels the run, with this line and this status, no pair
#                 and no archive; the application reads its input once its graph plays, and ends in order
#                 behind the pairs it has played, one at least, with its own word and an archive of them
#   archive_seek  the answer of a seek in a run that writes an archive
#   no_channel    what a selection of Program's channel is answered where the launch has no preview: the
#                 launcher's record, the application's line of its log
#   end_jump      whether a jump to the recording's end that is in the input at the launch is carried out
#                 there, so that the run ends with no pair: the launcher's own; the application reads its
#                 input once its graph plays and takes no seek to the recording's end (the seek cases)
#   unfiltered    a stitched sink that names no scaling filter: the launcher refuses the launch, with these
#                 words in a line and this status, before anything is written; the application takes the
#                 sink as its parse leaves it, with the default filter, and plays (None)
#   panorama      whether a launch with the stitched archive says the panorama's size and the size it is
#                 encoded at in a record of their own (`HSTREAM_AMD_PANORAMA`): the launcher's; the
#                 application's stitched archive says its size in its archive's record alone
#   interrupted_run  a managed run whose program is interrupted: the launcher completes the run, and the
#                 finalizer publishes its archive, with this state in the run's receipt; the application
#                 completes it as failed, the state its manifest keeps, with its archive whole in the
#                 working directory, and the finalizer publishes nothing and ends with these words and
#                 this status
CANCELLED = "hstream-cli: CANCELLED: "
SUCCESSFUL = "App run successful"
OWNED = "wait for confirmed completion or cancellation cleanup"
NOT_COMPLETED = "hstream-finalize: Encoding did not complete; working data retained at "
ANSWERS = {
    "launcher": dict(
        records="pair", word=None, beside=(),
        terminated=dict(code=128 + signal.SIGTERM, words=CANCELLED, archives=False, claimed=False),
        later=dict(code=0, words=None),
        eof_paused=dict(code=1, words=CANCELLED + "Runtime input closed while Program was paused\n"),
        queued_stop=dict(code=128 + signal.SIGINT, plays=False,
                         words=CANCELLED + "Program stopped before its first completed frame\n"),
        archive_seek="HSTREAM_SEEK status=failed generation=%d reason=local-render-required\n",
        no_channel="HSTREAM_PREVIEW channel=program status=unavailable generation=%d message=Desktop preview "
                   "windows were not configured\n",
        end_jump=True,
        unfiltered=dict(code=1, words="The stitched archive needs a scaling filter: "
                                      "pipeline.sink5.interpolation-method"),
        panorama=True,
        interrupted_run=dict(code=0, state="complete", published=True, words=None)),
    "one": dict(
        records="none", word=SUCCESSFUL, beside=(".hstream-lock",),
        terminated=dict(code=-signal.SIGTERM, words=None, archives=True, claimed=True),
        later=dict(code=9, words=OWNED),
        eof_paused=None,
        queued_stop=dict(code=0, plays=True, words=SUCCESSFUL + "\n"),
        archive_seek="HSTREAM_SEEK status=rejected generation=%d reason=nonlocal-output-active\n",
        no_channel="runtime preview activation failed: GPU-native UI previews are not configured\n",
        end_jump=False,
        unfiltered=None,
        panorama=False,
        interrupted_run=dict(code=1, state="failed", published=False, words=NOT_COMPLETED)),
}

# How a run's files are read, where a stand-in's test gives readers of its own: an archive, which holds this
# many pictures with the cameras' sound or without and is whole (its video stream, as ffprobe states it); a
# copy against the archive it shows, picture for picture; the mean level of an archive's first picture and
# how far it spreads; the stitched canvas of the game's saved calibration; and a published archive's pictures.
Reads = namedtuple("Reads", "clip same levels canvas pictures")

# The lines a run's account quotes: its last records and its program's own words for how it ended.
END_WORDS = ("HSTREAM_AMD_COMPLETE ", "HSTREAM_CLIP_RESULT ", "hstream-cli: ", "hstream-finalize: ", SUCCESSFUL)


def text_of(run):
    return "".join(line for _, line in run.log)


def interrupt(process, _):
    """A step's act: the run is interrupted, as its desktop interrupts it."""
    process.send_signal(signal.SIGINT)


def terminate(process, _):
    """A step's act: the run is terminated."""
    process.send_signal(signal.SIGTERM)


def stop_terminate_interrupt(process, _):
    """A step's act: the process is stopped, then terminated and interrupted while it stands, and continued:
    both signals are pending when it goes on."""
    process.send_signal(signal.SIGSTOP)
    os.waitpid(process.pid, os.WUNTRACED)
    process.send_signal(signal.SIGTERM)
    process.send_signal(signal.SIGINT)
    process.send_signal(signal.SIGCONT)


def end_of_input(process, _):
    """A step's act: the run's input ends."""
    process.stdin.close()


def real_reads(game):
    """The harness's own readers of a run's files."""
    harness = lifecycle()
    return Reads(clip=harness.verify_clip, same=harness.same_picture, levels=harness.picture_levels,
                 canvas=lambda: harness.saved_canvas(game),
                 pictures=lambda path: int(harness.video_stream(path)["nb_frames"]))


class Context:
    """What the cases are played with: the program and its role, the game, where to write, the finalizer, and
    how a run's files are read. A stand-in's test gives its own readers, rate and pace, and says with
    `in_step` that its launches may be read in step (AmdPauseCommandCases.py, play); a program's context never
    says so."""

    def __init__(self, cli, application, game, start, directory, finalizer=None, rate=None, pace=PACE, reads=None,
                 in_step=False):
        harness = lifecycle()
        self.cli, self.application, self.finalizer, self.in_step = cli, application, finalizer, in_step
        self.role = "one" if application else "launcher"
        self.answers = ANSWERS[self.role]
        self.game, self.start, self.directory = game, start, Path(directory)
        self.rate = harness.recording_rate(game) if rate is None else rate
        self.period = Fraction(10**9) / self.rate
        self.pace = pace
        self.reads = reads or real_reads(game)
        self.cache = harness.program_fake_cache(self.directory)
        # The recording's synchronized end, once a case has asked it.
        self.end = None


class Case:
    """One case's private copy of the game, the directory its launches write into, the working output root
    they are given, and the launches made on them."""

    def __init__(self, context, name):
        harness = lifecycle()
        self.context, self.name = context, name
        tag = name + "-" + context.role
        self.root = harness.private_game(context.game, context.directory / tag)
        self.game = self.root / context.game
        self.out = context.directory / (tag + "-out")
        self.out.mkdir()
        self.work = context.directory / (tag + "-work")
        self.before = harness.saved_state(self.root, context.game)
        self.kept = 0
        # Every archive a launch of the case was told to write.
        self.named = []

    def line(self, sinks, *more, start=True, cli=None):
        """A launch's line: at the cases' start, at another one where `start` names it, or at none."""
        context = self.context
        place = context.start if start is True else start
        return [cli or context.cli, "-g", context.game, "--enable-sources=URI-MULTIPLE", "--enable-sinks=" + sinks,
                *(["--start-time=" + place] if place else []), lifecycle().PROGRAM_FAKE_DETECTOR,
                "--options=runtime.amd.model_cache.directory=" + str(context.cache), *more]

    def archives(self, kinds, tag="", filtered=True):
        """A line's archives: its sinks, the words that name each one's file in the case's own directory, with
        the stitched archive's scaling filter unless the launch is to name none, and the files by kind."""
        paths = {kind: self.out / ("%s%s-%s.mp4" % (self.name, tag, kind)) for kind in kinds}
        words = ["--options=%s=%s" % (ARCHIVES[kind][1], path) for kind, path in paths.items()]
        if "stitched" in kinds and filtered:
            words.append(STITCHED_FILTER)
        self.named += list(paths.values())
        return ",".join(ARCHIVES[kind][0] for kind in kinds), words, paths

    def environment(self, more=None):
        env = lifecycle().clean_environment()
        env["HM_GAME_DIR"] = str(self.root)
        env["HM_OUTPUT_WORK_DIR"] = str(self.work)
        # The launcher is asked for the shared graph, which is the graph the one application plays; the
        # application has that graph alone and is asked nothing.
        env.pop("HSTREAM_AMD_PROGRAM_RUNNER", None)
        if not self.context.application:
            env["HSTREAM_AMD_PROGRAM_RUNNER"] = "streaming"
        env.update(more or {})
        return env

    def launch(self, args, steps=(), first=None, env=None, in_step=False):
        """A launch of the case. With `in_step` the case allows a stand-in's launch to be read in step, which
        it is where the context is a stand-in's test's; a program's launch is played as it was."""
        run = launches().play(args, env or self.environment(), steps, self.context.pace.patience, first,
                              in_step and self.context.in_step)
        self.keep(text_of(run))
        return run

    def keep(self, text):
        """What a launch printed, kept where HSTREAM_AMD_TEST_LOGS names a directory."""
        logs = os.environ.get("HSTREAM_AMD_TEST_LOGS")
        if logs:
            self.kept += 1
            Path(logs, "%s-%s-%d.log" % (self.name, self.context.role, self.kept)).write_text(text)

    def claimed(self):
        return (self.game / "_hockeymon" / "game-operation.yaml").exists()

    def pairs(self, run):
        """The pairs a launch reported, each one's place and time: they count from nought with no gap."""
        records = [dict(word.split("=", 1) for word in line.split()[1:]) for _, line in run.log
                   if line.startswith("HSTREAM_AMD_FRAME ")]
        frames = [(int(record["sequence"]), int(record["time-ns"])) for record in records]
        assert [sequence for sequence, _ in frames] == list(range(len(frames))), (
            self.name, "the pairs do not count from nought", frames[:5], text_of(run)[-2000:])
        return frames

    def records(self, run, pairs):
        """The playback records of a launch that is no desktop's child and under no browser, by its program's
        own answer: the launcher prints one a pair, each with its fields in their order; the application
        prints none."""
        harness, name = lifecycle(), self.name
        progress = [dict(word.split("=", 1) for word in line.split()[1:]) for _, line in run.log
                    if line.startswith("HSTREAM_PROGRESS processed_ns=")]
        expected = pairs if self.context.answers["records"] == "pair" else 0
        assert len(progress) == expected, (name, "the playback records", len(progress), expected)
        for record in progress:
            assert list(record) == harness.PROGRESS_FIELDS, (name, "a playback record's fields", list(record))
            assert (record["stage"], record["instance"], record["instances"]) == ("0", "aggregate", "1"), (
                name, "a playback record", record)
        return progress

    def word(self, lines):
        """The word of a run that ended in order, in the run's lines (ANSWERS, word): the application says
        its own once, before its last record; the launcher has no such word."""
        name, said = self.name, [index for index, line in enumerate(lines) if line.strip() == SUCCESSFUL]
        if self.context.answers["word"] is None:
            assert not said, (name, "the launcher said the application's word", len(said))
            return
        record = [index for index, line in enumerate(lines) if line.startswith("HSTREAM_AMD_COMPLETE ")]
        assert len(said) == 1 and record and said[0] < record[0], (
            name, "the application's word and its last record", said, record)

    def held(self, run, bounded=None, steps=None, start=None, child=False):
        """What every launch that ends in order is held to. Returns its pairs' times. `start` is the launch's
        own start where it is not the cases'; `child` says that the launch was made as a desktop's child,
        whose playback records are another matter."""
        context, name = self.context, self.name
        start = context.start if start is None else start
        text = text_of(run)
        tail = text[-3000:]
        # (1) The status, no error of the graph, and a kernel cache MIOpen could keep.
        assert run.code == 0, (name, "the status", run.code, tail)
        assert "ERROR from" not in text and "Internal data stream error" not in text, (name, "an error", tail)
        assert "MIOpen Error" not in text, (name, "MIOpen could not keep its kernels", tail)
        # (2) Every step of the case was taken.
        assert steps is None or len(run.taken) == steps, (
            name, "the run stopped answering at step", len(run.taken), tail)
        # (3) The frame records count from nought with no gap, and one last record has their number; the
        # application's word stands before it.
        frames = self.pairs(run)
        assert frames, (name, "no pair", tail)
        complete = [line.strip() for _, line in run.log if line.startswith("HSTREAM_AMD_COMPLETE ")]
        assert len(complete) == 1 and re.fullmatch(
            r"HSTREAM_AMD_COMPLETE frames=%d track-observations=\d+" % len(frames), complete[0]), (
                name, "the last record", complete, len(frames), tail)
        self.word([line for _, line in run.log])
        # (4) The first pair lies at or after the start and less than one period after it, and each pair one
        # period after the one before it: both programs play the same pairs.
        times = [moment for _, moment in frames]
        assert 0 <= times[0] - Fraction(start) * 10**9 < context.period, (name, "the first pair", times[0], start)
        for index, moment in enumerate(times):
            assert abs(moment - (times[0] + index * context.period)) <= 1000, (
                name, "a pair is not one period after the one before it", index, moment, times[0])
        # (5) A bounded run holds the pairs whose time from the first is less than its length.
        if bounded is not None:
            assert len(frames) == math.ceil(bounded * context.rate), (
                name, "the bounded run's pairs", len(frames), bounded, context.rate)
        # (6) The game is not claimed any more, and no process of the launch is left.
        assert not self.claimed(), (name, "claimed")
        assert not run.left, (name, "a process is left", run.left)
        # (7) No launch of these cases names a telemetry directory: none records.
        assert not any(line.startswith("HSTREAM_TELEMETRY ") for _, line in run.log), (name, "recorded telemetry")
        # (8) The playback records, by the program's own answer.
        if not child:
            self.records(run, len(frames))
        return times

    def announced(self, run, paths, sizes=None):
        """What a run said it writes: each archive once, with its kind, its file and its codec, and its size,
        which is the one the launch names where it names one. Returns each kind's size."""
        name = self.name
        said = lifecycle().announced_archives([line for _, line in run.log])
        files = {kind: (os.path.realpath(values[0]), values[1]) for kind, values in said.items()}
        expected = {kind: (os.path.realpath(path), ARCHIVES[kind][2]) for kind, path in paths.items()}
        assert files == expected, (name, "the archives the run announced", files, expected)
        assert all(values[2] for values in said.values()), (name, "an archive announced without its size", said)
        found = {kind: values[2] for kind, values in said.items()}
        assert sizes is None or found == sizes, (name, "the archives' sizes", found, sizes)
        return found

    def written(self, run, paths, frames, audio=True, sizes=None, ten_bit=False):
        """What a run that ended in order wrote: each archive announced, and read back whole with as many
        pictures as the run reported pairs, with the cameras' sound or without, in its codec and at its
        announced size; with `ten_bit`, an HEVC archive in ten bits. Returns each kind's size and the
        Program archive's video stream."""
        name, reads = self.name, self.context.reads
        found = self.announced(run, paths, sizes)
        streams = {}
        for kind, path in paths.items():
            assert path.exists(), (name, "no archive under its name", kind, str(path))
            video = streams[kind] = reads.clip(path, frames, audio)
            assert video["codec_name"] == ARCHIVES[kind][2], (name, "the archive's codec", kind, video["codec_name"])
            assert (int(video["width"]), int(video["height"])) == found[kind], (
                name, "the archive's size", kind, video["width"], video["height"], found[kind])
            if ten_bit and ARCHIVES[kind][2] == "hevc":
                assert video["pix_fmt"] == "yuv420p10le", (name, "the archive's depth", kind, video["pix_fmt"])
        return found, streams

    def left(self):
        """What stands in the case's own directory and under its working output root: each file by its name
        with its size."""
        def listing(root):
            if not root.exists():
                return {}
            return {str(path.relative_to(root)): path.lstat().st_size
                    for path in sorted(root.rglob("*")) if not path.is_dir()}
        return listing(self.out), listing(self.work)

    def stands(self, written):
        """What the case's launches left where they wrote: the archives `written`, each of some bytes, and
        beside every archive a launch was told to write what its program leaves there (ANSWERS, beside); and
        nothing under the working output root, which no launch of these cases is told to write under."""
        name = self.name
        out, work = self.left()
        expected = {path.name for path in written} | {
            path.name + ending for path in self.named for ending in self.context.answers["beside"]}
        assert set(out) == expected, (name, "what stands at the destination", sorted(out), sorted(expected))
        empty = [path.name for path in written if not out[path.name]]
        assert not empty, (name, "an archive of no bytes", empty)
        assert not work, (name, "what is left in the working output", work)
        return out, work

    def account(self, run):
        """What a launch's line of the case's result says of how it ended: its status, its pairs, its last
        records and its program's own words, what stands at the destination and in the working output, and
        whether the game is claimed."""
        out, work = self.left()
        last = [line.strip() for _, line in run.log if line.startswith(END_WORDS)]
        return dict(exit=run.code, frames=len(self.pairs(run)), last=last, destination=out, work=work,
                    claimed=self.claimed())

    def close(self, claimed=False, also=()):
        """What the case's launches left in the game: what a playback writes, with what the case names
        `also` and a claim where one is `claimed`, and no artifact of the calibration among it. Then the
        copy and what the case wrote go."""
        harness, context = lifecycle(), self.context
        after = harness.saved_state(self.root, context.game)
        changed = sorted(path for path in set(self.before) | set(after) if self.before.get(path) != after.get(path))
        artifacts = [path for path in changed
                     if path.endswith((".pto", ".tif", ".png")) or path == "stitching_canvas_provenance"]
        assert not artifacts, (self.name, "an artifact of the calibration changed", artifacts)
        allowed = (["game-operation.yaml"] if claimed else []) + list(also)
        strangers = [path for path in harness.program_fake_strangers(changed, context.application)
                     if path not in allowed]
        assert not strangers, (self.name, "changed in the game", strangers)
        for directory in (self.root, self.out, self.work):
            shutil.rmtree(directory, ignore_errors=True)
        return changed


def said(case, told):
    """A case's result, one line: the case, the role, and how its launch ended."""
    print(json.dumps(dict(case=case.name, role=case.context.role, **told)), flush=True)


def clip_reasons(run):
    return [line.strip() for _, line in run.log if line.startswith("HSTREAM_CLIP_RESULT ")]


def recording_end(case):
    """The recording's synchronized end, in seconds: the cases' start and the length a run with no bound
    says in a playback record, after which the run is told to end. The application says its records as a
    desktop's child alone, so it is launched as this process's child with the desktop's variable. Asked once
    for all the cases of a start."""
    context = case.context
    if context.end is None:
        known = lambda line: line.startswith("HSTREAM_PROGRESS processed_ns=") and " total_ns=unknown" not in line
        child = context.answers["records"] != "pair"
        env = case.environment({"HSTREAM_UI_PARENT_PID": str(os.getpid())} if child else None)
        run = case.launch(case.line("FAKE"), [(known, "q")], env=env)
        try:
            case.held(run, steps=1, child=child)
        except BaseException:
            print(text_of(run), file=sys.stderr)
            raise
        record = next(line for _, line in run.log if known(line))
        total = next(word[9:] for word in record.split() if word.startswith("total_ns="))
        context.end = Decimal(context.start) + Decimal(int(total)) / 10**9
    return context.end


def to_the_end(case, run, end, tail_start):
    """A run that plays to the recording's end: its pairs from the first one at or after its start fill the
    time to that end, to a thousandth of a period."""
    times = case.held(run, start=tail_start)
    fit = (Fraction(end) * 10**9 - times[0]) / case.context.period
    assert abs(fit - len(times)) <= Fraction(1, 1000), (
        case.name, "the pairs to the recording's end", len(times), float(fit))
    return times


def limit_one_case(context, name):
    """An archive of one pair: a limit of a thousandth of a second holds the run's first pair and no other,
    and the archive is whole, with one picture and the cameras' sound of its length."""
    case = Case(context, name)
    sinks, words, paths = case.archives(["program"])
    run = case.launch(case.line(sinks, *words, "-t=0.001"))
    try:
        times = case.held(run, bounded=Fraction("0.001"))
        case.written(run, paths, len(times))
        case.stands(paths.values())
        told = case.account(run)
        said(case, dict(told, changed=case.close()))
    except BaseException:
        print(text_of(run), file=sys.stderr)
        raise


def stopped_case(context, name):
    """An archive's run of twenty seconds that is stopped: by `q` and its line's end once it has reported its
    first pair (`quit_one`) and its twentieth (`desktop_quit`), and by an interrupt at its twentieth
    (`sigint`). Either program ends in order: status 0, a last record, and an archive that is whole and holds
    as many pictures as the run reported pairs, which are fewer than the twenty seconds hold."""
    case = Case(context, name)
    at = 1 if name == "quit_one" else 20
    steps = [(at, interrupt if name == "sigint" else "q")]
    sinks, words, paths = case.archives(["program"])
    run = case.launch(case.line(sinks, *words, "-t=20"), steps)
    try:
        times = case.held(run, steps=len(steps))
        assert len(times) < math.ceil(20 * context.rate), (name, "the run did not end at its stop", len(times))
        case.written(run, paths, len(times))
        case.stands(paths.values())
        told = case.account(run)
        said(case, dict(told, changed=case.close()))
    except BaseException:
        print(text_of(run), file=sys.stderr)
        raise


def paused_eof_case(context, name):
    """The input ends while the run is paused. The run is paused at its twentieth pair as its desktop pauses
    it, and when it has said that it is prepared its input is closed.

    The launcher cancels such a run (ANSWERS, eof_paused): its line and its status, no last record, nothing
    under the archive's name and no claim. To the application the input's end is nothing: it reports no pair
    and does not end while it is watched, and is then interrupted, at which it ends as any run that is
    interrupted in a pause does, with status 0, a last record and an archive of the pairs it reported.
    """
    case, pace, answers = Case(context, name), context.pace, context.answers["eof_paused"]
    prepared = launches().prepared(9)
    sinks, words, paths = case.archives(["program"])
    # The launcher ends by itself; a run that has not ended by then is interrupted, which fails its case.
    watched = pace.end_wait if answers else pace.quiet
    steps = [(20, "@process-pause 9"), (prepared, end_of_input), (launches().After(watched), interrupt)]
    run = case.launch(case.line(sinks, *words, "-t=20"), steps)
    try:
        text = text_of(run)
        assert len(run.taken) >= 2, (name, "the run stopped answering at step", len(run.taken), text[-3000:])
        # No pair is reported between the acknowledgment and the run's end, or the interrupt.
        behind = run.log[run.taken[1][1]:run.taken[2][1] if len(run.taken) > 2 else None]
        between = [line for _, line in behind if line.startswith("HSTREAM_AMD_FRAME ")]
        assert not between, (name, "a pair was reported while the run was paused", len(between), between[:2])
        if answers:
            assert len(run.taken) == 2, (
                name, "the run did not end at its input's end: it was told to end", text[-3000:])
            assert run.code == answers["code"], (name, "the status of a paused run whose input ended", run.code)
            assert answers["words"] in [line for _, line in run.log], (
                name, "the words of a paused run whose input ended", text[-3000:])
            assert "MIOpen Error" not in text, (name, "MIOpen could not keep its kernels")
            assert not any(line.startswith("HSTREAM_AMD_COMPLETE ") for _, line in run.log), (name, "a last record")
            assert not case.claimed(), (name, "claimed")
            assert not run.left, (name, "a process is left", run.left)
            case.records(run, len(case.pairs(run)))
            case.stands([])
        else:
            assert len(run.taken) == 3, (name, "the run ended at its input's end", run.code, text[-3000:])
            times = case.held(run, steps=len(steps))
            assert len(times) < math.ceil(20 * context.rate), (name, "the run did not end at its interrupt", len(times))
            case.written(run, paths, len(times))
            case.stands(paths.values())
        told = case.account(run)
        said(case, dict(told, ended_by_itself=bool(answers), changed=case.close()))
    except BaseException:
        print(text_of(run), file=sys.stderr)
        raise


def terminated(case, run, paths, last=False):
    """What a run that is terminated while it writes is held to, by its program's own answer (ANSWERS,
    terminated): its status; what it says of the signal; no last record, but where `last` leaves that to
    the moment the signal came at; under each archive's name nothing, or the file as far as it was written,
    of some bytes; what stands beside the archives; the game's claim; no process left; and the launcher's
    playback records. Returns the pairs it reported until then."""
    name, answers = case.name, case.context.answers["terminated"]
    text = text_of(run)
    tail = text[-3000:]
    assert len(run.taken) == 1, (name, "the run ended before it was terminated", run.code, tail)
    assert run.code == answers["code"], (name, "the status of a terminated run", run.code, tail)
    assert "MIOpen Error" not in text, (name, "MIOpen could not keep its kernels", tail)
    cancelled = [line for _, line in run.log if line.startswith(CANCELLED)]
    assert bool(cancelled) == bool(answers["words"]), (name, "what a terminated run says of the signal", cancelled)
    if not last:
        assert not any(line.startswith("HSTREAM_AMD_COMPLETE ") for _, line in run.log), (
            name, "a terminated run said its last record", tail)
    frames = case.pairs(run)
    assert not run.left, (name, "a process is left", run.left)
    standing = [path for path in paths.values() if path.exists()]
    assert len(standing) == (len(paths) if answers["archives"] else 0), (
        name, "the archives' files after a termination", sorted(path.name for path in standing))
    case.stands(standing)
    assert case.claimed() == answers["claimed"], (name, "the game's claim after a termination", case.claimed())
    if case.context.answers["records"] == "pair":
        case.records(run, len(frames))
    return frames


def sigterm_case(context, name):
    """An archive's run of twenty seconds that is terminated at its twentieth pair, and then the next launch
    of the same game, once: Program into the sink that discards, a quarter of a second.

    What the termination leaves is each program's own (ANSWERS, terminated), and so is what the next launch
    is answered (ANSWERS, later): the launcher's game is free and the launch plays; the application's claim
    refuses it, as a game that is owned refuses every launch until the claim is reviewed or removed
    (docs/ownership-recovery.md), with nothing played and the claim as it was.
    """
    case, answers = Case(context, name), context.answers["later"]
    sinks, words, paths = case.archives(["program"])
    runs = [case.launch(case.line(sinks, *words, "-t=20"), [(20, terminate)])]
    try:
        terminated(case, runs[0], paths)
        told = case.account(runs[0])
        claim = case.game / "_hockeymon" / "game-operation.yaml"
        owner = claim.read_bytes() if claim.exists() else None
        runs.append(case.launch(case.line("FAKE", "-t=0.251")))
        text = text_of(runs[1])
        assert runs[1].code == answers["code"], (
            name, "the status of the next launch of a terminated game", runs[1].code, text[-3000:])
        if answers["words"]:
            assert any(answers["words"] in line for _, line in runs[1].log), (
                name, "the words of a launch of a game that is claimed", text[-3000:])
            played = [line.strip() for _, line in runs[1].log
                      if line.startswith(("HSTREAM_AMD_FRAME ", "HSTREAM_AMD_COMPLETE "))]
            assert not played, (name, "a launch of a game that is claimed played", played[:3])
            assert not runs[1].left, (name, "a process is left", runs[1].left)
            assert claim.exists() and claim.read_bytes() == owner, (name, "the claim after a launch it refused")
            refusal = next(line.strip() for _, line in runs[1].log if answers["words"] in line)
        else:
            case.held(runs[1], bounded=Fraction("0.251"))
            refusal = None
        later = dict(exit=runs[1].code, frames=len(case.pairs(runs[1])), refused=bool(answers["words"]),
                     claimed=case.claimed())
        if refusal:
            # The owner's id is the terminated run's own: the words around it are what is said.
            later["words"] = re.sub(r"pipeline \S+;", "pipeline ID;", refusal)
        changed = case.close(claimed=context.answers["terminated"]["claimed"])
        said(case, dict(told, later=later, changed=changed))
    except BaseException:
        for run in runs:
            print(text_of(run), file=sys.stderr)
        raise


def abort_then_stop_case(context, name):
    """An archive's run that is stopped at its twentieth pair, terminated and interrupted while it stands,
    and continued: the termination holds, whichever signal the process sees first. What it leaves is what a
    termination leaves, by each program's own answer (ANSWERS, terminated): an interrupt that comes behind a
    termination does not make the run end in order."""
    case = Case(context, name)
    sinks, words, paths = case.archives(["program"])
    run = case.launch(case.line(sinks, *words, "-t=20"), [(20, stop_terminate_interrupt)])
    try:
        terminated(case, run, paths)
        told = case.account(run)
        said(case, dict(told, changed=case.close(claimed=context.answers["terminated"]["claimed"])))
    except BaseException:
        print(text_of(run), file=sys.stderr)
        raise


def clip_case(context, name):
    """A clip into the Program archive.

    `clip_boundary` and `clip_settings_overlay` end at the clip's end, a quarter of a second behind the
    start, under a limit of the same length: the first names its start by an option
    (`playback.start_seconds`), the second names its start and its archive's file in a settings overlay,
    whose name and whose file's name hold a comma and an equals sign. The run holds the pairs whose time
    from the first is less than the clip's length, each one period after the one before it, so that the
    last lies less than that length after the first and the next one would not; and it says that it ended
    at the boundary. `clip_interrupted` has its end a day off
    and is stopped by `q` at its twentieth pair: it says that it was interrupted. Each ends in order, with
    an archive of as many pictures as pairs.
    """
    case = Case(context, name)
    length = Fraction("0.251")
    boundary = name != "clip_interrupted"
    end = Decimal(context.start) + (Decimal("0.251") if boundary else 86400)
    steps = []
    if name == "clip_settings_overlay":
        paths = {"program": case.out / "program,clip=overlay.mp4"}
        case.named += list(paths.values())
        overlay = context.directory / ("%s-%s-settings,run=1.yaml" % (name, context.role))
        overlay.write_text(json.dumps({"video_out": {"output_video_path": str(paths["program"])},
                                       "playback": {"start_seconds": float(context.start)}}))
        args = case.line("ENCODE_FILE", "--settings-overlay", str(overlay), "-t=0.251",
                         "--clip-end-time=" + str(end), start=None)
    else:
        sinks, words, paths = case.archives(["program"])
        if boundary:
            args = case.line(sinks, *words, "--options=playback.start_seconds=" + context.start, "-t=0.251",
                             "--clip-end-time=" + str(end), start=None)
        else:
            args = case.line(sinks, *words, "--clip-end-time=" + str(end))
            steps = [(20, "q")]
    run = case.launch(args, steps)
    try:
        times = case.held(run, bounded=length if boundary else None, steps=len(steps))
        reason = "end-boundary" if boundary else "interrupted"
        assert clip_reasons(run) == ["HSTREAM_CLIP_RESULT reason=" + reason], (
            name, "the clip's reason", clip_reasons(run))
        case.written(run, paths, len(times))
        case.stands(paths.values())
        told = case.account(run)
        said(case, dict(told, changed=case.close()))
    except BaseException:
        print(text_of(run), file=sys.stderr)
        raise


def clip_source_eos_case(context, name):
    """A clip whose end is a day off, in a run that reaches the recording's end first: it says that it ended
    at the source's end.

    A first launch, with no bound, says how long the recording is and is then told to end. A launch 0.4 s
    before the recording's end, into the sink that discards, plays to the recording's last pair: its pairs
    fill the time to that end, and its clip's reason is the source's end. Then the launcher's own way to
    that end (ANSWERS, end_jump): a jump past the recording and a pause behind it are in the input when the
    run is launched; the jump is carried out there, the run ends with no pair and the same reason, and the
    pause is not taken: a run at the recording's end looks at where its seek put it first, and ends.
    """
    case = Case(context, name)
    clip = "--clip-end-time=" + str(Decimal(context.start) + 86400)
    source_eos = ["HSTREAM_CLIP_RESULT reason=source-eos"]
    runs = []
    try:
        end = recording_end(case)
        tail = end - Decimal("0.4")
        runs.append(case.launch(case.line("FAKE", "--clip-end-time=" + str(tail + 86400), start=str(tail))))
        times = to_the_end(case, runs[-1], end, str(tail))
        assert clip_reasons(runs[-1]) == source_eos, (name, "the clip's reason", clip_reasons(runs[-1]))
        told = case.account(runs[-1])
        jumped = None
        if context.answers["end_jump"]:
            # A run that has not ended by then, with its pause taken, is resumed and stopped: its case fails
            # on what it said.
            watch = [(launches().After(context.pace.end_wait), "@process-resume 2\nq")]
            runs.append(case.launch(case.line("FAKE", clip), watch,
                                    first="@seek-relative 9223372036854775807 1\n@process-pause 2\n"))
            run, text = runs[-1], text_of(runs[-1])
            assert any("HSTREAM_SEEK status=ok generation=1" in line for _, line in run.log), (
                name, "the jump in the launch's input was not carried out", text[-3000:])
            assert run.code == 0, (name, "the status of a run its seek put at the recording's end", run.code)
            assert not case.pairs(run), (name, "a run at the recording's end played a pair", len(case.pairs(run)))
            complete = [line.strip() for _, line in run.log if line.startswith("HSTREAM_AMD_COMPLETE ")]
            assert len(complete) == 1 and complete[0].startswith("HSTREAM_AMD_COMPLETE frames=0 "), (
                name, "the last record of a run with no pair", complete)
            assert not any("HSTREAM_PROCESS_PAUSE status=prepared" in line for _, line in run.log), (
                name, "a run at the recording's end took a pause")
            assert clip_reasons(run) == source_eos, (name, "the clip's reason", clip_reasons(run))
            assert not case.claimed() and not run.left, (name, "what the run left", run.left)
            jumped = case.account(run)
        case.stands([])
        said(case, dict(told, end=str(end), tail=len(times), jumped=jumped, changed=case.close()))
    except BaseException:
        for run in runs:
            print(text_of(run), file=sys.stderr)
        raise


def clip_queued_quit_case(context, name):
    """A seek and a stop that are in the input when a clip's run into the Program archive is launched.

    Neither program seeks in a run that writes an archive: the seek is refused in the program's own words
    (ANSWERS, archive_seek). What the stop does is each program's own (ANSWERS, queued_stop). The launcher
    reads its input before it plays a pair: it cancels the run, with its line and its status, no pair, no
    last record and nothing under the archive's name. The application reads its input once its graph plays:
    it ends in order behind the pairs it has played, one at least, with a last record, its own word and an
    archive of those pairs. Both say that the clip was interrupted, and neither leaves a claim.
    """
    case, answers = Case(context, name), context.answers["queued_stop"]
    sinks, words, paths = case.archives(["program"])
    run = case.launch(case.line(sinks, *words, "--clip-end-time=" + str(Decimal(context.start) + 86400)),
                      first="@seek 0 1\nq\n")
    try:
        text = text_of(run)
        seeks = [line for _, line in run.log if line.startswith("HSTREAM_SEEK ")]
        assert seeks == [context.answers["archive_seek"] % 1], (
            name, "the answer of a seek in a run that writes an archive", seeks, text[-3000:])
        assert clip_reasons(run) == ["HSTREAM_CLIP_RESULT reason=interrupted"], (
            name, "the clip's reason", clip_reasons(run))
        assert answers["words"] in [line for _, line in run.log], (
            name, "the words of a run whose stop was in its input at the launch", text[-3000:])
        assert run.code == answers["code"], (
            name, "the status of a run whose stop was in its input at the launch", run.code, text[-3000:])
        if answers["plays"]:
            times = case.held(run)
            case.written(run, paths, len(times))
            case.stands(paths.values())
        else:
            assert "MIOpen Error" not in text, (name, "MIOpen could not keep its kernels")
            played = [line.strip() for _, line in run.log
                      if line.startswith(("HSTREAM_AMD_FRAME ", "HSTREAM_AMD_COMPLETE "))]
            assert not played, (name, "a run that was stopped before its first pair played", played[:3])
            assert not case.claimed(), (name, "claimed")
            assert not run.left, (name, "a process is left", run.left)
            case.stands([])
        told = case.account(run)
        said(case, dict(told, changed=case.close()))
    except BaseException:
        print(text_of(run), file=sys.stderr)
        raise


def clip_drain_abort_case(context, name):
    """A clip of a quarter of a second into the Program archive that is terminated when its last pair is
    reported, while its outputs are being finished. What the termination leaves is each program's own
    (ANSWERS, terminated): no archive is published by a run that was terminated before it had ended. The
    launcher says that its clip was interrupted. Whether the application had said its clip's reason or its
    last record when the signal came is the moment's, and is said and not held."""
    case = Case(context, name)
    count = math.ceil(Fraction("0.251") * context.rate)
    sinks, words, paths = case.archives(["program"])
    run = case.launch(case.line(sinks, *words, "--clip-end-time=" + str(Decimal(context.start) + Decimal("0.251"))),
                      [(count, terminate)])
    try:
        terminated(case, run, paths, last=True)
        if context.answers["terminated"]["words"]:
            assert clip_reasons(run) == ["HSTREAM_CLIP_RESULT reason=interrupted"], (
                name, "the clip's reason", clip_reasons(run))
            assert not any(line.startswith("HSTREAM_AMD_COMPLETE ") for _, line in run.log), (
                name, "a terminated run said its last record")
        told = case.account(run)
        said(case, dict(told, changed=case.close(claimed=context.answers["terminated"]["claimed"])))
    except BaseException:
        print(text_of(run), file=sys.stderr)
        raise


def archive_codecs_case(context, name):
    """Three archives of one run, at sizes the launch names: Program in HEVC at the size named for it, the 4K
    copy in HEVC inside 3840x2160, and the mobile copy in H.264 inside its bound.

    `archive_codecs` is a quarter of a second: each archive is announced once with its kind, file, codec and
    size, holds as many pictures as the run reported pairs with the cameras' sound, in its codec and at its
    size, and each copy shows Program's picture, picture for picture. `archives_abort` is the same launch
    with twenty seconds, terminated at its twentieth pair: it has announced the same three, and what it
    leaves is what a termination leaves (ANSWERS, terminated), under each of the three names.
    """
    case = Case(context, name)
    aborted = name == "archives_abort"
    sinks, words, paths = case.archives(["program", "program-4k", "program-mobile"])
    args = case.line(sinks, *words, "-t=20" if aborted else "-t=0.251", *NAMED_SIZE_WORDS)
    run = case.launch(args, [(20, terminate)] if aborted else ())
    try:
        if aborted:
            terminated(case, run, paths)
            case.announced(run, paths, NAMED_SIZES)
            told = case.account(run)
            changed = case.close(claimed=context.answers["terminated"]["claimed"])
        else:
            times = case.held(run, bounded=Fraction("0.251"))
            case.written(run, paths, len(times), sizes=NAMED_SIZES)
            for kind in ("program-4k", "program-mobile"):
                context.reads.same(paths[kind], paths["program"], len(times))
            case.stands(paths.values())
            told = case.account(run)
            changed = case.close()
        said(case, dict(told, sizes={kind: list(size) for kind, size in NAMED_SIZES.items()}, changed=changed))
    except BaseException:
        print(text_of(run), file=sys.stderr)
        raise


def archive_controls_case(context, name):
    """An archive's run of six tenths of a second that is sent the desktop's commands, each behind the answer
    of the one before it: a seek, a reset of the playback rates, a selection of Program's channel, a
    selection of a preview's layers, and a pause of the process with its resume.

    Neither program seeks in a run that writes an archive, and a launch with no preview has no channel to
    select: each of the two is answered in the program's own words (ANSWERS, archive_seek, no_channel). Such
    a launch has no layers to select either, which both programs say in one line, and both acknowledge the
    reset, the pause and the resume alike. The commands leave the run whole: it ends in order with every
    pair of its limit, and its archive is as long as the limit, to within a picture. The launcher's playback
    records behind the reset carry its generation.

    A stand-in's launch is read in step (AmdPauseCommandCases.py, play): its run stands behind each answer
    until the next command is in, so its six tenths of a second do not run out under commands that come late.
    """
    case, answers = Case(context, name), context.answers
    turn = launches()
    limit = Fraction("0.6")
    reset = "HSTREAM_PROGRESS status=reset generation=2 stage=0 instance=aggregate instances=1\n"
    no_layers = ("HSTREAM_PREVIEW_OVERLAYS status=failed generation=4 players=1 play=0 rink=0 "
                 "reason=preview-unavailable\n")
    steps = [(1, "@seek 0 1"), (answers["archive_seek"] % 1, "@reset-progress-rate 2"),
             (reset, "@set-preview-active program 3"),
             (answers["no_channel"].replace("%d", "3"), "@set-preview-overlays 4 1 0 0"),
             (no_layers, "@process-pause 5"),
             (turn.prepared(5), "@process-resume 5"), (turn.resumed(5), None)]
    sinks, words, paths = case.archives(["program"])
    run = case.launch(case.line(sinks, *words, "-t=.6"), steps, in_step=True)
    try:
        times = case.held(run, bounded=limit, steps=len(steps))
        _, streams = case.written(run, paths, len(times))
        video = streams["program"]
        numerator, denominator = map(int, video["avg_frame_rate"].split("/"))
        # The commands leave the limit's six tenths of a second whole at this rate.
        assert 0.6 - 1e-6 <= float(video["duration"]) <= 0.6 + denominator / numerator + 1e-6, (
            name, "the archive's length", video["duration"])
        if answers["records"] == "pair":
            behind = [line for _, line in run.log[run.taken[2][1]:]
                      if line.startswith("HSTREAM_PROGRESS processed_ns=")]
            assert behind and all(" generation=2" in line for line in behind), (
                name, "the playback records behind the reset", behind[:2])
        case.stands(paths.values())
        told = case.account(run)
        said(case, dict(told, steps=len(steps), changed=case.close()))
    except BaseException:
        print(text_of(run), file=sys.stderr)
        raise


def source_eos_case(context, name):
    """A run with no bound that plays to the recording's end, into Program's archive. A first launch, into
    the sink that discards, says how long the recording is and is then told to end; a launch 0.4 s before
    that end ends by itself, in order: its pairs from the first one at or after its start fill the time to
    the end, and its archive is whole, with a picture for each of them and the cameras' sound to its end."""
    case = Case(context, name)
    runs = []
    try:
        end = recording_end(case)
        tail = str(end - Decimal("0.4"))
        sinks, words, paths = case.archives(["program"])
        runs.append(case.launch(case.line(sinks, *words, start=tail)))
        times = to_the_end(case, runs[-1], end, tail)
        case.written(runs[-1], paths, len(times))
        case.stands(paths.values())
        told = case.account(runs[-1])
        said(case, dict(told, end=str(end), changed=case.close()))
    except BaseException:
        for run in runs:
            print(text_of(run), file=sys.stderr)
        raise


def video_only_case(context, name):
    """An archive of a game played without its recorded sound (`pipeline.hmaudio.enable=0`): a quarter of a
    second, whose archive holds the video alone, as many pictures as pairs, from nought."""
    case = Case(context, name)
    sinks, words, paths = case.archives(["program"])
    run = case.launch(case.line(sinks, *words, "-t=0.251", "--options=pipeline.hmaudio.enable=0"))
    try:
        times = case.held(run, bounded=Fraction("0.251"))
        case.written(run, paths, len(times), audio=False)
        case.stands(paths.values())
        told = case.account(run)
        said(case, dict(told, changed=case.close()))
    except BaseException:
        print(text_of(run), file=sys.stderr)
        raise


def stitched_case(context, name):
    """The stitched archive is the uncropped panorama, in its own shape, as the encoder takes it.

    It is written beside the Program archive (`stitched`) and alone (`stitched_only`), a quarter of a second
    each. The archive is announced with its file, its codec and its size: the panorama fitted into what the
    encoder takes, in the panorama's shape to the rounding of an even size, never enlarged, and wider for
    its height than Program is. Each archive the launch writes is ten-bit HEVC at its announced size, with a
    picture for each pair; the stitched one's first picture has detail in it. The same launch with an
    exposure is as much brighter in each archive it writes: the tone reaches each once. `stitched_abort` is
    twenty seconds beside Program, terminated at the twentieth pair: what it leaves is what a termination
    leaves (ANSWERS, terminated).

    Three answers are each program's own. A launch whose stitched sink names no scaling filter is refused by
    the launcher before it writes anything, and is played by the application with the default filter
    (ANSWERS, unfiltered): `stitched` makes that launch first. The launcher says the panorama's size and the
    size it is encoded at in a record of their own, and the application says none (ANSWERS, panorama). And a
    playback record a pair is the launcher's.

    The pause of a run that writes the stitched archive alone, which the harness's `stitched_only` also
    plays, is the pause cases' `pause_twice`.
    """
    case, answers, reads = Case(context, name), context.answers, context.reads
    alone, aborted = name == "stitched_only", name == "stitched_abort"
    kinds = ["stitched"] if alone else ["program", "stitched"]
    limit = Fraction("0.251")
    runs = []
    try:
        unfiltered = None
        if name == "stitched":
            sinks, words, paths = case.archives(kinds, "-unfiltered", filtered=False)
            runs.append(case.launch(case.line(sinks, *words, "-t=0.251")))
            run, text, refusal = runs[-1], text_of(runs[-1]), answers["unfiltered"]
            if refusal:
                assert run.code == refusal["code"], (
                    name, "the status of a stitched sink that names no filter", run.code, text[-3000:])
                assert any(refusal["words"] in line for _, line in run.log), (
                    name, "the words of a stitched sink that names no filter", text[-3000:])
                played = [line.strip() for _, line in run.log
                          if line.startswith(("HSTREAM_AMD_FRAME ", "HSTREAM_AMD_COMPLETE "))]
                assert not played, (name, "a refused launch played", played[:3])
                assert not case.claimed() and not run.left, (name, "what a refused launch left", run.left)
                assert not any(path.exists() for path in paths.values()), (name, "a refused launch wrote an archive")
                # Nothing of a launch that was refused before it wrote stands beside its archives' names.
                case.named = [path for path in case.named if path not in paths.values()]
            else:
                times = case.held(run, bounded=limit)
                case.written(run, paths, len(times), ten_bit=True)
            unfiltered = dict(exit=run.code, frames=len(case.pairs(run)), refused=bool(refusal))
        sinks, words, paths = case.archives(kinds)
        if aborted:
            runs.append(case.launch(case.line(sinks, *words, "-t=20"), [(20, terminate)]))
            terminated(case, runs[-1], paths)
            case.announced(runs[-1], paths)
            told = case.account(runs[-1])
            said(case, dict(told, changed=case.close(claimed=answers["terminated"]["claimed"])))
            return
        runs.append(case.launch(case.line(sinks, *words, "-t=0.251")))
        run = runs[-1]
        times = case.held(run, bounded=limit)
        found, _ = case.written(run, paths, len(times), ten_bit=True)
        # The fit keeps the panorama's shape to the rounding of an even size, and never enlarges it.
        width, height = reads.canvas()
        encoded = found["stitched"]
        assert 0 < encoded[0] <= width and 0 < encoded[1] <= height and not (encoded[0] | encoded[1]) & 1, (
            name, "the stitched archive's size", encoded, (width, height))
        assert abs(encoded[0] * height - encoded[1] * width) <= 2 * max(width, height), (
            name, "the stitched archive's shape", encoded, (width, height))
        # The panorama is wider for its height than Program is: it is not a copy of Program.
        assert alone or encoded[0] * found["program"][1] > encoded[1] * found["program"][0], (
            name, "the stitched archive has Program's shape", found)
        panoramas = [dict(word.split("=", 1) for word in line.split()[1:]) for _, line in run.log
                     if line.startswith("HSTREAM_AMD_PANORAMA ")]
        assert len(panoramas) == (1 if answers["panorama"] else 0), (name, "the panorama's record", panoramas)
        for record in panoramas:
            assert (int(record["width"]), int(record["height"])) == (width, height), (
                name, "the panorama's size", record, (width, height))
            assert (int(record["encoded-width"]), int(record["encoded-height"])) == encoded, (
                name, "the size the panorama is encoded at", record, encoded)
        # A picture with detail in it, not one flat value.
        detail = reads.levels(paths["stitched"])[1]
        assert detail > 16, (name, "the stitched archive's first picture is flat", detail)
        told = case.account(run)
        # The same launch with an exposure of 0.3, which is a gain of 2 ** 0.15, about 1.11: each archive the
        # launch writes is that much brighter than it was, and none by that much twice.
        sinks, words, bright = case.archives(kinds, "-exposed")
        runs.append(case.launch(case.line(sinks, *words, "-t=0.251", "--options=video_out.tone.exposure=0.3")))
        exposed = case.held(runs[-1], bounded=limit)
        case.written(runs[-1], bright, len(exposed), ten_bit=True)
        toned = {kind: round(reads.levels(bright[kind])[0] / reads.levels(paths[kind])[0], 3) for kind in kinds}
        assert all(1.07 < gain < 1.16 for gain in toned.values()), (name, "the exposure", toned)
        case.stands([path for path in case.named if path.exists()])
        said(case, dict(told, canvas=[width, height], encoded=list(encoded), detail=round(detail),
                             exposure=toned, unfiltered=unfiltered, changed=case.close()))
    except BaseException:
        for run in runs:
            print(text_of(run), file=sys.stderr)
        raise


def children_of(pid):
    """The processes `pid` started that have not ended: each process whose parent the kernel's table names as
    `pid`. A process's state and its parent stand in its `stat` behind its name, which may hold blanks and
    parentheses. The table is read, and not a process's list of its children: that list is an option of a
    kernel's build, and the Jetson's kernel has none."""
    found = []
    for entry in os.listdir("/proc"):
        if not entry.isdigit():
            continue
        try:
            state, parent = Path("/proc", entry, "stat").read_text().rpartition(") ")[2].split()[:2]
        except (OSError, ValueError):
            # It ended while the table was read.
            continue
        if int(parent) == pid and state != "Z":
            found.append(int(entry))
    return found


class Interrupter:
    """Reads a managed run's log while it runs and, at the run's twentieth pair, interrupts once: the run's
    program, or the finalizer.

    The finalizer keeps its program's output in the run's working directory (`pipeline.log`), which goes with
    a publication. The log is read through one descriptor, opened when the file is there and read every few
    hundredths of a second: what the program wrote stays readable through it wherever the file's name has
    gone by then, so the log is read to its last line whenever the reader comes to it, and a published run's
    pairs are known as any run's are. The descriptor is let go once the program has ended and its log is
    read to the end, which is before a finalizer clears its working directory, or else when the run has
    ended.

    The program is the one process the finalizer started: the kernel's table names one process whose parent
    the finalizer is, and the game's claim names the same one; where the two do not agree nothing is
    signalled.
    """

    def __init__(self, log, claim, to_program):
        self.log, self.claim, self.to_program = Path(log), Path(claim), to_program
        self.sent, self.finalizer = None, None
        self.stream, self.raw, self.child = None, b"", None
        self.done = threading.Event()
        self.reader = threading.Thread(target=self.read, daemon=True)

    @property
    def text(self):
        return self.raw.decode(errors="replace")

    def hand(self, process, _found):
        """A step's act of the launch: the finalizer's process, taken as the launch says where its log is."""
        self.finalizer = process
        self.reader.start()

    def program(self):
        """The process the finalizer started, where the game's claim names it too."""
        import yaml
        try:
            owner = yaml.safe_load(self.claim.read_text())
        except (OSError, yaml.YAMLError):
            return None
        children = children_of(self.finalizer.pid)
        if len(children) != 1 or not isinstance(owner, dict) or owner.get("process_id") != children[0]:
            return None
        return children[0]

    def look(self):
        """What the log has gained since the last look."""
        if self.stream is None:
            try:
                self.stream = open(self.log, "rb", buffering=0)
            except OSError:
                return
        if not self.stream.closed:
            self.raw += self.stream.read()

    def let_go(self):
        """The log is read to its end, and its descriptor let go."""
        self.look()
        if self.stream is not None:
            self.stream.close()

    def ended(self, pid):
        """Whether a process the finalizer started has ended."""
        try:
            state, parent = Path("/proc/%d/stat" % pid).read_text().rpartition(") ")[2].split()[:2]
        except (OSError, ValueError):
            return True
        return state == "Z" or int(parent) != self.finalizer.pid

    def read(self):
        while not self.done.is_set():
            self.look()
            if self.sent is None and b"\nHSTREAM_AMD_FRAME sequence=19 " in self.raw:
                if not self.to_program:
                    started = children_of(self.finalizer.pid)
                    self.child = started[0] if len(started) == 1 else None
                    self.finalizer.send_signal(signal.SIGINT)
                    self.sent = ("finalizer", self.finalizer.pid)
                else:
                    program = self.program()
                    if program is not None:
                        os.kill(program, signal.SIGINT)
                        self.sent, self.child = ("program", program), program
            if self.child is not None and self.ended(self.child):
                # The program has ended, so its log is whole: it is read to its end and let go.
                self.let_go()
                self.child = None
            time.sleep(0.02)

    def stop(self):
        """The run has ended: the reader stops, and the log is read to its end where it was not."""
        self.done.set()
        if self.reader.is_alive():
            self.reader.join(timeout=10)
        self.let_go()

    def lines(self):
        return [line.strip() for line in self.text.splitlines()]


def managed_sigint_case(context, name):
    """A managed run that an interrupt stops: Program into the 4K copy under the finalizer, twenty seconds,
    interrupted at its twentieth pair. Two runs: in the first the interrupt is sent to the run's program, as
    a desktop that stops its run by an interrupt sends it; in the second to the finalizer, which hands it on
    to its program.

    Held of every one of the four runs: the interrupt ends the program in order, behind the pairs it has
    reported, which are fewer than the twenty seconds hold, with one last record of their number; and the
    run's archive is whole, with a picture for each of those pairs and the cameras' sound, where it is
    published as where it stays in the working directory.

    The first run is each program's own (ANSWERS, interrupted_run). The launcher takes the interrupt for a
    stop in order and completes its run: the finalizer publishes the archive and its sidecar and leaves no
    working directory. The application ends in order too, with status 0, and completes its run as failed:
    the finalizer publishes nothing, says that the encoding did not complete and keeps the working
    directory, with the archive in it. Neither leaves a claim.

    The second is the finalizer's own answer, whichever program it runs: a finalizer that was interrupted
    hands the interrupt on to its program, marks its run failed and ends with status 130, with nothing
    published, the working directory kept and no claim.
    """
    import yaml
    assert context.finalizer, (name, "the case needs the finalizer: --finalizer=PATH")
    case, answers = Case(context, name), context.answers["interrupted_run"]
    state = case.game / "_hockeymon"
    kind, sink = "program-4k", "ENCODE_PROGRAM_4K_FILE"
    told, receipts, runs = {}, [], []
    try:
        for target in ("program", "finalizer"):
            run_id = "list-%s-%s" % (target, uuid.uuid4().hex)
            work_root = context.directory / ("%s-%s-%s-work" % (name, context.role, target))
            work = work_root / context.game / "runs" / run_id
            # A managed run records by the shipped switch unless the game's saved job says otherwise: both
            # are said, and the run records nothing.
            args = [context.finalizer, "--game-dir", str(case.game), "--work-root", str(work_root), "--run-id",
                    run_id, "--", *case.line(sink, "-t=20", "--options=telemetry.enabled=0",
                                             "--options=hstream_ui.job.capture_telemetry=0")]
            env = case.environment()
            del env["HM_OUTPUT_WORK_DIR"]
            watch = Interrupter(work / "pipeline.log", state / "game-operation.yaml", target == "program")
            before = set(case.game.iterdir())
            try:
                run = case.launch(args, [("Encoding job; log: ", watch.hand)], env=env)
            finally:
                watch.stop()
            runs.append((run, watch))
            case.keep(watch.text)
            text = text_of(run)
            assert watch.sent and watch.sent[0] == target, (
                name, target, "the run ended before it was interrupted", run.code, text[-2000:], watch.text[-2000:])
            assert "MIOpen Error" not in watch.text, (name, target, "MIOpen could not keep its kernels")
            assert not case.claimed(), (name, target, "claimed")
            assert not run.left, (name, target, "a process is left", run.left)
            completes = target == "program" and answers["published"]
            code = (answers["code"] if target == "program" else 128 + signal.SIGINT)
            assert run.code == code, (name, target, "the finalizer's status", run.code, code, text[-3000:])
            gained = sorted(path.name for path in set(case.game.iterdir()) - before)
            receipt_name = "hstream-job-" + run_id + ".yaml"
            receipts.append(receipt_name)
            # The program's own account, from its log read to the log's end: the interrupt ended it in
            # order, behind the pairs it had reported, with one last record of their number.
            lines = watch.lines()
            pairs = sum(line.startswith("HSTREAM_AMD_FRAME ") for line in lines)
            complete = [line for line in lines if line.startswith("HSTREAM_AMD_COMPLETE ")]
            assert len(complete) == 1 and ("frames=%d " % pairs) in complete[0], (
                name, target, "the program's last record", complete, pairs)
            case.word(lines)
            assert pairs < math.ceil(20 * context.rate), (
                name, target, "the run did not end at its interrupt", pairs)
            if completes:
                receipt = yaml.safe_load((state / receipt_name).read_text())
                assert receipt["state"] == answers["state"] and not work.exists(), (
                    name, target, "the run's receipt", receipt["state"], str(work))
                artifacts = {item["kind"]: Path(item["destination"]) for item in receipt["artifacts"]}
                assert set(artifacts) == {kind, "sidecar"} and len(receipt["artifacts"]) == 2, (
                    name, target, "what was published", sorted(artifacts))
                assert sorted(path.name for path in artifacts.values()) == gained, (
                    name, target, "what the game's directory gained", gained)
                # The published archive is whole, with a picture for each pair the run reported.
                published = context.reads.pictures(artifacts[kind])
                assert published == pairs, (name, target, "the published pictures", published, pairs)
                context.reads.clip(artifacts[kind], pairs, True, True)
                for path in artifacts.values():
                    path.unlink()
                kept = None
            else:
                assert not gained, (name, target, "a run that was not completed published", gained)
                assert (work / "run.yaml").is_file(), (
                    name, target, "the working directory of a run that was not completed is gone", str(work))
                manifest = yaml.safe_load((work / "run.yaml").read_text())
                # A finalizer that was interrupted marks its run failed, whichever program it runs.
                expected = answers["state"] if target == "program" else "failed"
                assert manifest["state"] == expected, (name, target, "the run's state", manifest["state"])
                if target == "program":
                    kept_at = [line[len(answers["words"]):].strip() for _, line in run.log
                               if line.startswith(answers["words"])]
                    assert [os.path.realpath(path) for path in kept_at] == [os.path.realpath(work)], (
                        name, target, "the finalizer's words", text[-3000:])
                # The run's archive stands whole in the working directory, with a picture for each pair.
                written = lifecycle().announced_archives(lines)
                assert set(written) == {kind}, (name, target, "the archive the run announced", sorted(written))
                archive = written[kind][0]
                assert Path(os.path.realpath(work)) in Path(os.path.realpath(archive)).parents, (
                    name, target, "the archive is not in the working directory", str(archive))
                context.reads.clip(archive, pairs, True)
                kept = archive.name
            told[target] = dict(exit=run.code, signalled=watch.sent[0], frames=pairs, published=gained,
                                working_directory=work.exists(), working_archive=kept, claimed=case.claimed())
        changed = case.close(also=receipts + [".hm-output-publication.lock"])
        said(case, dict(
            runs=told, changed=[path for path in changed if not path.startswith("hstream-job-")]))
    except BaseException:
        for run, watch in runs:
            print(text_of(run), file=sys.stderr)
            print(watch.text, file=sys.stderr)
        raise


PLAYED = {
    "limit_one": limit_one_case, "quit_one": stopped_case, "desktop_quit": stopped_case, "sigint": stopped_case,
    "paused_eof": paused_eof_case, "sigterm": sigterm_case, "abort_then_stop": abort_then_stop_case,
    "clip_boundary": clip_case, "clip_settings_overlay": clip_case, "clip_interrupted": clip_case,
    "clip_source_eos": clip_source_eos_case, "clip_queued_quit": clip_queued_quit_case,
    "clip_drain_abort": clip_drain_abort_case,
    "archive_codecs": archive_codecs_case, "archives_abort": archive_codecs_case,
    "archive_controls": archive_controls_case, "source_eos": source_eos_case, "video_only": video_only_case,
    "stitched": stitched_case, "stitched_only": stitched_case, "stitched_abort": stitched_case,
    "managed_sigint": managed_sigint_case,
}


def play_case(context, name):
    if name not in PLAYED:
        raise AssertionError(("the lists", "no such case", name))
    PLAYED[name](context, name)


def main(arguments):
    if not arguments:
        print(__doc__, file=sys.stderr)
        return 2
    cli, rest = os.path.abspath(arguments[0]), arguments[1:]
    # The role is the flag, not read from the program: the build file pairs each program with its flag.
    application = "--one" in rest
    finalizer = next((os.path.abspath(word[len("--finalizer="):]) for word in rest if word.startswith("--finalizer=")),
                     None)
    named = [word for word in rest if word not in ("--one", "--outputs") and not word.startswith("--finalizer=")]
    cases = named or (OUTPUT_CASES if "--outputs" in rest else CASES)
    game = os.environ["HSTREAM_AMD_TEST_GAME_ID"]
    start = os.environ["HSTREAM_AMD_TEST_START_SECONDS"]
    refused = []
    with tempfile.TemporaryDirectory(prefix="amd-list-") as directory:
        context = Context(cli, application, game, start, directory, finalizer=finalizer)
        for name in cases:
            # Each case is played, whatever the one before it came to: a case that is refused says so in a
            # line of its own, and the start fails at its end.
            try:
                play_case(context, name)
            except Exception as error:
                refused.append(name)
                print(json.dumps(dict(case=name, role=context.role, refused=type(error).__name__,
                                      why=str(error)[:4000])), flush=True)
    if refused:
        print("%d of %d cases refused: %s" % (len(refused), len(cases), " ".join(refused)), file=sys.stderr)
    return 1 if refused else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
