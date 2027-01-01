#!/usr/bin/env python3
"""A stitch at eight bits, for the AMD launcher and for the one application.

    AmdEightBitCases.py CLI [--one] [--cameras] [CASE...]

CLI is the program under test: the AMD launcher (`hstream-cli` of a ROCm build), asked for the shared graph as
the other cases ask it, or, with `--one`, the one application (`hstream-cli-one`).

The application's configurator decides the precision of a launch's stitch: ten bits or eight, from the
stitcher's key (`pipeline.hmstitcher.properties.high-bit-depth`: the desktop's ten-bit box) and, where that
says `auto`, from the cameras' own depth. The AMD launcher stitches at ten bits whatever the key and the
cameras. So a game that resolves to eight bits is where the two programs stitch differently, and these cases
play one by each: what both are held to alike is written once (`ended`), and where the answer is one
program's own the case names what each says (ANSWERS). The pictures are not held equal: an eight-bit stitch
with its tone in the cropper is another picture than a ten-bit one with its tone in the stitcher, and a rink
mask made from an eight-bit frame another mask, so the two programs count other track observations on the
same pairs.

The game is how the copy comes to eight bits:
    without --cameras   a game of ten-bit cameras: each case writes the box off into its private copy's
                        settings, as the desktop's Save Preset writes it
    with --cameras      a game of eight-bit cameras that the AMD launcher calibrated: nothing is written, the
                        baseline's `auto` gives eight bits
Either way the game's rink mask is of a selected time and keeps the frame it was made from at TEN bits, which
is what the launcher keeps whatever the cameras: the kept frame is of another precision than the application
stitches at.

    stitched            the stitched playback into the sink that discards: both play, the application at eight
                        bits; nothing is compared with the kept frame, which stays
    program             Program into the sink that discards: the launcher plays and leaves the game; the
                        application makes the rink mask again for its precision, in passes of their own, then
                        plays, and the game then keeps one frame, of eight bits. Program once more on that
                        copy: both play, and nothing is made
    archive             Program into its archive, from a copy as the game is: the application makes the mask
                        again first; both write the archive whole, one picture a pair, ten-bit HEVC by both
    preview             Program under a preview that draws into no window: the same, and nothing is written
    stitched_archive    Program's archive with the stitched one beside it: the launcher writes both; the
                        application refuses the launch before the game is claimed, in the sinks' side's words
    turned              the stitched playback at another rotation of the stitched output than the game's
                        saved one, by the line's own word: both play the turned panorama, the application
                        through the eight-bit rotation of its stitcher; the launcher leaves the game's saved
                        output, and the application's configurator drops the saved rink mask for it, as on
                        NVIDIA
    word                (without --cameras) the copy's settings as they are, eight bits by the line's own word:
                        the stitched playback plays, by both; Program's line the launcher plays and the
                        application refuses before the game is claimed, the kept frame being of ten bits

Every launch is a quarter of a second from the cases' start. A line that the application sees calibrate names
only what a calibrating line may, so no case names an archive's file: an archive is written where the
program puts it, under the working output root the case gives the launch, under the name that is the
program's own for a file it names itself: the launcher's ends in `.mp4`, and the application's configurator
names `...-with-audio.mkv` for a launch that is no managed run. What is in the file is MP4 by both
(docs/gpu-backend-one-application-plan.md, unit 26, the files' names).

It needs HSTREAM_AMD_TEST_GAME_ID and HSTREAM_AMD_TEST_START_SECONDS for a saved, unrotated, calibrated game
under HM_GAME_DIR as the game above says, whose scoreboard is switched off, ffprobe and PyYAML. Every case
plays a private copy of the game. With HSTREAM_AMD_TEST_LOGS, a directory, what each launch printed is kept
there.

amd_eight_bit_case_test plays every case against a stand-in program (AmdEightBitStandIn.py): no GPU.
"""

from fractions import Fraction
import importlib.util
import json
import math
import os
from pathlib import Path
import re
import shutil
import sys
import tempfile


def module(name):
    """A file beside this one, loaded once."""
    if name not in module.loaded:
        spec = importlib.util.spec_from_file_location(name, Path(__file__).with_name(name + ".py"))
        module.loaded[name] = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module.loaded[name])
    return module.loaded[name]


module.loaded = {}


def lists():
    """The lists' cases, whose private copy of a game, lines and reader of a launch these cases use."""
    return module("AmdListCases")


CASES = ["stitched", "program", "archive", "preview", "stitched_archive", "turned", "word"]
# The stitcher's key, the box off as the desktop's Save Preset writes it, and a launch's length.
KEY = "pipeline.hmstitcher.properties.high-bit-depth"
BOX_OFF = "pipeline:\n  hmstitcher:\n    properties:\n      high-bit-depth: false\n"
WORD = "--options=" + KEY + "=0"
LENGTH = "0.251"
# The two formats a rink mask's frame is kept in.
TEN_BITS, EIGHT_BITS = "half4-bits", "rgba8"

# What each program says where the answer is one program's own.
#   precision          the record of the stitch's precision a launch says (HSTREAM_HIGH_BIT_DEPTH), by how the
#                      game comes to eight bits: the launcher forces ten bits on every line
#   again              the format a Program launch makes the game's rink mask again for, where the frame the
#                      mask keeps is of ten bits: none for the launcher, which reads no kept frame's format
#   stitched_archive   the words a launch with the stitched archive is refused in before the game is claimed,
#                      with status 78 and one line; none for the launcher, which writes the archive
#   word               the same for Program's line that names eight bits itself over a frame kept at ten
#   turned             what a stitched playback at another rotation than the saved output's leaves of that
#                      output: the launcher `leaves` it; the application's configurator `drops` the saved rink
#                      mask and the settings' name of the output, as on NVIDIA
RECORD = "HSTREAM_HIGH_BIT_DEPTH "
FORCED_ON = r"mode=forced-on enabled=1 sources=0 unknown=0 minimum-source-bit-depth=0"
FORCED_OFF = r"mode=forced-off enabled=0 sources=0 unknown=0 minimum-source-bit-depth=0"
OF_THE_CAMERAS = r"mode=auto enabled=0 sources=[1-9]\d* unknown=0 minimum-source-bit-depth=8"
REFUSED_AT_THE_START = "The AMD application does not yet support %s (hm::application::StartUp)"
STITCHED_ARCHIVE = {
    "box": "a stitched archive from a panorama that is not the stitcher's ten-bit one (" + KEY +
           "=false stitches at eight bits)",
    "cameras": "a stitched archive from a panorama that is not the stitcher's ten-bit one (" + KEY +
               "=auto stitches at the cameras' eight bits)"}
ANOTHER_PRECISION = (
    "making the rink mask again at another precision: the launch's options or overlay name " + KEY + "=0, which "
    "stitches at eight bits, and the rink mask of %s keeps the frame it was made from at ten bits (half4-bits): "
    "the application's configurator makes the mask again for another precision, which a line that plays does not")
ANSWERS = {
    "launcher": dict(precision=dict(box=FORCED_ON, cameras=FORCED_ON, word=FORCED_ON), again=None,
                     stitched_archive=None, word=None, turned="leaves"),
    "one": dict(precision=dict(box=FORCED_OFF, cameras=OF_THE_CAMERAS, word=FORCED_OFF), again=EIGHT_BITS,
                stitched_archive=STITCHED_ARCHIVE, word=ANOTHER_PRECISION, turned="drops"),
}
# The application's word that it makes the mask again for the launch's precision, with the format it wants.
MADE_AGAIN = "Preparing selected rink-mask input: resolved precision requires "


def real_stream(path):
    """A written archive's video stream: its pictures, each read, its codec and its pixel format."""
    import subprocess
    read = subprocess.run(
        ["ffprobe", "-v", "error", "-select_streams", "v:0", "-count_frames", "-show_entries",
         "stream=nb_read_frames,codec_name,pix_fmt", "-of", "json", str(path)],
        stdin=subprocess.DEVNULL, capture_output=True, text=True, timeout=300)
    assert read.returncode == 0, ("ffprobe", str(path), read.stderr[-500:])
    stream = json.loads(read.stdout)["streams"][0]
    return dict(frames=int(stream["nb_read_frames"]), codec=stream["codec_name"], pix_fmt=stream["pix_fmt"])


def prepare(context, cameras, stream=None):
    """What these cases add to the lists' context: each program's answers, how the game comes to eight bits,
    and the reader of a written archive (a stand-in's test gives its own)."""
    context.eight = ANSWERS[context.role]
    context.how = "cameras" if cameras else "box"
    context.stream = stream or real_stream
    return context


def kept_frame(case):
    """The frame the copy's rink mask keeps: its name in the game's record, its format by its manifest, and
    the frames the game's store holds."""
    import yaml
    state = case.game / "_hockeymon"
    settings = yaml.safe_load((state / "config.yaml").read_text()) or {}
    name = ((settings.get("rink") or {}).get("mask_frame") or {}).get("input_id")
    store = state / "rink-mask-input"
    held = sorted(path.name for path in store.iterdir() if path.is_dir()) if store.is_dir() else []
    manifest = store / str(name) / "manifest.yaml"
    form = (yaml.safe_load(manifest.read_text()) or {}).get("format") if name and manifest.is_file() else None
    return dict(name=name, format=form, held=held)


def copy_of(context, name, how):
    """A case's private copy of the game, at eight bits by `how`: `box` writes the box off into the copy's
    settings, as text, so that no other value of them is spelled again; `cameras` and `word` write nothing.
    The copy's rink mask keeps one frame, of ten bits."""
    case = lists().Case(context, name)
    if how == "box":
        import yaml
        settings = case.game / "_hockeymon" / "config.yaml"
        text = settings.read_text()
        saved = (yaml.safe_load(text) or {}).get("pipeline") or {}
        assert "hmstitcher" not in saved and text.count("\npipeline:\n") <= 1, (
            name, "the game's settings have a section of the stitcher's already", sorted(saved))
        if "\npipeline:\n" in text:
            text = text.replace("\npipeline:\n", "\n" + BOX_OFF, 1)
        else:
            text += ("" if text.endswith("\n") else "\n") + BOX_OFF
        settings.write_text(text)
        written = ((yaml.safe_load(text).get("pipeline") or {}).get("hmstitcher") or {}).get("properties") or {}
        assert written.get("high-bit-depth") is False, (name, "the box off is not what the settings now say", written)
    kept = kept_frame(case)
    assert kept["format"] == TEN_BITS and kept["held"] == [kept["name"]], (
        name, "the cases need a game whose rink mask keeps one frame, of ten bits", kept)
    return case


def gone(case):
    for directory in (case.root, case.out, case.work):
        shutil.rmtree(directory, ignore_errors=True)


def stitched_line(case, *more):
    context = case.context
    return [context.cli, "-g", context.game, "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE",
            "--stitching-calibration-only", "--start-time=" + context.start, "-t=" + LENGTH, *more]


def program_line(case, sinks, *more):
    return case.line(sinks, "-t=" + LENGTH, *more)


def state_of(case):
    return lists().lifecycle().saved_state(case.root, case.context.game)


def archives(case):
    """The video files the case's launches wrote: under the working output root, in the case's own directory
    and in the game, every video, by its name, that is no link to a recording."""
    return sorted(path for root in (case.work, case.out, case.root) if root.exists() for path in root.rglob("*")
                  if path.suffix.lower() in (".mp4", ".mkv") and path.is_file() and not path.is_symlink())


def ended(case, run, what, program=True):
    """What every launch that plays is held to, by either program. Returns its pairs' times."""
    context, name = case.context, case.name
    text = lists().text_of(run)
    tail = text[-3000:]
    # (1) The status, no error of the graph, and a kernel cache MIOpen could keep.
    assert run.code == 0, (name, what, "the status", run.code, tail)
    assert "ERROR from" not in text and "Internal data stream error" not in text, (name, what, "an error", tail)
    assert "MIOpen Error" not in text, (name, what, "MIOpen could not keep its kernels", tail)
    # (2) The frame records count from nought with no gap, and one last record has their number.
    frames = case.pairs(run)
    assert frames, (name, what, "no pair", tail)
    complete = [line.strip() for _, line in run.log if line.startswith("HSTREAM_AMD_COMPLETE ")]
    record = r"HSTREAM_AMD_COMPLETE frames=%d" % len(frames) + (r" track-observations=\d+" if program else r"( .*)?")
    assert len(complete) == 1 and re.fullmatch(record, complete[0]), (name, what, "the last record", complete, tail)
    # (3) The first pair lies at or after the start and less than one period after it, each pair one period
    # after the one before it, and the launch holds the pairs of its length: both programs play the same pairs.
    times = [moment for _, moment in frames]
    assert 0 <= times[0] - Fraction(context.start) * 10**9 < context.period, (
        name, what, "the first pair", times[0], context.start)
    for index, moment in enumerate(times):
        assert abs(moment - (times[0] + index * context.period)) <= 1000, (
            name, what, "a pair is not one period after the one before it", index, moment, times[0])
    assert len(frames) == math.ceil(Fraction(LENGTH) * context.rate), (name, what, "the launch's pairs", len(frames))
    # (4) The game is not claimed any more, and no process of the launch is left.
    assert not case.claimed(), (name, what, "claimed")
    assert not run.left, (name, what, "a process is left", run.left)
    return times


def precision(case, run, how, what):
    """The precision the launch says it stitches at, in each record of it: the program's own answer."""
    said = [line.strip()[len(RECORD):] for _, line in run.log if line.startswith(RECORD)]
    answer = case.context.eight["precision"][how]
    assert said and all(re.fullmatch(answer, one) for one in said), (
        case.name, what, "the precision's record", said, answer)


def made_again(case, run, form, what):
    """The launch made the game's rink mask again for its precision: it says so once, with the format; the
    mask's stage, the calibration and the restart are each complete once, in that order, and none failed;
    and no pair comes before the calibration is complete. With no format: the launch says nothing of the
    mask's stage and no such word. (The launcher's stitched playback says its own two records of a
    calibration that is complete and of the playback's restart: those are not the mask's.)"""
    text = lists().text_of(run)
    said = re.findall(r"^" + re.escape(MADE_AGAIN) + r"(\S+)\s*$", text, re.M)
    stages = re.findall(r"^HSTREAM_CALIBRATION stage=(\S+) status=(\S+)", text, re.M)
    if form is None:
        assert not said and not any(stage == "rink-mask" for stage, _ in stages), (
            case.name, what, "the mask's records in a launch that makes none", said, stages[:8])
        return
    assert said == [form], (case.name, what, "the word that the mask is made again", said, form)
    assert not any(status == "failed" for _, status in stages), (case.name, what, "a failed record", stages)
    complete = [stage for stage, status in stages if status == "complete"]
    assert complete == ["rink-mask", "calibration", "playback-restart"], (
        case.name, what, "the calibration's records", stages)
    assert text.index("HSTREAM_CALIBRATION stage=calibration status=complete") < text.index("HSTREAM_AMD_FRAME "), (
        case.name, what, "a pair before the mask was made")


def refused(case, run, words, before, what):
    """A launch the application refuses before the game is claimed: the status, one line with these words, no
    pair, nothing claimed or left, the game as it was and nothing written where a launch's outputs go."""
    name = case.name
    text = lists().text_of(run)
    said = [line.strip() for _, line in run.log if "does not yet support" in line]
    assert run.code == 78, (name, what, "the status of a refused launch", run.code, text[-2000:])
    assert said == [REFUSED_AT_THE_START % words], (name, what, "the refusal", said, words)
    assert not any(line.startswith("HSTREAM_AMD_FRAME ") for _, line in run.log), (name, what, "a pair was played")
    assert not case.claimed() and not run.left, (name, what, "claimed, or a process is left", run.left)
    after = state_of(case)
    assert after == before, (name, what, "the refused launch changed the game", sorted(
        path for path in set(before) | set(after) if before.get(path) != after.get(path)))
    assert not archives(case) and not case.work.exists(), (name, what, "the refused launch wrote an output")


def played(case, run, how, form, what, program=True):
    """A launch that plays, with the precision it says and what it makes of the rink mask."""
    times = ended(case, run, what, program)
    precision(case, run, how, what)
    made_again(case, run, form, what)
    return times


def stitched_case(context, name):
    how = context.how
    case = copy_of(context, name, how)
    kept = kept_frame(case)
    times = played(case, case.launch(stitched_line(case)), how, None, "the stitched playback", program=False)
    assert kept_frame(case) == kept, (name, "the stitched playback changed the kept frame", kept_frame(case))
    gone(case)
    return dict(frames=len(times))


def program_case(context, name):
    how, form = context.how, context.eight["again"]
    case = copy_of(context, name, how)
    kept = kept_frame(case)
    times = played(case, case.launch(program_line(case, "FAKE")), how, form, "Program")
    left = kept_frame(case)
    if form is None:
        assert left == kept, (name, "a launch that makes no mask changed the kept frame", left)
    else:
        # The pass replaces the kept frame: the game names another one, of the launch's precision, and holds
        # that one alone.
        assert left["format"] == form and left["name"] != kept["name"] and left["held"] == [left["name"]], (
            name, "the frame the game keeps once its mask is made again", left, kept)
    # Once more: the kept frame is of the launch's precision by now, or the program reads none.
    again = played(case, case.launch(program_line(case, "FAKE")), how, None, "Program once more")
    assert kept_frame(case) == left, (name, "Program once more changed the kept frame", kept_frame(case))
    assert again == times, (name, "Program once more played other pairs", again[:2], times[:2])
    gone(case)
    return dict(frames=len(times), made_again=form, kept=left["format"])


def archive_case(context, name):
    how, form = context.how, context.eight["again"]
    case = copy_of(context, name, how)
    times = played(case, case.launch(program_line(case, "ENCODE_FILE")), how, form, "Program into its archive")
    written = archives(case)
    assert len(written) == 1, (name, "the archives written", [str(path) for path in written])
    stream = context.stream(written[0])
    assert stream["frames"] == len(times), (name, "the archive's pictures", stream, len(times))
    # Program's archive is ten-bit HEVC of the Program picture, at either precision of the stitch.
    assert stream["codec"] == "hevc" and stream["pix_fmt"] == "yuv420p10le", (name, "the archive's stream", stream)
    gone(case)
    return dict(frames=len(times), made_again=form, archive=written[0].name, codec=stream["codec"],
                pix_fmt=stream["pix_fmt"])


def preview_case(context, name):
    how, form = context.how, context.eight["again"]
    case = copy_of(context, name, how)
    # The preview draws into no window, and its sound goes to a device that plays nothing.
    devices = case.out / "asound.conf"
    devices.write_text("</usr/share/alsa/alsa.conf>\n"
                       "pcm.hstream_null { type linear slave { pcm null format S16_LE } }\n")
    env = case.environment(dict(HSTREAM_AMD_PREVIEW_OFFSCREEN="1", ALSA_CONFIG_PATH=str(devices)))
    line = program_line(case, "RENDER", "--options=pipeline.hmaudio.alsa-dest-device=hstream_null")
    times = played(case, case.launch(line, env=env), how, form, "Program under a preview")
    assert not archives(case), (name, "an archive was written", archives(case))
    gone(case)
    return dict(frames=len(times), made_again=form)


def stitched_archive_case(context, name):
    how, words = context.how, context.eight["stitched_archive"]
    case = copy_of(context, name, how)
    before = state_of(case)
    run = case.launch(program_line(case, "ENCODE_FILE,ENCODE_STITCHED_FILE", lists().STITCHED_FILTER))
    if words is not None:
        refused(case, run, words[how], before, "the stitched archive at eight bits")
        gone(case)
        return dict(played=False, words=words[how])
    times = played(case, run, how, None, "Program into its archive and the stitched one")
    written = archives(case)
    assert len(written) == 2, (name, "the archives written", [str(path) for path in written])
    for path in written:
        assert context.stream(path)["frames"] == len(times), (name, "an archive's pictures", str(path))
    gone(case)
    return dict(played=True, frames=len(times), archives=[path.name for path in written])


def saved_output(case):
    """The stitched output the copy's rink mask is of, as the settings name it, the rotation in that name, the
    rotation the settings ask for, and whether the mask's file is there."""
    import yaml
    state = case.game / "_hockeymon"
    settings = yaml.safe_load((state / "config.yaml").read_text()) or {}
    named = (settings.get("rink") or {}).get("stitched_output_generation")
    turned = re.search(r"post-stitch-rotate-degrees:(-?[0-9.]+)", named or "")
    return dict(named=named, rotation=float(turned[1]) if turned else 0.0,
                asked=float((settings.get("stitching") or {}).get("post_stitch_rotate_degrees") or 0),
                mask=(state / "rink_mask_0.png").is_file())


def turned_case(context, name):
    how = context.how
    case = copy_of(context, name, how)
    kept, output = kept_frame(case), saved_output(case)
    assert output["named"] and output["mask"], (name, "the case needs a game with a saved rink mask", output)
    # A whole angle that is neither the saved output's nor the one the game's settings ask for.
    angle = next(one for one in (2, 4, 6) if one not in (output["rotation"], output["asked"]))
    run = case.launch(stitched_line(case, "--stitch-rotate-degrees=%d" % angle))
    times = played(case, run, how, None, "the stitched playback, turned", program=False)
    left = saved_output(case)
    if context.eight["turned"] == "leaves":
        assert left == output and kept_frame(case) == kept, (
            name, "the turned playback changed the game's saved output", left, kept_frame(case))
    else:
        # The configurator drops the saved rink mask for an output of another rotation: the mask's file and
        # the settings' name of the output go; the next Program launch at that rotation makes the mask.
        assert left["named"] is None and not left["mask"], (name, "the turned playback left the saved output", left)
    gone(case)
    return dict(frames=len(times), angle=angle, answer=context.eight["turned"])


def word_case(context, name):
    assert context.how == "box", (name, "the line's own word is played on a game of ten-bit cameras")
    case = copy_of(context, name, "word")
    kept = kept_frame(case)
    # The panorama's line makes no mask: nothing is compared, and it plays at the precision the word gives.
    times = played(case, case.launch(stitched_line(case, WORD)), "word", None,
                   "the stitched playback at eight bits by the line's word", program=False)
    assert kept_frame(case) == kept, (name, "the stitched playback changed the kept frame", kept_frame(case))
    # Program's line makes one, and the frame the mask keeps is of ten bits.
    words = context.eight["word"]
    before = state_of(case)
    run = case.launch(program_line(case, "FAKE", WORD))
    if words is not None:
        refused(case, run, words % context.game, before, "Program at eight bits by the line's word")
    else:
        played(case, run, "word", None, "Program at eight bits by the line's word")
        assert kept_frame(case) == kept, (name, "Program changed the kept frame", kept_frame(case))
    gone(case)
    return dict(frames=len(times), program_played=words is None)


PLAYED = {"stitched": stitched_case, "program": program_case, "archive": archive_case, "preview": preview_case,
          "stitched_archive": stitched_archive_case, "turned": turned_case, "word": word_case}


def play_case(context, name):
    if name not in PLAYED:
        raise AssertionError(("eight bits", "no such case", name))
    told = PLAYED[name](context, name)
    print(json.dumps(dict(case=name, role=context.role, how=context.how, **told)), flush=True)


def main(arguments):
    if not arguments:
        print(__doc__, file=sys.stderr)
        return 2
    cli, rest = os.path.abspath(arguments[0]), arguments[1:]
    # The role is the flag, not read from the program: the build file pairs each program with its flag.
    application, cameras = "--one" in rest, "--cameras" in rest
    cases = [word for word in rest if not word.startswith("--")] or [
        name for name in CASES if not (cameras and name == "word")]
    game = os.environ["HSTREAM_AMD_TEST_GAME_ID"]
    start = os.environ["HSTREAM_AMD_TEST_START_SECONDS"]
    failed = []
    with tempfile.TemporaryDirectory(prefix="amd-eight-bit-") as directory:
        context = prepare(lists().Context(cli, application, game, start, directory), cameras)
        for name in cases:
            # Each case is played, whatever the one before it came to: one that fails says so in a line of
            # its own, and the start fails at its end.
            try:
                play_case(context, name)
            except Exception as error:
                failed.append(name)
                print(json.dumps(dict(case=name, role=context.role, how=context.how, failed=type(error).__name__,
                                      why=str(error)[:4000])), flush=True)
    if failed:
        print("%d of %d cases failed: %s" % (len(failed), len(cases), " ".join(failed)), file=sys.stderr)
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
