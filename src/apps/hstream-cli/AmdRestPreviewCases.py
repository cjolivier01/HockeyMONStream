#!/usr/bin/env python3
"""The recording cases beside a preview, for the AMD launcher and for the one application.

    AmdRestPreviewCases.py CLI [--one] [--settings] [--launcher=PATH] [--finalizer=PATH] [--plan=PATH]
        [--probe=PATH] [CASE...]

The launches of the recording cases (AmdRestCases.py) with the render sink on their line, as the desktop's
Play makes them: a recording the launch makes, a replay in either mode and at the source's pace, a replay that
is stopped and one that is paused, a planned camera, a replay of a recording that ends before the cameras do,
a desktop's launch whose recording is switched off, and the managed runs: for the telemetry alone, into the 4K
copy, a recorded game played again with the planned camera and without, and runs that are stopped at the
source's pace; a seek sent into a replay and into a run that records, which neither program carries out; and
a recording beside a preview and the sink that discards, which the launcher plays and the one application
refuses by name.

CLI, the roles and the other programs are the recording cases' own, and so are their helpers: a case here is a
launch of theirs with a preview (`BESIDE`: the words of its line, its environment, its sinks and what is held
of what it shows), or a case of its own built from them. Every preview draws into no window and plays to a
device that plays nothing, as the preview cases' do (AmdPreviewCases.py). What both programs are held to
alike is written once; where the answer is one program's own, the case names what each says (ANSWERS here,
and the recording cases' table for the answers those cases have too).

It needs what the recording cases need (their head has it). amd_rest_preview_case_test plays every case
against a stand-in program (AmdRestStandIn.py): no GPU.
"""

from fractions import Fraction
import importlib.util
import json
import math
import os
from pathlib import Path
import shutil
import sys
import tempfile


def module(name):
    """A file beside this one, loaded once: the recording cases (AmdRestCases.py), whose helpers the cases
    here are built from, and the preview cases (AmdPreviewCases.py), whose words, environment and readers of
    a preview's records they share."""
    if name not in module.loaded:
        spec = importlib.util.spec_from_file_location(name, Path(__file__).with_name(name + ".py"))
        module.loaded[name] = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module.loaded[name])
    return module.loaded[name]


module.loaded = {}


def previews():
    return module("AmdPreviewCases")


rest = module("AmdRestCases")
Case, Context, Replays, ManagedReplay = rest.Case, rest.Context, rest.Replays, rest.ManagedReplay
REPLAYED, REPLAY_RECORD = rest.REPLAYED, rest.REPLAY_RECORD
REPLAY_SEEK, REPLAY_SEEK_GENERATION = rest.REPLAY_SEEK, rest.REPLAY_SEEK_GENERATION
MANAGED_KIND, MANAGED_SINK, LAUNCHERS_BITRATE = rest.MANAGED_KIND, rest.MANAGED_SINK, rest.LAUNCHERS_BITRATE
lifecycle, launches, text_of, recording = rest.lifecycle, rest.launches, rest.text_of, rest.recording
replay_held, first_samples_differ, last_counts = rest.replay_held, rest.first_samples_differ, rest.last_counts
envelope_held, stored_configuration, kept_apart = rest.envelope_held, rest.stored_configuration, rest.kept_apart

# The cases: all of them where none is named on the command line.
CASES = ["telemetry_preview", "replay_preview_tracks", "replay_preview_detections", "replay_preview_paced",
         "replay_preview_stop", "replay_preview_pause", "look_ahead_preview", "recording_ends_early",
         "recording_off_preview", "telemetry_only_preview_managed", "archives_preview_managed",
         "replay_managed_preview", "look_ahead_managed_preview", "paced_stop", "preview_discard",
         "replay_preview_seek", "telemetry_preview_seek"]

# The settings' cases beside a preview, which a start plays with `--settings` where it names none: each of the
# settings' own seven (AmdRestCases.py) with a preview on every line of it, and three of this file: a launch
# with the rink map on its archive and the desktop's map on its preview, whose loads of the game's map are
# counted; a preview that stands alone beside a recording, framed and with an interval; and the two beside a
# preview and the sink that discards.
SETTINGS_CASES = ["rink_map_preview", "rink_map_unavailable_preview", "rink_map_managed_preview",
                  "rink_framing_preview", "rink_framing_unmapped_preview", "detector_interval_preview",
                  "bitrate_key_preview", "rink_maps_preview", "settings_preview_alone", "settings_preview_discard"]

# What each program says where the answer is one program's own, beside the recording cases' table.
#   preview_seek  a seek sent into a run beside a preview that replays a recording or records, which neither
#                 program carries out. The launcher looks first at whether the run records, and refuses with
#                 its reason for a run that records (`records`, `replays_and_records`); a replay that records
#                 nothing has the recording cases' `replay_seek`. The application's admission of a seek, the
#                 one NVIDIA has, takes none in a run that replays, whatever its sinks, and answers as for
#                 every run a seek is not local to; under a preview alone in a run that replays nothing it
#                 comes to the recording, and refuses for that
#   ends_early    a replay with no limit of a recording that ends before the cameras do, which the replay's
#                 element refuses in both programs once the graph has started: the status the run ends with,
#                 and the line it says the reader's words in
#   switched_off  a desktop's launch whose own layer switches its recording off: whether the program says in
#                 one line that the launch records nothing (the application; the launcher says nothing of it)
#   discards      a recording beside a preview and the sink that discards (`RENDER,FAKE`): the launcher plays
#                 it (None); the application's start-up refuses the line before it claims the game, in these
#                 words by what the launch asks: a telemetry directory, a replay, a managed run; and, of the
#                 settings' launches, a camera framed by the rink map and a detector that passes frames by
ENDS_EARLY = "Telemetry replay: recording does not cover the requested end"
SWITCHED_OFF = ("AMD session: this launch records no telemetry, as its own settings say "
                "(hstream_ui.job.capture_telemetry): the directory %s is not written.")
REFUSED_AT_THE_START = "The AMD application does not yet support %s (hm::application::StartUp)"
DISCARDED = dict(
    recorded="a preview and the sink that discards beside a recording the launch names (a telemetry directory "
             "with RENDER and FAKE)",
    replayed="a preview and the sink that discards beside a recording's replay (telemetry.reuse.mode with RENDER "
             "and FAKE)",
    managed="a preview and the sink that discards in a managed run (HSTREAM_JOB_MANIFEST with RENDER and FAKE)",
    framed="a preview and the sink that discards beside a camera framed by the rink map "
           "(pipeline.ds-playtracker.private-properties.rink-camera-enable with RENDER and FAKE)",
    interval="a preview and the sink that discards beside a detector that passes frames by "
             "(pipeline.primary-gie.interval with RENDER and FAKE)")
ANSWERS = {
    "launcher": dict(
        preview_seek=dict(records="HSTREAM_SEEK status=failed generation=%d reason=recording-telemetry",
                          replays_and_records="HSTREAM_SEEK status=failed generation=%d reason=recording-telemetry"),
        ends_early=dict(code=1, words="hstream-cli: INTERNAL: historical-detections: FAILED_PRECONDITION: " + ENDS_EARLY),
        switched_off=False, discards=None),
    "one": dict(
        preview_seek=dict(
            records="HSTREAM_SEEK status=rejected generation=%d reason=telemetry-capture-active",
            replays_and_records="HSTREAM_SEEK status=rejected generation=%d reason=nonlocal-output-active"),
        ends_early=dict(code=13, words="ERROR from historical-detections: FAILED_PRECONDITION: " + ENDS_EARLY),
        switched_off=True, discards=DISCARDED),
}

# A preview on a line: the desktop's one window, for Program, shown from the launch on; and the source's pace,
# which the desktop's playback at normal speed asks for. The recorded sound is switched on by its own key,
# as a managed run's line has it, and goes to the device a case defines for the run (AmdPreviewCases.py).
PREVIEW = ("--ui-preview-windows=program:1001", "--ui-preview-active=program")
PACED = "--render-realtime"
SOUND_ON = "--options=pipeline.hmaudio.enable=1"

# How many pairs after its preview's first picture a run that is stopped is told to stop.
STOPPED_AFTER = 30


def beside_a_preview(case, more=None):
    """The environment of a launch with a preview: no window to draw into, and the device that plays
    nothing, as the preview cases give them (AmdPreviewCases.py)."""
    return previews().preview_environment(case, more)


def first_request(role):
    """The request a program answers its launch's own selection of a channel under (AmdPreviewCases.py)."""
    return previews().ANSWERS[role]["first"]


def stop_steps(role, after=STOPPED_AFTER):
    """The steps of a launch that is stopped: the preview's first picture, and `q` so many pairs after it."""
    return [(previews().ready("program", first_request(role)), None), (launches().More(after), "q")]


def stopped_once(role, after=STOPPED_AFTER):
    """The same stop for a managed run, whose program's lines its reader has (Followed): true once the
    preview has said its first picture and so many pairs were reported after that."""
    ready = previews().ready("program", first_request(role))

    def when(lines):
        said = next((index for index, line in enumerate(lines) if line.startswith(ready)), None)
        return said is not None and sum(line.startswith("HSTREAM_AMD_FRAME ") for line in lines[said:]) >= after
    return when


def shown(name, lines, role, whole=True, selected=None, windows=("program",), paused=False):
    """What a launch beside a preview is held to of its preview, from the lines it printed: Program's channel
    said once that its window drew a first picture, under the request the program answers the launch's own
    selection by, and each channel the launch `selected` after that, as (channel, request), said so once
    under its request; and, where the run's last lines are among them (`whole`, or the record is there), that
    the run said what each of its `windows` drew, and that each channel that was shown drew pictures. Program's
    window, where no other channel was selected, was shown from the launch's first pair to its last: it drew
    every pair of the run's last record, which a preview that stops drawing behind its first picture does not
    ("more than none" let it pass). A launch that plays on to its end, at the source's pace or faster, sought
    or told to stop, drew at most two pictures more: the pairs and one more, or two, is what every kept launch
    of these cases drew on both Radeons, by both programs. A launch whose pipeline a key pauses (`paused`: the
    application's replay that is given `p` and `r`) has no such upper side: a pause costs the window a draw of
    its own, and that launch's kept ones stand at the pairs and two more. Returns what Program's draws did, how
    many drew a picture and how many cleared the window instead; nothing where the run's last lines were not
    read."""
    view = previews()
    ready = [line for line in lines if line.startswith("HSTREAM_PREVIEW channel=") and " status=ready " in line]
    wanted = [view.ready(channel, request) for channel, request in [("program", first_request(role))] + list(
        selected or [])]
    assert len(ready) == len(wanted) and all(line.startswith(text) for line, text in zip(ready, wanted)), (
        name, "the preview's first pictures", ready[:4], wanted)
    draws = {}
    for line in lines:
        if line.startswith("HSTREAM_AMD_PREVIEW_DRAWN "):
            words = dict(word.split("=", 1) for word in line.split()[1:])
            draws[words["channel"]] = (int(words["pictures"]), int(words["cleared"]))
    if whole or draws:
        assert set(draws) == set(windows), (name, "the windows' draws", draws)
        for channel in {"program"} | {channel for channel, _ in selected or []}:
            assert draws[channel][0] > 0, (name, "a channel that was shown drew nothing", channel, draws)
        last = [line for line in lines if line.startswith("HSTREAM_AMD_COMPLETE ") and " frames=" in line]
        if last and not selected:
            pairs = int(last[-1].split(" frames=", 1)[1].split()[0])
            if paused:
                assert pairs <= draws["program"][0], (
                    name, "a window that was paused drew fewer pictures than its pairs", draws["program"], pairs)
            else:
                assert pairs <= draws["program"][0] <= pairs + 2, (
                    name, "a single window's draws are not its pairs and at most two more", draws["program"], pairs)
    return draws.get("program")


def ahead_of_source(log):
    """How far a run played ahead of its source, in seconds, from its lines and the times they were read at:
    the video since its first pair less the time that passed since that pair was reported, at its most. A run
    that plays no faster than its source stays at nought or under it, but for the pictures an output holds
    ready; a host that works slower than the source stays under it whatever the run's pace."""
    first, ahead = None, None
    for moment, line in log:
        if not line.startswith("HSTREAM_AMD_FRAME "):
            continue
        at = int(next(word[8:] for word in line.split() if word.startswith("time-ns=")))
        first = first or (moment, at)
        ahead = max(ahead if ahead is not None else -math.inf, (at - first[1]) / 1e9 - (moment - first[0]))
    return ahead


class Beside:
    """A preview, as the recording cases take one (`beside` there): the words a launch beside it adds to its
    line, its environment, its line's sinks, when a run is stopped, and what is held of what it shows."""

    def __init__(self, discards=False):
        self.words = [*PREVIEW, previews().SOUND]
        self.discards = discards
        # What each launch that was held to its preview showed: its name, the program's role, and Program's
        # draws where the run's last lines were read.
        self.seen = []

    def env(self, case, more=None):
        return beside_a_preview(case, more)

    def sinks(self, sinks):
        """The line's sinks with the render sink: in the place of the sink that discards, or beside it where
        this preview stands beside that sink, and beside every other sink."""
        return "RENDER" if sinks == "FAKE" and not self.discards else "RENDER," + sinks

    def stopped(self, role, pairs):
        return stopped_once(role, pairs)

    def shown(self, name, lines, role, whole=True):
        draws = shown(name, lines, role, whole=whole)
        self.seen.append([name, role, *(draws or [])])
        return draws


BESIDE = Beside()
BESIDE_THE_DISCARD_SINK = Beside(discards=True)


def managed_left(run):
    """What a managed run left, read and held to nothing: the finalizer's status, the receipt's state and
    what it lists, whether the working directory and the claim stand, and what the program's lines say."""
    import yaml
    record = run.case.game / "_hockeymon" / run.receipt_name
    receipt = (yaml.safe_load(record.read_text()) or {}) if record.exists() else {}
    return dict(status=run.run.code, receipt=receipt.get("state"),
                kinds=sorted(item["kind"] for item in receipt.get("artifacts") or []),
                work=run.work.exists(), claimed=run.case.claimed(), **managed_told(run))


def managed_told(run):
    """What the program's own lines say of a managed run beside a preview, as far as they were read: the
    pairs it reported; its last record's, where that was read; for a run that was stopped, the pairs reported
    when it was told and the seconds from then to the last line read of it; and how far it played ahead of
    its source."""
    log = run.printed.log
    pairs = sum(line.startswith("HSTREAM_AMD_FRAME ") for _, line in log)
    last = [line for _, line in log if line.startswith("HSTREAM_AMD_COMPLETE ")]
    told = dict(pairs_read=pairs, last_record=last[0] if last else None)
    if run.printed.taken:
        moment, lines = run.printed.taken[0]
        told.update(stopped_at=sum(line.startswith("HSTREAM_AMD_FRAME ") for _, line in log[:lines]),
                    within=round(run.printed.grew - moment, 3))
    ahead = ahead_of_source(log)
    if ahead is not None:
        told["ahead"] = round(ahead, 3)
    return told


# How long the recording is that the stopped replays play from, in seconds: a replay ends inside its
# recording, and a run that is stopped STOPPED_AFTER pairs after its first picture ends well inside this.
STOP_RECORDED = Fraction(4)


def stop_held(case, run, recordings, what, source=None, source_run=None, mode=None, limit=None):
    """What a run that was told to stop beside a preview is held to, where no finalizer runs it: the status
    and the last record, whose pairs are the pairs reported, fewer than its `limit` of seconds holds; the
    preview's first picture and its draws; and a recording that is closed complete with a sample for each
    pair reported, each the replayed recording's own where the run replays. Returns what the run tells: its
    pairs, the pairs reported when it was told to stop, the seconds from then to the launch's end, and how
    far it played ahead of its source."""
    name, role = case.name + what, case.context.role
    # What the run left, said before it is held to anything.
    last = [line.strip() for _, line in run.log if line.startswith("HSTREAM_AMD_COMPLETE ")]
    said = [line.split("manifest=", 1)[1].strip() for _, line in run.log if line.startswith("HSTREAM_TELEMETRY manifest=")]
    told = dict(status=run.code, steps=len(run.taken), pairs=len(case.pairs(run)), last_record=last[:1],
                claimed=case.claimed())
    if len(run.taken) == 2:
        told.update(stopped_at=run.taken[1][2], within=round(case.lasted - run.taken[1][0], 3))
    ahead = ahead_of_source(run.log)
    if ahead is not None:
        told["ahead"] = round(ahead, 3)
    if len(said) == 1 and Path(said[0]).is_file():
        held = recording(said[0])
        told.update(completed=held.completed, outcome=held.outcome, samples=len(held.frames()))
    print(json.dumps(dict(left=name, **told)), file=sys.stderr, flush=True)
    try:
        times, observed = case.held(run, None, what)
        assert len(run.taken) == 2, (name, "the run ended before it was told to stop", text_of(run)[-2000:])
        told["draws"] = shown(name, [line for _, line in run.log], role)
        replayed = [REPLAY_RECORD.match(line.strip()) for _, line in run.log
                    if line.startswith("HSTREAM_TELEMETRY_REPLAY ")]
        if mode:
            assert len(replayed) == 1 and replayed[0] and replayed[0].groups() == (mode, source_run), (
                name, "the replay's record", replayed)
            # A replay runs no detector: it asks the model cache for nothing.
            assert "MIGraphX cache" not in text_of(run), (name, "a replay asked the model cache")
        else:
            assert not replayed, (name, "a run that replays nothing said a replay")
        database = case.announced(run, what)
        assert database.parent == recordings, (name, "where the run recorded", database)
        held = recording(database)
        assert (held.completed, held.outcome) == (1, "end-of-stream"), (
            name, "the recording is not closed complete", held.told())
        assert not mode or held.run != source_run, (name, "the replay's run is its recording's", held.told())
        # A sample for each pair the run reported: the stream's end came through behind the last of them.
        assert len(held.frames()) == len(times) >= STOPPED_AFTER, (
            name, "the samples are not the pairs reported", held.told(), len(times))
        assert limit is None or len(times) < math.ceil(limit * case.context.rate), (
            name, "the run played on to its limit", len(times), limit)
        tracks = held.query("SELECT count(*) FROM tracks WHERE run_id = ?", held.run)[0][0]
        assert tracks == observed > 0, (name, "the tracks and the last record's", tracks, observed)
        if mode:
            differ = first_samples_differ(database, source, len(times))
            assert differ is None, (name, "the replay is not its recording's first samples", differ)
        return told
    except BaseException:
        print(text_of(run), file=sys.stderr)
        raise


def paced_stop_case(context, name):
    """A run beside a preview at the source's pace is told to stop while it records or is managed.

    A run is told to stop (`q`) so many pairs after its preview's first picture. The stream's end then has to
    come through the graph behind the pictures that are still under way, the preview's among them, before the
    program takes its graph down. Played by a run that detects, one that replays a recording's tracks and one
    that replays its detections, each three times: with a telemetry directory and no manifest; under the
    finalizer for the telemetry alone; and under the finalizer into the 4K copy. Held: the status; a
    recording that is closed complete, with a sample for each pair, each the replayed recording's own where
    the run replays; with no manifest the last record, whose pairs are the pairs reported, and the preview's
    draws; under the finalizer the receipt complete, the recording published, the archive whole with a
    picture for each sample, no working directory and no claim.
    """
    case = Case(context, name)
    role, cli, application = context.role, context.cli, context.application
    recorder = Replays(case, cli, application)
    source, source_run = recorder.record(STOP_RECORDED)
    private = "--options=pipeline.ds-playtracker.private-properties."
    preview = [*PREVIEW, PACED, previews().SOUND]
    kinds = (("detects", None), ("tracks", "tracks"), ("detections", "detections"))
    told = dict(case=name, role=role, runs={})
    for kind, mode in kinds:
        what = " (%s, no manifest)" % kind
        if mode is None:
            recordings = context.directory / ("%s-%s-recorded" % (name, role))
            run = case.launch(
                case.line(cli, "RENDER", "-t=20", *preview, SOUND_ON, private + "telemetry-db-dir=" + str(recordings),
                          private + "telemetry-game-id=" + context.game),
                stop_steps(role), env=beside_a_preview(case))
            told["runs"][kind] = stop_held(case, run, recordings, what, limit=20)
        else:
            run, recordings = recorder.replay(source, source_run, mode, *preview, SOUND_ON, sinks="RENDER",
                                              limit=STOP_RECORDED, steps=stop_steps(role), env=beside_a_preview(case))
            told["runs"][kind] = stop_held(case, run, recordings, what, source, source_run, mode, STOP_RECORDED)
    leaves, published = [], []
    for alone in (True, False):
        for kind, mode in kinds:
            what = " (%s, %s)" % (kind, "for the telemetry alone" if alone else "into the 4K copy")
            managed = ManagedReplay(case, cli, application, source if mode else None, source_run, *preview,
                                    alone=alone, mode=mode, beside=BESIDE, limit=STOP_RECORDED if mode else 20,
                                    stop=STOPPED_AFTER)
            print(json.dumps(dict(left=name + what, **managed_left(managed))), file=sys.stderr, flush=True)
            artifacts, number = managed.published(source, source_run, what)
            told["runs"]["%s %s" % (kind, "alone" if alone else "archive")] = dict(
                number=number, samples=managed.frames, published=sorted(artifacts), **managed_told(managed))
            leaves += managed.leaves()
            published += artifacts.values()
    for path in [source, *published]:
        path.unlink()
    changed = case.close(also=leaves)
    told["changed"] = [path for path in changed if not path.startswith("hstream-job-")]
    print(json.dumps(told), flush=True)


# How long the recording is that the replays beside a preview play from, and how much of it they play, in
# seconds: the replay ends inside the recording, with pairs enough for a launch's steps.
PREVIEW_RECORDED = Fraction(4)
PREVIEW_REPLAYED = Fraction(2)


def telemetry_preview_case(context, name):
    """A recording the launch makes beside a preview, with no manifest.

    A run with the render sink that is given a telemetry directory records the play tracker's database there
    as a run without the preview does, a sample for each pair at the pair's time, and shows Program in the
    desktop's window while it plays: the window says once that it drew its first picture and, at the run's
    end, that it drew pictures.
    """
    case, harness = Case(context, name), lifecycle()
    recordings = context.directory / (name + "-" + context.role + "-recordings")
    label = "lifecycle-recording"
    private = "--options=pipeline.ds-playtracker.private-properties."
    run = case.launch(
        case.line(context.cli, "RENDER", "-t=%s" % REPLAYED, *PREVIEW, previews().SOUND,
                  private + "telemetry-db-dir=" + str(recordings), private + "telemetry-game-id=" + label),
        env=beside_a_preview(case))
    try:
        times, observed = case.held(run, REPLAYED)
        draws = shown(name, [line for _, line in run.log], context.role)
        database = recordings / (label + "_telemetry-1.db")
        assert case.announced(run) == database, (name, "the database", database)
        (recorded_game, complete, outcome, sample_count), samples, tracks, program, _ = harness.telemetry_run(database)
        frames = len(times)
        assert recorded_game == label, (name, recorded_game)
        assert (complete, outcome, sample_count) == (1, "end-of-stream", frames), (
            name, complete, outcome, sample_count, frames)
        assert samples == [moment - times[0] for moment in times], (name, samples, times)
        assert tracks == observed > 0, (name, "the tracks and the last record's", tracks, observed)
        assert 0 < program <= frames, (name, program, frames)
        configuration = stored_configuration(case, database)
        settings = configuration["resolved"]["pipeline"]["ds-playtracker"]["private-properties"]
        assert settings["telemetry-db-dir"] == str(recordings) and settings["telemetry-game-id"] == label, (
            name, settings)
        envelope_held(case, configuration, context.role, times)
        changed = case.close()
        print(json.dumps(dict(case=name, role=context.role, exit=run.code, frames=frames, samples=len(samples),
                              outcome=outcome, draws=draws, changed=changed)), flush=True)
    except BaseException:
        print(text_of(run), file=sys.stderr)
        raise


def channels_script(role):
    """The steps of a launch under the desktop's three windows that shows Program, asks for the Players layer,
    shows Stitched and shows Program again, each once its window has drawn; and the channels it selects after
    the launch's own, as (channel, request)."""
    view = previews()
    first = first_request(role)
    script = view.Script()
    script.wait("HSTREAM_PREVIEW_RUNTIME status=ready channel=program generation=%d\n" % first)
    script.wait(view.answer("program", "activated", first) + "message=" + view.ANSWERS[role]["armed"] + "\n")
    script.wait(view.ready("program", first), then="@set-preview-overlays 2 1 0 0")
    script.wait(view.layers("applied", 2, 1, 0, 0), then="@set-preview-active stitched %d" % (first + 1))
    script.wait(view.answer("program", "deactivated", first + 1))
    script.wait(view.answer("stitched", "activated", first + 1))
    script.wait(view.ready("stitched", first + 1), then="@set-preview-active program %d" % (first + 2))
    script.wait(view.answer("stitched", "deactivated", first + 2))
    script.wait(view.answer("program", "activated", first + 2))
    script.wait(view.ready("program", first + 2))
    return script, [("stitched", first + 1), ("program", first + 2)]


def replay_preview_case(context, name):
    """Program with a recording's tracks, or its detections, in the detector's place, beside a preview.

    The program records a part of the game and replays the first half of it with the render sink on its line:
    the replay says which run it replays, compiles and loads no detector, shows Program in the desktop's
    window, and records the same samples, detections, tracks and camera rectangles as the recording holds for
    that part, to the bit. `replay_preview_tracks` replays the tracks under the desktop's three windows and
    takes the desktop's commands while it replays: the Players layer, then Stitched, which stands behind the
    play tracker, then Program again; each channel's window draws, and the channels' answers are the steps'
    own. `replay_preview_detections` replays the detections under Program's window alone.
    `replay_preview_paced` replays the tracks at the source's pace with the recorded sound, and plays no
    faster than its source. With the launcher beside the one application the launcher records too, both
    programs replay its recording beside their previews, and the two replays are the same to the bit.
    """
    view = previews()
    kind = name.rsplit("_", 1)[1]
    mode = "detections" if kind == "detections" else "tracks"
    case = Case(context, name)

    def replayed(replays, source, run_id, cli, application, what):
        role = "one" if application else "launcher"
        words, steps, selected, windows = [*PREVIEW, view.SOUND], [], None, ("program",)
        if kind == "tracks":
            script, selected = channels_script(role)
            words = [view.WINDOWS, "--ui-preview-active=program", view.SOUND]
            steps, windows = script.steps, ("program", "stitched", "source0")
        elif kind == "paced":
            words = [*PREVIEW, PACED, view.SOUND]
        run, recordings = replays.replay(source, run_id, mode, *words, cli=cli, application=application,
                                         sinks="RENDER", limit=PREVIEW_REPLAYED, steps=steps,
                                         env=beside_a_preview(case))
        database = replay_held(case, run, recordings, source, run_id, mode, what, bounded=PREVIEW_REPLAYED)
        told = {}
        try:
            assert len(run.taken) == len(steps), (
                case.name + what, "the preview stopped answering at step", len(run.taken), text_of(run)[-2000:])
            told["draws"] = shown(case.name + what, [line for _, line in run.log], role, selected=selected,
                                  windows=windows)
            if kind == "tracks":
                answered = view.answers_of(run)
                assert answered == script.answers, (
                    case.name + what, "the channels' answers are not the steps' own", answered, script.answers)
            if kind == "paced":
                ahead = ahead_of_source(run.log)
                assert ahead is not None and ahead < 0.5, (
                    case.name + what, "the run played ahead of the source by", ahead)
                told["ahead"] = round(ahead, 3)
        except BaseException:
            print(text_of(run), file=sys.stderr)
            raise
        return database, told

    own = Replays(case, context.cli, context.application)
    source, run_id = own.record(PREVIEW_RECORDED)
    replay, said = replayed(own, source, run_id, context.cli, context.application, " (its own recording)")
    told = dict(case=name, role=context.role, exit=0, frames=len(recording(replay).frames()), **said)
    if context.application and context.launcher:
        # The launcher's recording takes the place of the application's under the game's name.
        source.unlink()
        theirs = Replays(case, context.launcher, False)
        source, run_id = theirs.record(PREVIEW_RECORDED)
        by_launcher, _ = replayed(own, source, run_id, context.launcher, False, " (the launcher's, by the launcher)")
        by_one, _ = replayed(own, source, run_id, context.cli, True, " (the launcher's, by the one application)")
        differ = lifecycle().recordings_differ(by_one, by_launcher)
        assert differ is None, (name, "the two programs' replays of one recording are not the same", differ)
        told["equal_to_the_launchers"] = True
    source.unlink()
    told["changed"] = case.close()
    print(json.dumps(told), flush=True)


def replay_preview_stop_case(context, name):
    """A replay beside a preview is told to stop, in either mode.

    The replay is told to stop (`q`) so many pairs after its preview's first picture, far inside its
    recording. Held: status 0; the last record, whose pairs are the pairs reported; a recording of the replay
    that is closed complete with a sample for each of those pairs, each the replayed recording's own to the
    bit; the preview's draws; no claim.
    """
    case, role = Case(context, name), context.role
    own = Replays(case, context.cli, context.application)
    source, run_id = own.record(STOP_RECORDED)
    told = dict(case=name, role=role, runs={})
    for mode in ("tracks", "detections"):
        run, recordings = own.replay(source, run_id, mode, *PREVIEW, previews().SOUND, sinks="RENDER",
                                     limit=STOP_RECORDED, steps=stop_steps(role), env=beside_a_preview(case))
        told["runs"][mode] = stop_held(case, run, recordings, " (%s)" % mode, source, run_id, mode, STOP_RECORDED)
    source.unlink()
    told["changed"] = case.close()
    print(json.dumps(told), flush=True)


def replay_preview_pause_case(context, name):
    """The key `p` in a replay of tracks beside a preview at the source's pace, with the recorded sound.

    The application takes its pipeline to PAUSED at `p` and plays again at `r`: no pair is reported while it
    waits, and the replay then plays on to its limit. The launcher has no such keys: it says so and plays on.
    For either program the replay holds the pairs its length holds, each one period after the one before it,
    and records the recording's own samples for them, to the bit: no sample is lost or doubled across the
    wait.
    """
    base, view = launches(), previews()
    case, role = Case(context, name), context.role
    key, pace = base.ANSWERS[role]["key"], base.PACE
    own = Replays(case, context.cli, context.application)
    source, run_id = own.record(PREVIEW_RECORDED)
    if key is None:
        steps = [(20, "p"), (base.After(pace.settle), None), (base.After(pace.key_quiet), "r")]
    else:
        steps = [(20, "p"), (key, None)]
    run, recordings = own.replay(source, run_id, "tracks", *PREVIEW, PACED, view.SOUND, sinks="RENDER",
                                 limit=PREVIEW_REPLAYED, steps=steps, env=beside_a_preview(case))
    replay = replay_held(case, run, recordings, source, run_id, "tracks", "", bounded=PREVIEW_REPLAYED)
    try:
        text = text_of(run)
        assert len(run.taken) == len(steps), (name, "the run ended before its steps were taken", len(run.taken),
                                              text[-2000:])
        # The application's window is paused with its pipeline; the launcher's plays on.
        draws = shown(name, [line for _, line in run.log], role, paused=key is None)
        waited = None
        if key is None:
            # No pair is reported from the line after which the pipeline has stood to the key that lets it go.
            between = [line for _, line in run.log[run.taken[1][1]:run.taken[2][1]]
                       if line.startswith("HSTREAM_AMD_FRAME ")]
            assert not between, (name, "a pair was reported while the run waited", len(between), between[:2])
            assert base.REFUSED_COMMAND not in text, (name, "the key was refused")
            waited = round(run.taken[2][0] - run.taken[0][0], 3)
        assert "refused resume" not in text, (name, "the sound's device refused the resume")
    except BaseException:
        print(text_of(run), file=sys.stderr)
        raise
    source.unlink()
    changed = case.close()
    print(json.dumps(dict(case=name, role=role, exit=run.code, frames=len(recording(replay).frames()),
                          waited=waited, draws=draws, changed=changed)), flush=True)


def seek_steps(role):
    """The steps of a launch beside a preview that is sent a seek once its window has drawn its first picture,
    and waits for the program's answer to it."""
    ready = previews().ready("program", first_request(role))
    return [(ready, REPLAY_SEEK % REPLAY_SEEK_GENERATION), ("HSTREAM_SEEK ", None)]


def seek_refused(case, run, what, answer):
    """A seek that a run beside a preview was sent and did not carry out: sent once the preview had drawn,
    answered once in the program's own words, and nothing else said of a seek. Returns the answer."""
    name = case.name + what
    assert len(run.taken) == 2, (name, "the seek was not sent or not answered", run.taken, text_of(run)[-2000:])
    seeks = [line.strip() for _, line in run.log if line.startswith("HSTREAM_SEEK")]
    assert seeks == [answer % REPLAY_SEEK_GENERATION], (name, "what the run says of the seek", seeks)
    return seeks[0]


def replay_preview_seek_case(context, name):
    """A seek sent into a replay beside a preview, which neither program carries out.

    The program records a part of the game and replays the first half of its tracks twice under Program's
    window, each launch sent a seek once its window has drawn: once recording the replay into a directory of
    its own, and once with no telemetry directory on its line. Each program answers each seek once, in its
    own words (ANSWERS), and says nothing else of a seek. Both runs play on as a replay that is sent nothing
    does: the pairs from nought with no gap, each one period after the one before, to the end of the part;
    the replay's record once; nothing asked of the model cache; Program shown in the desktop's window. The
    run that records holds the recording's own samples for the part, to the bit; the one that does not makes
    no recording, and its last record has the pictures and the track observations of the other.
    """
    case, role = Case(context, name), context.role
    own = Replays(case, context.cli, context.application)
    source, run_id = own.record(PREVIEW_RECORDED)
    words = [*PREVIEW, previews().SOUND]
    told = dict(case=name, role=role, seeks={})
    # The replay that records.
    what = " (a seek in a replay that records)"
    recorded, recordings = own.replay(source, run_id, "tracks", *words, sinks="RENDER", limit=PREVIEW_REPLAYED,
                                      steps=seek_steps(role), env=beside_a_preview(case))
    replay_held(case, recorded, recordings, source, run_id, "tracks", what, bounded=PREVIEW_REPLAYED)
    try:
        told["seeks"]["replays_and_records"] = seek_refused(
            case, recorded, what, ANSWERS[context.role]["preview_seek"]["replays_and_records"])
        shown(name + what, [line for _, line in recorded.log], role)
    except BaseException:
        print(text_of(recorded), file=sys.stderr)
        raise
    # The replay that records nothing.
    what = " (a seek in a replay that records nothing)"
    run, _ = own.replay(source, run_id, "tracks", *words, records=False, sinks="RENDER", limit=PREVIEW_REPLAYED,
                        steps=seek_steps(role), env=beside_a_preview(case))
    try:
        case.held(run, PREVIEW_REPLAYED, what)
        text = text_of(run)
        told["seeks"]["replays"] = seek_refused(case, run, what, context.answers["replay_seek"])
        said = [REPLAY_RECORD.match(line.strip()) for _, line in run.log
                if line.startswith("HSTREAM_TELEMETRY_REPLAY ")]
        assert len(said) == 1 and said[0] and said[0].groups() == ("tracks", run_id), (
            name + what, "the replay's record",
            [line for _, line in run.log if line.startswith("HSTREAM_TELEMETRY_REPLAY")])
        assert "MIGraphX cache" not in text, (name + what, "a replay asked the model cache")
        assert "HSTREAM_TELEMETRY manifest=" not in text, (
            name + what, "a recording by a launch that names no directory")
        counts, unsought = last_counts(run), last_counts(recorded)
        assert counts and counts == unsought and counts[1] > 0, (
            name + what, "the last record's counts and those of the replay that records", counts, unsought)
        told["draws"] = shown(name + what, [line for _, line in run.log], role)
    except BaseException:
        print(text_of(run), file=sys.stderr)
        raise
    source.unlink()
    told["changed"] = case.close()
    print(json.dumps(told), flush=True)


def telemetry_preview_seek_case(context, name):
    """A seek sent into a run beside a preview that records, which neither program carries out.

    A run with the render sink that detects and is given a telemetry directory is sent a seek once its window
    has drawn. The program answers once, in its own words (ANSWERS), and says nothing else of a seek. The
    run plays on to its limit: the pairs from nought with no gap, each one period after the one before, and
    one recording that is closed complete, with a sample for each pair at the pair's time: a recording holds
    one run from its start to its end.
    """
    case, harness, role = Case(context, name), lifecycle(), context.role
    recordings = context.directory / (name + "-" + role + "-recordings")
    private = "--options=pipeline.ds-playtracker.private-properties."
    run = case.launch(
        case.line(context.cli, "RENDER", "-t=%s" % PREVIEW_REPLAYED, *PREVIEW, previews().SOUND,
                  private + "telemetry-db-dir=" + str(recordings), private + "telemetry-game-id=" + context.game),
        seek_steps(role), env=beside_a_preview(case))
    try:
        times, observed = case.held(run, PREVIEW_REPLAYED)
        answer = seek_refused(case, run, "", ANSWERS[context.role]["preview_seek"]["records"])
        draws = shown(name, [line for _, line in run.log], role)
        database = case.announced(run)
        assert database.parent == recordings, (name, "where the run recorded", database)
        (_, complete, outcome, sample_count), samples, tracks, _, _ = harness.telemetry_run(database)
        assert (complete, outcome, sample_count) == (1, "end-of-stream", len(times)), (
            name, "the recording is not one complete run of the pairs reported", complete, outcome, sample_count,
            len(times))
        assert samples == [moment - times[0] for moment in times], (name, "the samples' times", samples[:4], times[:4])
        assert tracks == observed > 0, (name, "the tracks and the last record's", tracks, observed)
        changed = case.close()
        print(json.dumps(dict(case=name, role=role, exit=run.code, frames=len(times), seek=answer, draws=draws,
                              changed=changed)), flush=True)
    except BaseException:
        print(text_of(run), file=sys.stderr)
        raise


def recording_ends_early_case(context, name):
    """A replay with no limit, of a recording that ends before the cameras do, beside a preview.

    The desktop's Play gives a replay no limit, and both programs then give the reader they share the
    cameras' end. A recording that does not reach it is refused by that reader as the replay's element takes
    its first format, in both programs: the graph has started by then, the preview is armed and the program
    has announced a recording of its own. The run ends with the program's status and the reader's words in
    the program's line, plays no pair and shows no picture; the recording it began is left not complete,
    marked failed, with no sample; no claim is left, and the game holds what a playback leaves in it and
    nothing else. What the launch left is printed before any of that is held.
    """
    case, role = Case(context, name), context.role
    answers = ANSWERS[context.role]["ends_early"]
    own = Replays(case, context.cli, context.application)
    source, run_id = own.record()
    recordings = context.directory / ("%s-%s-replayed" % (name, role))
    private = "--options=pipeline.ds-playtracker.private-properties."
    # The game as the recording left it, before the launch that is refused: its saved state, path by path, and
    # the names its own directory holds.
    harness = lifecycle()
    state_before = harness.saved_state(case.root, context.game)
    names_before = sorted(path.name for path in case.game.iterdir())
    run = case.launch(
        case.line(context.cli, "RENDER", "--require-telemetry-replay", "--options=telemetry.reuse.mode=tracks",
                  "--options=telemetry.reuse.database=" + source.name, "--options=telemetry.reuse.run_id=" + run_id,
                  *PREVIEW, previews().SOUND, private + "telemetry-db-dir=" + str(recordings),
                  private + "telemetry-game-id=" + context.game),
        env=beside_a_preview(case))
    try:
        text = text_of(run)
        # What the run left, said before it is held to anything.
        announced = [line.split("manifest=", 1)[1].strip() for _, line in run.log
                     if line.startswith("HSTREAM_TELEMETRY manifest=")]
        left = {}
        for database in sorted(recordings.glob("*.db")) if recordings.is_dir() else []:
            try:
                held = recording(database)
                left[database.name] = [held.completed, held.outcome, len(held.frames())]
            except Exception as error:  # A file that is no recording yet is said as what the reader says of it.
                left[database.name] = str(error)[:200]
        said = [line.strip() for _, line in run.log if "Telemetry replay" in line or line.startswith("ERROR from")]
        state_after = harness.saved_state(case.root, context.game)
        names_after = sorted(path.name for path in case.game.iterdir())
        state_changed = sorted(path for path in set(state_before) | set(state_after)
                               if state_before.get(path) != state_after.get(path))
        print(json.dumps(dict(left=name, role=role, status=run.code, said=said[:4], pairs=len(case.pairs(run)),
                              announced=len(announced), recordings=left, claimed=case.claimed(),
                              state_changed=state_changed,
                              game_new=sorted(set(names_after) - set(names_before)),
                              game_gone=sorted(set(names_before) - set(names_after)),
                              directory_made=recordings.is_dir(),
                              lines=[line.strip()[:160] for _, line in run.log
                                     if line.startswith(("HSTREAM_TELEMETRY", "HSTREAM_PREVIEW", "HSTREAM_AMD_"))][:12])),
              file=sys.stderr, flush=True)
        assert run.code == answers["code"], (name, "the status of a replay that ends early", run.code, text[-2000:])
        lines = [line.strip() for _, line in run.log]
        assert answers["words"] in lines, (name, "the reader's words", answers["words"], text[-2000:])
        assert "MIOpen Error" not in text, (name, "MIOpen could not keep its kernels")
        assert not case.pairs(run), (name, "a refused replay played", len(case.pairs(run)))
        assert not any(line.startswith("HSTREAM_AMD_COMPLETE ") for line in lines), (
            name, "a refused replay said a last record")
        # The replay was opened and the preview armed, under the program's first request, and no picture was
        # shown: where the run says what its window drew, it drew none.
        replayed = [REPLAY_RECORD.match(line) for line in lines if line.startswith("HSTREAM_TELEMETRY_REPLAY ")]
        assert len(replayed) == 1 and replayed[0] and replayed[0].groups() == ("tracks", run_id), (
            name, "the replay's record", replayed)
        view = previews()
        armed = [line for line in lines if line.startswith(view.answer("program", "activated", first_request(role)))]
        assert len(armed) == 1, (name, "the preview was not armed once", armed)
        assert not any(line.startswith("HSTREAM_PREVIEW channel=") and " status=ready " in line for line in lines), (
            name, "a refused replay showed a picture")
        drawn = [line for line in lines if line.startswith("HSTREAM_AMD_PREVIEW_DRAWN ")]
        assert all(" pictures=0 " in line + " " for line in drawn), (name, "a refused replay drew pictures", drawn)
        # The run's own recording, begun before the reader refuses: one, not complete, marked failed, with no
        # sample.
        assert len(announced) == 1, (name, "the recording a refused replay announced", announced)
        assert sorted(left.values()) == [[0, "failed", 0]], (name, "the recording a refused replay left", left)
        assert not case.claimed() and not run.left, (name, "what a refused replay left", case.claimed(), run.left)
        assert not set(names_after) ^ set(names_before), (
            name, "the game's own directory is not as it was", names_before, names_after)
        source.unlink()
        changed = case.close()
        print(json.dumps(dict(case=name, role=role, exit=run.code, recordings=left, changed=changed)), flush=True)
    except BaseException:
        print(text_of(run), file=sys.stderr)
        raise


def recording_off_preview_case(context, name):
    """A desktop's launch that switches its recording off, beside a preview.

    The desktop's Play with the recording's box unchecked sends its own choice
    (`hstream_ui.job.capture_telemetry=false`) with a line that still names a telemetry directory, or over a
    game whose settings hold one. Played twice, once with the directory in an overlay the line names and once
    with it on the line (no launch here has it in the game's own settings: amd_recording_launch_test holds
    that layer by a row): the run plays its pairs and shows Program in the desktop's window, says no
    recording, and makes neither a database nor the directory. The one application says in one line that the
    launch records nothing, with the key and the directory; the launcher says nothing of it.
    """
    case, role = Case(context, name), context.role
    private = "--options=pipeline.ds-playtracker.private-properties."
    told = dict(case=name, role=role, runs={})
    # The desktop's kind of launch: its number is this process's, which is the launch's parent, and it sends
    # its selection of layers.
    env = beside_a_preview(case, {"HSTREAM_UI_PARENT_PID": str(os.getpid()), "HSTREAM_UI_PREVIEW_OVERLAYS": ""})
    for kind in ("overlay", "line"):
        directory = context.directory / ("%s-%s-%s-recordings" % (name, role, kind))
        words = ["--options=hstream_ui.job.capture_telemetry=false", private + "telemetry-game-id=" + context.game]
        if kind == "overlay":
            overlay = context.directory / ("%s-%s-overlay.yaml" % (name, role))
            overlay.write_text(json.dumps({
                "hstream_ui": {"job": {"capture_telemetry": True}},
                "pipeline": {"ds-playtracker": {"private-properties": {"telemetry-db-dir": str(directory)}}}}) + "\n")
            words = ["--settings-overlay", str(overlay)] + words
        else:
            words.append(private + "telemetry-db-dir=" + str(directory))
        run = case.launch(case.line(context.cli, "RENDER", "-t=%s" % REPLAYED, *PREVIEW, previews().SOUND, *words),
                          env=env)
        what = " (a directory %s)" % ("in an overlay the line names" if kind == "overlay" else "on the line")
        try:
            times, _ = case.held(run, REPLAYED, what)
            draws = shown(name + what, [line for _, line in run.log], role)
            lines = [line.strip() for _, line in run.log]
            assert not any(line.startswith("HSTREAM_TELEMETRY manifest=") for line in lines), (
                name + what, "a launch that records nothing said a recording")
            assert not directory.exists(), (name + what, "the directory was made", str(directory))
            said = [line for line in lines if line.startswith("AMD session: this launch records no telemetry")]
            wanted = [SWITCHED_OFF % directory] if ANSWERS[context.role]["switched_off"] else []
            assert said == wanted, (name + what, "what the launch says of its recording", said, wanted)
            told["runs"][kind] = dict(exit=run.code, frames=len(times), draws=draws, said=len(said))
        except BaseException:
            print(text_of(run), file=sys.stderr)
            raise
    told["changed"] = case.close()
    print(json.dumps(told), flush=True)


def telemetry_only_preview_managed_case(context, name):
    """A managed run for the telemetry alone under a preview: the desktop's Play with every export off and
    the recording's box checked.

    Program with the render sink alone under the finalizer, which publishes the play tracker's database into
    the game and nothing else, and leaves no claim and no working directory. The line names the one
    structural file, as the desktop's does, and the preview shows Program in the desktop's window.
    """
    case = Case(context, name)
    managed = ManagedReplay(case, context.cli, context.application, None, None, "-c", str(context.structural),
                            *BESIDE.words, alone=True, beside=BESIDE)
    print(json.dumps(dict(left=name, **managed_left(managed))), file=sys.stderr, flush=True)
    artifacts, number = managed.published(None, None, "")
    try:
        configuration = stored_configuration(case, artifacts["telemetry"])
        assert configuration["resolved"]["hstream_ui"]["job"]["capture_telemetry"] is True, name
        # What the stored configuration says of the launch, by the program that wrote it. The times of a managed
        # run's pairs are in its own log, which goes with its working directory: the launcher's first sample is
        # held to the start alone here, as in the run without a preview.
        requested = int(Fraction(context.start) * 10**9)
        first = configuration["launch"].get("first-sample-time-ns", requested)
        envelope_held(case, configuration, context.role, [first])
        assert 0 <= first - requested < context.period, (name, "the first sample", first, requested)
        told = dict(case=name, role=context.role, exit=managed.run.code, number=number, frames=managed.frames,
                    published=sorted(artifacts), **managed_told(managed))
        artifacts["telemetry"].unlink()
        changed = case.close(also=managed.leaves())
        told["changed"] = [path for path in changed if not path.startswith("hstream-job-")]
        print(json.dumps(told), flush=True)
    except BaseException:
        print(managed.text(), file=sys.stderr)
        raise


def archives_preview_managed_case(context, name):
    """A managed run into an archive beside a preview: the desktop's Play with an export on.

    Program that detects and records, into the 4K copy under the finalizer, with the render sink beside the
    archive. The finalizer publishes the archive, its sidecar and the run's recording under the game's next
    number and leaves no claim and no working directory; the archive holds a picture for each sample, with
    the camera's sound, and the preview shows Program in the desktop's window. With the launcher beside the
    one application both play the same run under one compiled detector (a launch of the launcher's comes
    first, and the application's run finds its entry: one line of its model cache, a hit by the launcher's
    key), the launcher's archive at the bitrate the application says it writes at: the two published archives
    are the same by the archive comparer, and the two published recordings the same to the bit.
    """
    case, harness = Case(context, name), lifecycle()
    words = [*PREVIEW, previews().SOUND]
    held_to_launcher = context.application and context.launcher
    told = dict(case=name, role=context.role)
    keys = []
    if held_to_launcher and context.compiles:
        # The launcher's compiled detector is the one both play with (the lifecycle harness's account of why):
        # a launch of the launcher's makes or finds its entry and says its key, before the application asks.
        probe = case.launch(case.line(context.launcher, "FAKE", "-t=0.02"), application=False)
        keys = rest.model_keys(probe)
        assert probe.code == 0 and len(keys) == 1, (name, "the launcher's model cache key", probe.code, keys,
                                                    text_of(probe)[-2000:])
    own = ManagedReplay(case, context.cli, context.application, None, None, *words, beside=BESIDE)
    print(json.dumps(dict(left=name, **managed_left(own))), file=sys.stderr, flush=True)
    artifacts, number = own.published(None, None, " (by the %s)" % context.role)
    told.update(exit=own.run.code, number=number, frames=own.frames,
                published=sorted(path.name for path in artifacts.values()), **managed_told(own))
    leaves = own.leaves()
    if held_to_launcher:
        # The application asked its cache for the launcher's key, found the entry and compiled nothing.
        rest.one_detector(case, keys, own.printed.lines(), " (by the one application)")
        bitrate = own.bitrate()
        theirs = ManagedReplay(case, context.launcher, False, None, None, LAUNCHERS_BITRATE + str(bitrate), *words,
                               beside=BESIDE)
        their_artifacts, their_number = theirs.published(None, None, " (by the launcher)")
        assert their_number == number + 1 and theirs.bitrate() == bitrate, (
            name, "the launcher's run", their_number, number, theirs.bitrate(), bitrate)
        differ = harness.recordings_differ(artifacts["telemetry"], their_artifacts["telemetry"])
        assert differ is None, (name, "the two programs' published recordings are not the same", differ)
        differ = context.compare(kept_apart(context, case, "one", artifacts),
                                 kept_apart(context, case, "launcher", their_artifacts), MANAGED_KIND)
        assert differ is None, (name, "the two programs' published archives are not the same", differ)
        told.update(equal_to_the_launchers=True, bitrate_kbps=bitrate,
                    launchers=sorted(path.name for path in their_artifacts.values()))
        leaves += theirs.leaves()
        artifacts = dict(artifacts, **{"their " + kind: path for kind, path in their_artifacts.items()})
    for path in artifacts.values():
        path.unlink()
    changed = case.close(also=leaves)
    assert all(left in changed for left in leaves), (name, "the receipts and the publication's lock", changed)
    told["changed"] = [path for path in changed if not path.startswith("hstream-job-")]
    print(json.dumps(told), flush=True)


def preview_discard_case(context, name):
    """A recording beside a preview and the sink that discards (`RENDER,FAKE`), a line the desktop does not send.

    Three launches: one that names a telemetry directory, one that replays a recording's tracks, and a
    managed run for the telemetry alone. The launcher plays each as it plays the same launch with the render
    sink alone. The one application's start-up refuses each by name before it claims the game: status 78,
    the refusal's one line, no pair, no recording, no claim; and for the two launches that no finalizer runs
    the game's saved state is as it was, by every path's bytes and time.
    """
    case, harness, role = Case(context, name), lifecycle(), context.role
    refuses = ANSWERS[context.role]["discards"]
    private = "--options=pipeline.ds-playtracker.private-properties."
    words = [*PREVIEW, previews().SOUND]
    own = Replays(case, context.cli, context.application)
    source, run_id = own.record()
    told = dict(case=name, role=role, runs={})

    def refused(run, kind, text):
        wanted = REFUSED_AT_THE_START % refuses[kind]
        assert run.code == 78, (name, kind, "the status of a line the start-up refuses", run.code, text[-2000:])
        assert wanted in [line.strip() for line in text.splitlines()], (name, kind, "the refusal's line", wanted,
                                                                         text[-2000:])
        assert "HSTREAM_AMD_FRAME " not in text and "HSTREAM_TELEMETRY manifest=" not in text, (
            name, kind, "a refused line played or recorded")
        assert not case.claimed() and not run.left, (name, kind, "what a refused line left", case.claimed(), run.left)

    # A telemetry directory the launch names.
    recordings = context.directory / ("%s-%s-recordings" % (name, role))
    before = harness.saved_state(case.root, context.game)
    run = case.launch(
        case.line(context.cli, "RENDER,FAKE", "-t=%s" % REPLAYED, *words,
                  private + "telemetry-db-dir=" + str(recordings), private + "telemetry-game-id=" + context.game),
        env=beside_a_preview(case))
    try:
        if refuses:
            refused(run, "recorded", text_of(run))
            assert not recordings.exists(), (name, "a refused line made its directory")
            assert harness.saved_state(case.root, context.game) == before, (name, "the game is not as it was")
            told["runs"]["recorded"] = dict(exit=run.code, refused=True)
        else:
            times, observed = case.held(run, REPLAYED, " (a telemetry directory)")
            shown(name, [line for _, line in run.log], role)
            held = recording(case.announced(run))
            assert (held.completed, held.outcome) == (1, "end-of-stream") and len(held.frames()) == len(times), (
                name, held.told(), len(times))
            told["runs"]["recorded"] = dict(exit=run.code, frames=len(times))
    except BaseException:
        print(text_of(run), file=sys.stderr)
        raise
    # A replay of the recording's tracks.
    before = harness.saved_state(case.root, context.game)
    run, recordings = own.replay(source, run_id, "tracks", *words, sinks="RENDER,FAKE", env=beside_a_preview(case))
    try:
        if refuses:
            refused(run, "replayed", text_of(run))
            assert not recordings.exists(), (name, "a refused line made its directory")
            assert harness.saved_state(case.root, context.game) == before, (name, "the game is not as it was")
            told["runs"]["replayed"] = dict(exit=run.code, refused=True)
        else:
            replay_held(case, run, recordings, source, run_id, "tracks", " (a replay)")
            shown(name, [line for _, line in run.log], role)
            told["runs"]["replayed"] = dict(exit=run.code, frames=len(case.pairs(run)))
    except BaseException:
        print(text_of(run), file=sys.stderr)
        raise
    # A managed run for the telemetry alone.
    managed = ManagedReplay(case, context.cli, context.application, None, None, *words, alone=True,
                            beside=BESIDE_THE_DISCARD_SINK)
    leaves, published = managed.leaves(), []
    if refuses:
        text = managed.text()
        try:
            refused(managed.run, "managed", text)
            assert set(case.game.iterdir()) == managed.before, (name, "a refused run published")
            import yaml
            record = case.game / "_hockeymon" / managed.receipt_name
            state = yaml.safe_load(record.read_text())["state"] if record.exists() else None
            assert state != "complete", (name, "the receipt of a refused run", state)
        except BaseException:
            print(text, file=sys.stderr)
            raise
        told["runs"]["managed"] = dict(exit=managed.run.code, refused=True)
    else:
        artifacts, number = managed.published(None, None, " (a managed run)")
        published += artifacts.values()
        told["runs"]["managed"] = dict(exit=managed.run.code, number=number, frames=managed.frames)
    for path in [source, *published]:
        path.unlink()
    changed = case.close(also=leaves)
    told["changed"] = [path for path in changed if not path.startswith("hstream-job-")]
    print(json.dumps(told), flush=True)


# ---------------------------------------------------------------------------------------------------------
# The settings' launches beside a preview: the rink map on an archive, a camera framed by the rink map, a
# detector that passes frames by, and an archive at the AMD launcher's own bitrate key.

# The desktop's Rink checkbox, as its launch's environment has it, and what a run says of the map then: once
# that the map is ready for the run the desktop named, and Program's channel once, of the first picture it
# converts, that its map is drawn (AmdPreviewCases.py).
PREVIEWS_MAP = {"HSTREAM_UI_PREVIEW_RINK_MAP": "1", "HSTREAM_UI_PREVIEW_RINK_MAP_RUN": "7",
                "HSTREAM_UI_PREVIEW_RINK_MAP_SIZE": "compact", "HSTREAM_UI_PREVIEW_RINK_MAP_POSITION": "upper-right"}
MAP_READY = "HSTREAM_RINK_MAP status=ready teams=unknown run=7"
# Hugin's tool, which a load of the game's rink map runs, and the name a launch may give another by
# (stitching/HuginProject.cpp).
HUGINS_TOOL, TOOL_NAMED_BY = "pano_trafo", "HM_PANO_TRAFO"


def settings_beside_a_preview_case(context, name):
    """One of the settings' cases (AmdRestCases.py) with a preview on every line of it.

    The case is the settings' own, played with a preview its context carries: every line of it has the render
    sink beside its sinks and the desktop's window for Program, shown from the launch on, into no window and
    with the sound to the device that plays nothing. It is held as the settings' file holds it, by both
    programs and, with the launcher beside the one application, to the launcher's archives and recordings; and
    every launch of it that plays to its end is held to its preview as well: Program's channel said once that
    its window drew a first picture, under the request of the program that made the launch, and the run said
    at its end that the window drew pictures. Under the finalizer, whose reading of its program's lines need
    not have the last of them, the first picture alone. A launch that is refused shows nothing and is held to
    nothing of a preview. After the case's own line, what each launch's preview showed is printed.
    """
    plain = name[:-len("_preview")]
    beside = Beside()
    context.beside = beside
    try:
        rest.play_case(context, plain)
    finally:
        context.beside = None
    # A case whose every launch is refused has no preview to hold; any other held one for each launch it played.
    assert beside.seen or plain == "rink_framing_unmapped", (name, "no launch of the case was held to its preview")
    print(json.dumps(dict(case=name, role=context.role, of=plain, previews=beside.seen)), flush=True)


def counted_tool(context, directory, tag):
    """A script in the place of Hugin's tool that counts how often it is run and then is the tool: a launch is
    given it by the name the library reads (HM_PANO_TRAFO). A stand-in program asks it for nothing but to have
    been run. Returns the script and a function that says how many runs it counted so far."""
    runs, script = Path(directory) / (tag + ".runs"), Path(directory) / (tag + ".tool")
    lines = ["#!/bin/sh", "echo run >> '%s'" % runs]
    if context.compiles:
        real = "/usr/bin/" + HUGINS_TOOL
        real = real if os.access(real, os.X_OK) else shutil.which(HUGINS_TOOL)
        assert real, ("the case needs Hugin's tool", HUGINS_TOOL)
        lines.append("exec '%s' \"$@\"" % real)
    script.write_text("\n".join(lines) + "\n")
    script.chmod(0o755)
    return script, lambda: len(runs.read_text().splitlines()) if runs.exists() else 0


def rink_maps_preview_case(context, name):
    """The game's rink map on a launch's archive and on its preview: how often the launch loads the map.

    Four launches into the Program archive beside a preview: with neither map, with the map on the archive
    (`output.rink-map`), with the desktop's map on the preview (its Rink checkbox), and with both. Each is
    given a script in the place of Hugin's tool that counts its runs, which is how a load of the game's map
    shows. Held: a launch with neither runs the tool not at all; one with the archive's map, one with the
    preview's and one with both run it equally often, so a launch with both maps loads the game's map once.
    With the preview's map the run says once that the map is ready for the run the desktop named, and
    Program's channel once that its map is drawn; without it neither is said. With the archive's map the
    archive has the map's panel, its lines and its players; with the preview's map alone the archive is the
    plain launch's. With the launcher beside the one application the launcher makes the four launches first,
    held the same, and the two programs' archives of the launch with both maps are the same by the archive
    comparer.
    """
    case = Case(context, name)
    dimensions = rest.rink_dimensions(case)
    held_to_launcher = context.application and context.launcher
    limit = Fraction("0.1")
    kind = "program"
    launches_made = (("neither", False, False), ("archives", True, False), ("previews", False, True),
                     ("both", True, True))

    def four(cli, application, whose):
        role = "one" if application else "launcher"
        made, runs = {}, {}
        for tag, archives, previews_map in launches_made:
            what = " (%s, %s)" % (tag, whose)
            directory = context.directory / ("%s-%s-%s-%s" % (name, context.role, whose, tag))
            directory.mkdir()
            tool, counted = counted_tool(context, directory, "tool")
            env = beside_a_preview(case, {TOOL_NAMED_BY: str(tool), **(PREVIEWS_MAP if previews_map else {})})
            line = case.line(cli, "RENDER," + rest.sinks_of([kind]), "-t=" + rest.spelled(limit),
                             *rest.archive_words(directory, [kind]), *rest.map_words(archives), *PREVIEW,
                             previews().SOUND)
            run = case.launch(line, application=application, env=env)
            try:
                times, _ = case.held(run, limit, what)
                shown(name + what, [line for _, line in run.log], role)
                said = [line.strip() for _, line in run.log]
                unavailable = [line for line in said
                               if line.startswith((rest.MAP_RECORD, "HSTREAM_RINK_MAP status=unavailable"))]
                assert not unavailable, (name, what, "a map could not be loaded", unavailable)
                ready = [line for line in said if line.startswith("HSTREAM_RINK_MAP status=")]
                drawn = [line for line in said if line.startswith("HSTREAM_RINK_MAP_FRAME ")]
                wanted = ([MAP_READY], [(previews().MAP_DRAWN % "program").strip()]) if previews_map else ([], [])
                assert (ready, drawn) == wanted, (name, what, "what the run says of the preview's map", ready, drawn)
                context.archive(directory / rest.ARCHIVE_FILES[kind], len(times))
            except BaseException:
                print(text_of(run), file=sys.stderr)
                raise
            made[tag], runs[tag] = (directory, run), counted()
        # What the launches loaded, said before it is held.
        print(json.dumps(dict(counted=name, whose=whose, tool_runs=runs)), file=sys.stderr, flush=True)
        assert runs["neither"] == 0, (name, whose, "a launch with no map ran Hugin's tool", runs)
        assert runs["archives"] > 0, (name, whose, "a launch with the archive's map ran Hugin's tool not at all", runs)
        assert runs["previews"] == runs["archives"], (
            name, whose, "the preview's map is not loaded as often as the archive's", runs)
        assert runs["both"] == runs["archives"], (
            name, whose, "a launch with both maps does not load the game's map once", runs)
        measures = {}
        for tag, archives, _ in launches_made[1:]:
            measured = context.map_measures(made[tag][0] / rest.ARCHIVE_FILES[kind],
                                            made["neither"][0] / rest.ARCHIVE_FILES[kind], dimensions)
            rest.map_held(name + " (%s, %s)" % (tag, whose), kind, measured, drawn=archives)
            measures[tag] = measured
        return made, runs, measures

    told = dict(case=name, role=context.role)
    their = None
    if held_to_launcher:
        their = four(context.launcher, False, "launcher")
        told["launchers_tool_runs"] = their[1]
    made, runs, measures = four(context.cli, context.application, context.role)
    if held_to_launcher:
        # Each of the application's launches found the launcher's compiled detector and compiled none.
        keys = rest.model_keys(their[0]["both"][1])
        for tag, (_, run) in made.items():
            rest.one_detector(case, keys, rest.said_by(run), " (%s)" % tag)
    told.update(exit=made["both"][1].code, frames=len(case.pairs(made["both"][1])), tool_runs=runs, maps=measures)
    if held_to_launcher:
        differ = context.compare(made["both"][0], their[0]["both"][0], kind)
        assert differ is None, (name, "the two programs' archives of the launch with both maps are not the same",
                                differ)
        told["equal_to_the_launchers"] = True
    told["changed"] = case.close()
    print(json.dumps(told), flush=True)


def settings_preview_alone_case(context, name):
    """A preview that stands alone beside a recording the launch makes, framed and with an interval.

    The desktop's Play with no output checked: the render sink alone, a telemetry directory, and one of the
    two settings that need no archive. Framed by the game's rink map with all three adjustments, the run says
    that the map is prepared and then that its frames are of the map's calibration, and its recording has, for
    every sample with a camera, the frame it framed with as `program` and the native policy's as
    `program-native`. With an interval of one, the recording has detections on every other sample and none
    between, and tracks on every sample from the fourth on. Each launch shows Program in the desktop's window.
    With the launcher beside the one application both make each launch under one compiled detector, and the
    two recordings of each are the same to the bit.
    """
    case = Case(context, name)
    held_to_launcher = context.application and context.launcher
    limit = Fraction("0.251")
    private = "--options=pipeline.ds-playtracker.private-properties."
    settings = dict(
        framed=["--options=" + rest.RINK_CAMERA + "enable=1",
                *("--options=" + rest.RINK_CAMERA + setting + "=1"
                  for setting in ("anticipate", "frame-goals", "adaptive-zoom"))],
        interval=["--options=pipeline.primary-gie.interval=1"])

    def play(cli, application, kind, whose):
        role = "one" if application else "launcher"
        what = " (%s, %s)" % (kind, whose)
        label = "lifecycle-alone-" + kind
        recordings = context.directory / ("%s-%s-%s-%s" % (name, context.role, kind, whose))
        line = case.line(cli, "RENDER", "-t=" + rest.spelled(limit), *PREVIEW, previews().SOUND,
                         private + "telemetry-db-dir=" + str(recordings), private + "telemetry-game-id=" + label,
                         *settings[kind])
        run = case.launch(line, application=application, env=beside_a_preview(case))
        try:
            times, _ = case.held(run, limit, what)
            draws = shown(name + what, [line for _, line in run.log], role)
            database = recordings / (label + "_telemetry-1.db")
            assert case.announced(run, what) == database, (name, what, "the database", database)
            said = [line.split()[1] for _, line in run.log if line.startswith("HSTREAM_RINK_CAMERA ")]
            if kind == "framed":
                assert said == ["status=prepared", "status=ready"], (
                    name, what, "what the play tracker said of the map", said)
                paired, apart = rest.framed_recording(case, database, len(times), name + what)
                held = dict(framed=paired, apart=apart)
            else:
                assert not said, (name, what, "a run that does not frame said of the map", said)
                kept = recording(database)
                assert (kept.completed, kept.outcome) == (1, "end-of-stream") and len(times) >= 8, (
                    name, what, kept.told())
                counted = kept.query(
                    "SELECT sample_id, detection_count, track_count FROM frames WHERE run_id = ? ORDER BY sample_id",
                    kept.run)
                assert [sample for sample, _, _ in counted] == list(range(1, len(times) + 1)), (name, what, counted)
                # Every other pair is passed by; which of the two the first sample is comes from the graph.
                phase = next((sample % 2 for sample, detections, _ in counted if detections), None)
                assert phase is not None, (name, what, "no sample carries a detection", counted)
                read = [detections for sample, detections, _ in counted if sample % 2 == phase]
                passed_by = [detections for sample, detections, _ in counted if sample % 2 != phase]
                assert max(passed_by) == 0 and max(read) > 0, (name, what, "the pairs passed by", counted)
                carried = [tracks for sample, _, tracks in counted if sample >= 4]
                assert carried and min(carried) > 0, (name, what, "the tracks over the pairs passed by", counted)
                held = dict(read=len(read), passed=len(passed_by))
        except BaseException:
            print(text_of(run), file=sys.stderr)
            raise
        return database, run, line, dict(frames=len(times), draws=draws, **held)

    told = dict(case=name, role=context.role, runs={})
    for kind in ("framed", "interval"):
        their = None
        if held_to_launcher:
            their = play(context.launcher, False, kind, "launcher")
        database, run, _, held = play(context.cli, context.application, kind, context.role)
        told["runs"][kind] = dict(exit=run.code, **held)
        if held_to_launcher:
            # The application's launch found the launcher's compiled detector and compiled none.
            rest.one_detector(case, rest.model_keys(their[1]), rest.said_by(run), " (%s)" % kind)
            differ = (rest.framed_recordings_differ if kind == "framed" else lifecycle().recordings_differ)(
                database, their[0])
            assert differ is None, (name, kind, "the two programs' recordings beside a preview alone are not the same",
                                    differ)
            told["runs"][kind]["equal_to_the_launchers"] = True
    told["changed"] = case.close()
    print(json.dumps(told), flush=True)


def settings_preview_discard_case(context, name):
    """A framed camera and a detector's interval beside a preview and the sink that discards (`RENDER,FAKE`), a
    line the desktop does not send.

    Two launches. The launcher plays each as it plays the same launch with the render sink alone: the framed
    one says that the map is prepared and then ready, and each shows Program in the desktop's window. The one
    application's start-up refuses each by name before it claims the game: status 78, the refusal's one line
    and no other, no pair, no claim, and the game's saved state as it was, by every path's bytes and time.
    """
    case, harness, role = Case(context, name), lifecycle(), context.role
    refuses = ANSWERS[role]["discards"]
    limit = Fraction("0.251")
    settings = dict(
        framed=["--options=" + rest.RINK_CAMERA + "enable=1",
                *("--options=" + rest.RINK_CAMERA + setting + "=1"
                  for setting in ("anticipate", "frame-goals", "adaptive-zoom"))],
        interval=["--options=pipeline.primary-gie.interval=1"])
    told = dict(case=name, role=role, runs={})
    for kind in ("framed", "interval"):
        what = " (%s)" % kind
        before = harness.saved_state(case.root, context.game)
        run = case.launch(case.line(context.cli, "RENDER,FAKE", "-t=" + rest.spelled(limit), *PREVIEW,
                                    previews().SOUND, *settings[kind]), env=beside_a_preview(case))
        text = text_of(run)
        try:
            if refuses:
                assert run.code == 78, (name, kind, "the status of a line the start-up refuses", run.code, text[-2000:])
                assert text == REFUSED_AT_THE_START % refuses[kind] + "\n", (name, kind, "the refusal's one line",
                                                                              text[-1500:])
                assert not case.claimed() and not run.left, (name, kind, "what a refused line left", run.left)
                assert harness.saved_state(case.root, context.game) == before, (name, kind,
                                                                                 "the game is not as it was")
                told["runs"][kind] = dict(exit=run.code, refused=True)
            else:
                times, _ = case.held(run, limit, what)
                draws = shown(name + what, [line for _, line in run.log], role)
                said = [line.split()[1] for _, line in run.log if line.startswith("HSTREAM_RINK_CAMERA ")]
                assert said == (["status=prepared", "status=ready"] if kind == "framed" else []), (
                    name, kind, "what the play tracker said of the map", said)
                told["runs"][kind] = dict(exit=run.code, frames=len(times), draws=draws)
        except BaseException:
            print(text, file=sys.stderr)
            raise
    told["changed"] = case.close()
    print(json.dumps(told), flush=True)


def play_case(context, name):
    if name == "telemetry_preview":
        telemetry_preview_case(context, name)
    elif name in ("replay_preview_tracks", "replay_preview_detections", "replay_preview_paced"):
        replay_preview_case(context, name)
    elif name == "replay_preview_stop":
        replay_preview_stop_case(context, name)
    elif name == "replay_preview_pause":
        replay_preview_pause_case(context, name)
    elif name == "replay_preview_seek":
        replay_preview_seek_case(context, name)
    elif name == "telemetry_preview_seek":
        telemetry_preview_seek_case(context, name)
    elif name == "look_ahead_preview":
        # The recording cases' own, with a preview: the planned run shows Program in the desktop's window.
        rest.look_ahead_case(context, name, BESIDE)
    elif name == "recording_ends_early":
        recording_ends_early_case(context, name)
    elif name == "recording_off_preview":
        recording_off_preview_case(context, name)
    elif name == "telemetry_only_preview_managed":
        telemetry_only_preview_managed_case(context, name)
    elif name == "archives_preview_managed":
        archives_preview_managed_case(context, name)
    elif name == "replay_managed_preview":
        # The recording cases' own, with the render sink beside the 4K copy, and alone in the run for the
        # telemetry alone.
        rest.replay_managed_case(context, name, BESIDE)
    elif name == "look_ahead_managed_preview":
        rest.look_ahead_managed_case(context, name, BESIDE)
    elif name == "paced_stop":
        paced_stop_case(context, name)
    elif name == "preview_discard":
        preview_discard_case(context, name)
    elif name == "rink_maps_preview":
        rink_maps_preview_case(context, name)
    elif name == "settings_preview_alone":
        settings_preview_alone_case(context, name)
    elif name == "settings_preview_discard":
        settings_preview_discard_case(context, name)
    elif name in SETTINGS_CASES:
        settings_beside_a_preview_case(context, name)
    else:
        raise AssertionError(("recordings beside a preview", "no such case", name))


def main(arguments):
    if not arguments:
        print(__doc__, file=sys.stderr)
        return 2
    cli, words = os.path.abspath(arguments[0]), arguments[1:]
    # The role is the flag, not read from the program: the build file pairs each program with its flag.
    application = "--one" in words
    named = {}
    for word in words:
        for option in ("--launcher=", "--finalizer=", "--plan=", "--probe="):
            if word.startswith(option):
                named[option[2:-1]] = os.path.abspath(word[len(option):])
    # A start that names no case plays the recordings' cases beside a preview, or with `--settings` the settings'.
    cases = [word for word in words if not word.startswith("--")] or (
        SETTINGS_CASES if "--settings" in words else CASES)
    game = os.environ["HSTREAM_AMD_TEST_GAME_ID"]
    start = os.environ["HSTREAM_AMD_TEST_START_SECONDS"]
    with tempfile.TemporaryDirectory(prefix="amd-rest-preview-") as directory:
        context = Context(cli, application, game, start, directory, **named)
        for name in cases:
            play_case(context, name)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
