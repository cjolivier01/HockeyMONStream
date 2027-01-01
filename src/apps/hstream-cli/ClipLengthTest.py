#!/usr/bin/env python3
"""The frames a bounded run publishes, on either GPU backend.

    ClipLengthTest.py CLI FINALIZER PROBE

docs/gpu-backend-parity-design.md, "Which frames a bounded run holds": a run bounded to a length holds the frames
whose time from its first frame is less than the length, in every archive, with one telemetry sample for each and
audio of the same length. Each case here is a managed run of CLI on a saved game: the finalizer publishes what the
run wrote, and the published MP4s are read with PROBE, which uses media/Mp4VideoTrack and the audio reader. The
same file runs against the NVIDIA runner and against both AMD runners, so a count that passes on each is the same
count on each. A last run, started directly and writing nothing, says how its clip ended. Up to three more are
managed runs of a game with no saved state, which is calibrated first (calibrating_cases).

The game is HSTREAM_CLIP_TEST_GAME_ID under HM_GAME_DIR, from HSTREAM_CLIP_TEST_START_SECONDS. It must be a private
copy with a saved calibration: the runs publish into it, and what they publish is removed again. The start has to
be past zero: from zero the NVIDIA runner does not replace its first graph, and the case that holds the bound of
the graph which replaces a calibration's would hold nothing. It also has to leave a power of two of seconds between
itself and the end of the recording: the case of a limit that covers its clip starts within a second before the
next one, at 63.001 s from 60 s and at 4,095.002 s from 3,000 s.
"""
import json
import math
import os
import shutil
import sqlite3
import subprocess
import sys
import tempfile
from decimal import Decimal
from fractions import Fraction
from pathlib import Path

DETECTOR = "--options=pipeline.primary-gie.config-file=config_infer_yolov8_hockey_fp16.yaml"


def clip_frames(length, rate):
    """The rule: as many frames as lie less than `length` seconds after the first."""
    return math.ceil(Fraction(length) * rate)


def probe(tool, path, video_only=False):
    return json.loads(subprocess.check_output([tool] + (["--video"] if video_only else []) + [str(path)],
                                              text=True, timeout=120))


def recording_rate(tool, game_directory):
    """The rate the game's camera pairs run at: the slower of its chapters' rates, read from their headers."""
    chapters = [path for path in sorted(game_directory.iterdir())
                if path.suffix.lower() == ".mp4" and not path.name.startswith(game_directory.name + "-")]
    assert chapters, (str(game_directory), "the game has no camera chapters")
    rates = set()
    for chapter in chapters:
        track = probe(tool, chapter, video_only=True)
        rates.add(Fraction(track["fps_n"], track["fps_d"]))
    return min(rates)


def samples(database):
    """How many frames the one run of a telemetry database recorded, and whether it completed."""
    connection = sqlite3.connect("file:%s?mode=ro" % database, uri=True)
    try:
        assert connection.execute("PRAGMA integrity_check").fetchall() == [("ok",)], str(database)
        runs = connection.execute("SELECT completed, sample_count FROM runs").fetchall()
        assert len(runs) == 1 and runs[0][0] == 1, (str(database), runs)
        frames = connection.execute("SELECT count(*) FROM frames").fetchone()[0]
        assert frames == runs[0][1], (str(database), frames, runs)
        return frames
    finally:
        connection.close()


def published(game_directory, before):
    """What a run added to the game's own directory."""
    return sorted(set(os.listdir(game_directory)) - before)


def run_case(cli, finalizer, tool, game_directory, start, rate, case, sinks, bound, length, telemetry, work):
    """One managed run. Returns the frames each published archive holds and the telemetry's samples."""
    game = game_directory.name
    before = set(os.listdir(game_directory))
    arguments = [
        finalizer, "--game-dir", str(game_directory), "--new-run", "--",
        cli, "-g", game, "--enable-sources=URI-MULTIPLE", "--enable-sinks=" + sinks,
    ] + (["--start-time=" + start] if start else []) + [
        DETECTOR,
        # A managed run records by the shipped switch unless the game's saved job says otherwise. Say both.
        "--options=telemetry.enabled=%d" % telemetry,
        "--options=hstream_ui.job.capture_telemetry=%d" % telemetry,
    ] + bound
    environment = dict(os.environ, HM_GAME_DIR=str(game_directory.parent), HM_OUTPUT_WORK_DIR=str(work / case))
    run = subprocess.run(arguments, env=environment, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                         stderr=subprocess.STDOUT, text=True, timeout=1200)
    added = published(game_directory, before)
    try:
        assert run.returncode == 0, (case, run.returncode, run.stdout[-4000:])
        assert not (game_directory / "_hockeymon" / "game-operation.yaml").exists(), (case, "the game is still claimed")
        archives = [name for name in added if name.endswith(".mp4")]
        databases = [name for name in added if name.endswith(".db")]
        assert len(archives) == len(sinks.split(",")), (case, sinks, added)
        assert len(databases) == telemetry, (case, telemetry, added)
        # The finalizer names what it published, and that is what the game gained.
        announced = sorted(Path(line.split(" ", 1)[1].strip()).name for line in run.stdout.splitlines()
                           if line.startswith("Published "))
        assert announced == added, (case, announced, added)
        counts = {}
        frames = clip_frames(length, rate)
        period = Fraction(10**9) / rate
        for name in archives:
            video = probe(tool, game_directory / name)
            assert video["frames"] == frames, (case, name, video["frames"], frames, str(rate))
            assert video["video_start_ns"] == 0, (case, name, video)
            # The track is as long as its frames, to a tick of the container the runner wrote: the NVIDIA
            # runner's working file is Matroska, whose tick is a millisecond.
            assert abs(video["video_duration_ns"] - frames * period) <= 10**6 + 1000, (
                case, name, video, float(frames * period))
            # The audio is as long as the video, to within one AAC frame, and starts with it.
            assert "audio_rate" in video, (case, name, "no audio track")
            audio = Fraction(video["audio_end_sample"] - video["audio_first_sample"], video["audio_rate"]) * 10**9
            frame = Fraction(1024 * 10**9, video["audio_rate"])
            assert video["audio_first_sample"] == 0 and abs(audio - frames * period) <= frame, (
                case, name, video, float(audio), float(frames * period))
            counts[name] = frames
        recorded = None
        for name in databases:
            recorded = samples(game_directory / name)
            assert recorded == frames, (case, name, recorded, frames)
        print(json.dumps(dict(case=case, sinks=sinks, bound=bound, frames=counts, samples=recorded)), flush=True)
        return counts, recorded
    except BaseException:
        print(run.stdout[-6000:], file=sys.stderr)
        # The finalizer names the runner's own log, which is gone with the working directory after the test.
        for line in run.stdout.splitlines():
            log = Path(line.split("log: ", 1)[1].strip()) if line.startswith("Encoding job; log: ") else None
            if log and log.is_file():
                print("--- the end of %s ---" % log, file=sys.stderr)
                print(log.read_text(errors="replace")[-6000:], file=sys.stderr)
        raise
    finally:
        for name in added:
            path = game_directory / name
            if path.is_dir():
                shutil.rmtree(path, ignore_errors=True)
            else:
                path.unlink(missing_ok=True)


def refused_case(cli, finalizer, game_directory, start, case, sinks, bound, words, work):
    """One managed run that its runner refuses before it takes the game: the finalizer ends with a failure and
    publishes nothing, the runner's own log holds the refusal's words, and the game has neither a claim nor a
    calibration."""
    game = game_directory.name
    before = set(os.listdir(game_directory))
    arguments = [
        finalizer, "--game-dir", str(game_directory), "--new-run", "--",
        cli, "-g", game, "--enable-sources=URI-MULTIPLE", "--enable-sinks=" + sinks, "--start-time=" + start,
        DETECTOR, "--options=telemetry.enabled=0", "--options=hstream_ui.job.capture_telemetry=0",
    ] + bound
    environment = dict(os.environ, HM_GAME_DIR=str(game_directory.parent), HM_OUTPUT_WORK_DIR=str(work / case))
    run = subprocess.run(arguments, env=environment, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                         stderr=subprocess.STDOUT, text=True, timeout=1200)
    added = published(game_directory, before)
    # The finalizer names the runner's own log, which a run that failed leaves in its working directory.
    said = run.stdout
    for line in run.stdout.splitlines():
        log = Path(line.split("log: ", 1)[1].strip()) if line.startswith("Encoding job; log: ") else None
        if log and log.is_file():
            said += log.read_text(errors="replace")
    try:
        assert run.returncode != 0, (case, "the run was played", run.stdout[-4000:])
        assert words in said, (case, "the refusal's words", said[-6000:])
        assert added == [], (case, "a refused run published", added)
        state = game_directory / "_hockeymon"
        assert not (state / "game-operation.yaml").exists(), (case, "the game is still claimed")
        made = sorted(path.name for path in state.glob("mapping_*.tif")) + sorted(
            path.name for path in state.glob("rink_mask_*.png"))
        assert not made, (case, "a refused run calibrated the game", made)
        print(json.dumps(dict(case=case, sinks=sinks, bound=bound, refused=words)), flush=True)
    finally:
        for name in added:
            path = game_directory / name
            if path.is_dir():
                shutil.rmtree(path, ignore_errors=True)
            else:
                path.unlink(missing_ok=True)


def new_game(game_directory, work, case):
    """A game with no saved state, for a case of its own: a state directory that holds nothing, and links to
    the recordings of `game_directory`."""
    game = work / case / game_directory.name
    (game / "_hockeymon").mkdir(parents=True)
    for chapter in sorted(game_directory.iterdir()):
        if chapter.suffix.lower() == ".mp4" and not chapter.name.startswith(game_directory.name + "-"):
            (game / chapter.name).symlink_to(chapter.resolve())
    return game


def calibrating_cases(cli, finalizer, tool, game_directory, start, rate, backend, work, counts):
    """The managed runs of a game that is calibrated first. Returns how many were played.

    The shared application, which is NVIDIA's runner and on AMD the one application, calibrates in the graph the
    line asks for where the mask is of the first frame: it replaces that graph where the launch begins after the
    recording's start, and keeps it where the launch begins there. On AMD the one application refuses an archive
    on a graph it would keep, before it takes the game. The AMD launcher calibrates in passes of its own. Of the
    AMD programs the launcher's own (hstream-cli) and the one application play these runs; the launcher's
    streaming program plays none of them."""
    replaces = backend == "nvidia" or Path(cli).name == "hstream-cli-one"
    passes = backend == "amd" and Path(cli).name in ("hstream-cli", "hstream-cli-one")
    board = "--options=pipeline.hmplaycropper.show-scoreboard=0"
    first_frame = "--options=stitching.rink_mask_frame_time=auto"
    played = 0
    if replaces:
        # A game with no saved state and an automatic mask. The first graph calibrates and makes the mask, and
        # the graph that replaces it plays the bounded run: its archive holds the run's frames, not the pairs
        # that graph held when the limit came. The archive is the 4K copy, because NVIDIA's encoder refuses the
        # full Program picture of a first calibration.
        counts["owed_mask"] = run_case(
            cli, finalizer, tool, new_game(game_directory, work, "fresh"), start, rate, "owed_mask",
            "ENCODE_PROGRAM_4K_FILE", ["--time-limit=1", first_frame, board], "1", 0, work)
        played += 1
    if passes:
        # A new game whose mask is of the shipped time, with the telemetry: the calibration is made in passes of
        # their own, which discard, and the launch's own graph then plays the bounded run: one sample for each
        # frame of the archive.
        counts["owed_passes"] = run_case(
            cli, finalizer, tool, new_game(game_directory, work, "passes"), start, rate, "owed_passes",
            "ENCODE_PROGRAM_4K_FILE", ["--time-limit=1", board], "1", 1, work)
        # A new game from the recording's start, an automatic mask. The launcher plays the bounded run behind
        # its passes. The one application would keep the graph that calibrated and play on in it, with the
        # archive on it: its start-up refuses that run by name, and the game stays as new as it was.
        if replaces:
            refused_case(
                cli, finalizer, new_game(game_directory, work, "kept"), "0", "kept_mask", "ENCODE_PROGRAM_4K_FILE",
                ["--time-limit=1", first_frame, board],
                "an archive, a preview or the stitched monitor on a graph that calibrates and goes on playing", work)
        else:
            counts["kept_mask"] = run_case(
                cli, finalizer, tool, new_game(game_directory, work, "kept"), "0", rate, "kept_mask",
                "ENCODE_PROGRAM_4K_FILE", ["--time-limit=1", first_frame, board], "1", 0, work)
        played += 2
    return played


def clip_reason(cli, game_directory, start, bound, work, case="reason"):
    """What a run that writes nothing says of its clip end. The finalizer keeps a managed run's records to
    itself, so this one is started directly. Returns the run's output."""
    before = set(os.listdir(game_directory))
    arguments = [cli, "-g", game_directory.name, "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE",
                 "--start-time=" + start, DETECTOR, "--options=telemetry.enabled=0"] + bound
    environment = dict(os.environ, HM_GAME_DIR=str(game_directory.parent), HM_OUTPUT_WORK_DIR=str(work / case))
    run = subprocess.run(arguments, env=environment, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                         stderr=subprocess.STDOUT, text=True, timeout=1200)
    assert run.returncode == 0, (case, run.returncode, run.stdout[-4000:])
    reasons = [line.split("reason=", 1)[1].strip() for line in run.stdout.splitlines()
               if line.startswith("HSTREAM_CLIP_RESULT ")]
    assert reasons == ["end-boundary"], (case, reasons, run.stdout[-4000:])
    assert published(game_directory, before) == [], (case, published(game_directory, before))
    print(json.dumps(dict(case=case, sinks="FAKE", start=start, bound=bound, reason=reasons[0])), flush=True)
    return run.stdout


def cut_at_the_nanosecond(text):
    """What the runners' time parser makes of a time in seconds: its double, cut at the nanosecond."""
    return int(Decimal(float(text)) * 10**9)


def nearest_nanosecond(text):
    """The same time read to the nearest nanosecond, which is what a run's lengths come from."""
    return int(Decimal(float(text)) * 10**9 + Decimal("0.5"))


def short_start(after_ms, length_ms):
    """The first start in milliseconds past `after_ms` that the parser cuts a nanosecond short while it reads the
    time `length_ms` later whole, as text in seconds."""
    return next(str(Decimal(ms) / 1000) for ms in range(after_ms + 1, after_ms + 3600000)
                if cut_at_the_nanosecond(str(Decimal(ms) / 1000)) == ms * 10**6 - 1
                and cut_at_the_nanosecond(str(Decimal(ms + length_ms) / 1000)) == (ms + length_ms) * 10**6)


def main(cli, finalizer, tool):
    game = os.environ.get("HSTREAM_CLIP_TEST_GAME_ID")
    start = os.environ.get("HSTREAM_CLIP_TEST_START_SECONDS")
    if not game or not start:
        print("Set HSTREAM_CLIP_TEST_GAME_ID and HSTREAM_CLIP_TEST_START_SECONDS: a private copy of a saved game "
              "under HM_GAME_DIR. The runs publish into it.", file=sys.stderr)
        return 2
    if Decimal(start) <= 0:
        print("HSTREAM_CLIP_TEST_START_SECONDS must be past zero: from zero the NVIDIA runner does not replace its "
              "first graph, and the case of the replaced graph would hold nothing.", file=sys.stderr)
        return 2
    game_directory = Path(os.environ.get("HM_GAME_DIR", str(Path.home() / "Videos"))) / game
    backend = subprocess.check_output([cli, "--benchmark-backend"], text=True, timeout=60).strip()
    rate = recording_rate(tool, game_directory)
    end = lambda seconds: "--clip-end-time=" + str(Decimal(start) + Decimal(seconds))
    # Program's archive and its 4K and mobile copies, and the stitched archive where the runner has one. The
    # default AMD runner, which is the program named hstream-cli in an AMD build, has none: its structural file
    # names no scaling filter for it. There the clip case writes the three Program archives in the runner's own
    # graph, without the telemetry that would select the shared one. Every other AMD program writes the four:
    # the launcher that always takes the shared graph, and the one application.
    stitched = backend != "amd" or Path(cli).name != "hstream-cli"
    archives = "ENCODE_FILE,ENCODE_PROGRAM_4K_FILE,ENCODE_PROGRAM_MOBILE_FILE" + (
        ",ENCODE_STITCHED_FILE" if stitched else "")
    with tempfile.TemporaryDirectory(prefix="clip-length-", dir=os.environ.get("TEST_TMPDIR")) as directory:
        work = Path(directory)
        cases = [
            # A time limit, with the telemetry: one sample for each frame of the archive.
            ("limit", "ENCODE_FILE", ["--time-limit=1"], "1", 1),
            # A clip end of the same length gives the same frames, in every archive the runner can write.
            ("clip", archives, [end("1")], "1", 1 if stitched else 0),
            # A length that ends between two frames, without the telemetry: on AMD the default runner's own graph.
            ("short_clip", "ENCODE_FILE", [end("0.25")], "0.25", 0),
            # A length of a whole number of frame periods holds that many frames, not one more.
            ("whole_periods", "ENCODE_FILE", [end("1.001")], "1.001", 0),
        ]
        counts = {}
        for case, sinks, bound, length, telemetry in cases:
            counts[case] = run_case(cli, finalizer, tool, game_directory, start, rate, case, sinks, bound, length,
                                    telemetry, work)
        # The same from a start in milliseconds that the runners' time parser, which works in floating point and
        # cuts at the nanosecond, reads a nanosecond short while it reads the clip's end whole: the first such
        # start past the test's own, which from 60 s is 60.001. The times the run seeks with are then a
        # nanosecond more than sixty periods apart, and the clip must not gain a frame from that.
        whole = int(Decimal(start) * 1000)
        moved = short_start(whole, 1001)
        counts["whole_periods_moved"] = run_case(
            cli, finalizer, tool, game_directory, moved, rate, "whole_periods_moved", "ENCODE_FILE",
            ["--clip-end-time=" + str(Decimal(moved) + Decimal("1.001"))], "1.001", 0, work)
        # The same from the saved Playback start, with no --start-time. The desktop saves the start as a double and
        # its YAML writer puts seventeen digits: 60.001 is saved as 60.000999999999998. The run is given
        # that text for playback.start_seconds, the key it reads the saved start from, as configuration.
        saved = "%.17g" % float(moved)
        counts["saved_start"] = run_case(
            cli, finalizer, tool, game_directory, None, rate, "saved_start", "ENCODE_FILE",
            ["--options=playback.start_seconds=" + saved,
             "--clip-end-time=" + str(Decimal(moved) + Decimal("1.001"))], "1.001", 0, work)
        # A limit only has to cover the clip. The first start in milliseconds that the parser cuts a nanosecond
        # short while it reads the end, one second later, whole: the times it seeks with are a nanosecond more
        # than a second apart, and a limit of that second must still cover the clip. Two times a second apart
        # are cut alike unless a power of two lies between them, so the start is the first such past one.
        short = short_start(whole, 1000)
        counts["limit_covers_clip"] = run_case(
            cli, finalizer, tool, game_directory, short, rate, "limit_covers_clip", "ENCODE_FILE",
            ["--clip-end-time=" + str(Decimal(short) + 1), "--time-limit=1"], "1", 0, work)
        extra = 4 + calibrating_cases(cli, finalizer, tool, game_directory, start, rate, backend, work, counts)
        if backend == "nvidia":
            # A clip whose end is less than a nanosecond after its start, written so that the parser cuts the two
            # times alike while they read a nanosecond apart. The readings a length comes from also say whether
            # the run has a clip, so this is a clip of one frame: the cameras are bounded to one pair and the run
            # says how its clip ended. Asked of the times cut at the nanosecond it would be no clip, and the run
            # would take the clip's three-second watchdog for a time limit. The case is this runner's: the AMD
            # runners never asked the cut times, they count a clip to the start plus the length.
            begin, finish = (str(Decimal(start) + Decimal(past)) for past in ("0.0000000004", "0.0000000006"))
            assert cut_at_the_nanosecond(begin) == cut_at_the_nanosecond(finish), (begin, finish)
            assert nearest_nanosecond(begin) + 1 == nearest_nanosecond(finish), (begin, finish)
            output = clip_reason(cli, game_directory, begin, ["--clip-end-time=" + finish], work, "one_nanosecond")
            bounds = [line for line in output.splitlines() if line.startswith("Bounded run: ")]
            assert bounds == ["Bounded run: the cameras deliver 1 pairs"], ("one_nanosecond", bounds)
            extra += 1
        # A limit and a clip end of one length hold the same number of frames.
        assert set(counts["limit"][0].values()) == set(counts["clip"][0].values()), counts
        # A run that delivered its clip's frames says that it reached the boundary.
        clip_reason(cli, game_directory, start, [end("0.25")], work)
        print(json.dumps(dict(backend=backend, runner=Path(cli).name, rate=str(rate), cases=len(cases) + extra)),
              flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main(*sys.argv[1:4]))
