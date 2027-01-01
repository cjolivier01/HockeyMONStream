#!/usr/bin/env python3
"""A stand-in for the two programs of the eight-bit cases (AmdEightBitCases.py): no GPU and no recording.

It is told by EIGHT_BIT_STAND_IN, a JSON text: the recording's rate, the seconds a pair takes, the role
(`application`), the depth of the game's cameras (`camera_bits`) and one fault or none. It takes a line of the
cases: the game, the sinks, the stage's flag, the start, the length, and options. The game is the directory
of that name under HM_GAME_DIR, with its settings and the store of the frame its rink mask keeps.

Both roles claim the game while they play, say a pair every `pace` seconds from the launch's start, as many as
the launch's length holds, and their last record; an archive on the line is written whole under the working
output root, one picture a pair, as ten-bit HEVC.

The launcher's role stitches at ten bits whatever the settings and the line say, and reads no kept frame. Its
stitched playback writes the game's settings again, as the launcher's does, and leaves the game's saved
output where the line turns the stitched output.

The application's role resolves the precision as its configurator does: the line's own word, else the game's
saved key, else `auto`, which is the cameras' depth. At eight bits with the stitched archive on the line it
refuses the launch before anything is claimed or written, with status 78. Where the line makes a rink mask
and the frame the game's mask keeps is of another precision: a line whose own word moves the mode is refused
the same way; any other line makes the mask again in passes of their own, says so, replaces the kept frame
and then plays. A stitched playback at another rotation than the saved output's drops the saved rink mask and
the settings' name of that output, and plays the turned panorama.
"""

from fractions import Fraction
import hashlib
import json
import math
import os
from pathlib import Path
import shutil
import sys
import time

import yaml

KEY = "pipeline.hmstitcher.properties.high-bit-depth"
REFUSED = "The AMD application does not yet support %s (hm::application::StartUp)"
STITCHED_ARCHIVE = "a stitched archive from a panorama that is not the stitcher's ten-bit one (%s)"
ANOTHER_PRECISION = (
    "making the rink mask again at another precision: the launch's options or overlay name " + KEY + "=%s, which "
    "stitches at %s, and the rink mask of %s keeps the frame it was made from at %s (%s): the application's "
    "configurator makes the mask again for another precision, which a line that plays does not")
MADE_AGAIN = "Preparing selected rink-mask input: resolved precision requires "
BITS = {"half4-bits": "ten bits", "rgba8": "eight bits"}
ARCHIVES = {"ENCODE_FILE": "program_8k_output", "ENCODE_STITCHED_FILE": "stitched_output"}
# The file a program names itself for an archive its line does not name: each program's own name for it.
NAMED = {False: "%s.mp4", True: "%s-with-audio.mkv"}


def mode_of(value):
    """The mode a value of the key names; none is `auto`."""
    text = str(value).lower()
    return "auto" if value is None or text == "auto" else "on" if text in ("true", "1") else "off"


def record_of(mode, ten, cameras):
    if mode == "auto":
        return "mode=auto enabled=%d sources=2 unknown=0 minimum-source-bit-depth=%d" % (ten, cameras)
    return "mode=forced-%s enabled=%d sources=0 unknown=0 minimum-source-bit-depth=0" % (mode, ten)


def main(arguments):
    told = json.loads(os.environ["EIGHT_BIT_STAND_IN"])
    application, fault, cameras = told["application"], told.get("fault"), told["camera_bits"]
    rate = Fraction(*told["rate"])
    game = start = length = None
    sinks, stitched, options, angle = [], False, {}, None
    words = list(arguments)
    while words:
        word = words.pop(0)
        if word == "-g" and words:
            game = words.pop(0)
        elif word.startswith("--enable-sinks="):
            sinks = word.split("=", 1)[1].split(",")
        elif word == "--stitching-calibration-only":
            stitched = True
        elif word.startswith("--start-time="):
            start = Fraction(word.split("=", 1)[1])
        elif word.startswith("-t="):
            length = Fraction(word[3:])
        elif word.startswith("--stitch-rotate-degrees="):
            angle = float(word.split("=", 1)[1])
        elif word.startswith("--options="):
            for pair in word[len("--options="):].split(","):
                key, _, value = pair.partition("=")
                options[key] = value
        elif not word.startswith("--enable-sources="):
            print("no line of the cases: " + word, file=sys.stderr)
            return 2
    if game is None or start is None or length is None or not sinks:
        print("no line of the cases: a game, sinks, a start and a length", file=sys.stderr)
        return 2
    if application and os.environ.get("HSTREAM_AMD_PROGRAM_RUNNER"):
        # The application has one Program graph: it plays under the launcher's runner variable and says so.
        print("AMD session: HSTREAM_AMD_PROGRAM_RUNNER=%s is ignored: this program has one Program graph."
              % os.environ["HSTREAM_AMD_PROGRAM_RUNNER"], file=sys.stderr)
    state = Path(os.environ["HM_GAME_DIR"]) / game / "_hockeymon"
    config = state / "config.yaml"
    settings = yaml.safe_load(config.read_text()) or {}
    work = Path(os.environ["HM_OUTPUT_WORK_DIR"])

    # The precision: the launcher's is ten bits; the application's is the configurator's.
    saved = (((settings.get("pipeline") or {}).get("hmstitcher") or {}).get("properties") or {}).get("high-bit-depth")
    named = options.get(KEY)
    of_the_game = mode_of(saved)
    mode = mode_of(named) if named is not None else of_the_game
    ten = True if not application else cameras >= 10 if mode == "auto" else mode == "on"
    record = record_of(mode, ten, cameras) if application else record_of("on", True, cameras)
    if fault == "other_record":
        record = record_of("on", True, cameras) if application else record_of("off", False, cameras)
    if fault == "auto_ten" and application and mode == "auto":
        # The cameras' own precision taken for ten bits: the record of an application that stitched a game of
        # eight-bit cameras at ten.
        record = record_of("auto", True, 10)

    # The frame the game's rink mask keeps, and whether this launch holds its precision to it.
    frame = (settings.get("rink") or {}).get("mask_frame") or {}
    store = state / "rink-mask-input"
    kept = frame.get("input_id")
    form = yaml.safe_load((store / kept / "manifest.yaml").read_text())["format"] if kept else None
    compared = not stitched and form is not None and frame.get("selection") != "auto"
    another = application and compared and (form == "half4-bits") != ten

    def refuse(words_of_it, wrong):
        """The application's refusal before the game is claimed: one line and the status, and nothing else."""
        print(REFUSED % ("something else" if fault == wrong + "_words" else words_of_it), file=sys.stderr)
        if fault == wrong + "_claims":
            (state / "game-operation.yaml").write_text("owner: stand-in\n")
        if fault == wrong + "_writes":
            (state / "manifest.json").write_bytes((state / "manifest.json").read_bytes())
        if fault == wrong + "_makes":
            work.mkdir(parents=True)
        return 1 if fault == wrong + "_status" else 78

    if application and not ten and "ENCODE_STITCHED_FILE" in sinks and fault != "stitched_archive_plays":
        spelled = named if named is not None else {True: "true", False: "false", None: "auto"}.get(saved, str(saved))
        how = KEY + "=" + spelled + (" stitches at the cameras' eight bits" if mode == "auto" else
                                     " stitches at eight bits")
        return refuse(STITCHED_ARCHIVE % how, "stitched_archive")
    moved = named is not None and mode != of_the_game
    if another and moved and fault != "word_plays":
        return refuse(ANOTHER_PRECISION % (named, "ten bits" if ten else "eight bits", game, BITS[form], form), "word")

    claim = state / "game-operation.yaml"
    claim.write_text("owner: stand-in\n")
    if stitched and not application:
        # The launcher's stitched playback writes the game's settings again.
        settings.setdefault("stitching", {})["stitch_frame_time"] = "00:00:00"
        config.write_text(yaml.safe_dump(settings))
    if stitched and fault == "stitched_replaces":
        shutil.rmtree(store / kept)
    # A stitched playback at another rotation than the saved output's (the twin's is of none): the
    # application's configurator drops the saved rink mask for it; the launcher leaves the game's output.
    if stitched and angle and application != (fault in ("turned_keeps", "turned_drops")):
        (settings.get("rink") or {}).pop("stitched_output_generation", None)
        config.write_text(yaml.safe_dump(settings))
        (state / "rink_mask_0.png").unlink()

    period = Fraction(10**9) / rate
    first = int(start * 10**9)

    again = another and not moved and fault != "no_again"
    if fault == "launcher_again" and not application and compared:
        again = True
    if fault == "again_always" and application and compared:
        again = True
    if again:
        # The mask is made again for the launch's precision, in passes of their own: the kept frame and the
        # mask's file are replaced, and the game names the new frame.
        wanted = "half4-bits" if ten else "rgba8"
        print("HSTREAM_HIGH_BIT_DEPTH " + record, flush=True)
        if fault != "again_unsaid":
            print(MADE_AGAIN + ("rgb" if fault == "again_other_format" else wanted), flush=True)
        print("HSTREAM_CALIBRATION stage=rink-mask status=started message=Preparing mask", flush=True)
        if fault == "pair_before_mask":
            print("HSTREAM_AMD_FRAME sequence=0 time-ns=%d" % first, flush=True)
        if fault != "keeps_frame":
            manifest = yaml.safe_dump(dict(version=1, format=wanted, made=time.time_ns(),
                                           payload=dict(bytes=8, sha256="0" * 64)))
            name = hashlib.sha256(manifest.encode()).hexdigest()
            (store / name).mkdir()
            (store / name / "manifest.yaml").write_text(manifest)
            (store / name / "input.tiff").write_bytes(b"a frame\n")
            if fault != "keeps_both":
                shutil.rmtree(store / kept)
            settings["rink"]["mask_frame"]["input_id"] = name
            config.write_text(yaml.safe_dump(settings))
            (state / "rink_mask_0.png").write_text("a mask of %s\n" % wanted)
        for _ in range(2 if fault == "mask_twice" else 1):
            print("HSTREAM_CALIBRATION stage=rink-mask status=%s message=Ice surface calibration"
                  % ("failed" if fault == "mask_failed" else "complete"), flush=True)
        print("App run successful", flush=True)
        print("HSTREAM_CALIBRATION stage=calibration status=complete message=Stitching and ice mask", flush=True)
        if fault != "no_restart":
            print("HSTREAM_CALIBRATION stage=playback-restart status=complete message=Playback restarted", flush=True)

    # The playback: the pairs of the launch's length, and the last record. The launcher's stitched playback
    # says, as its own does, that the calibration is complete and that the playback restarts.
    if stitched and not application:
        print("HSTREAM_CALIBRATION stage=calibration status=complete message=Stitching calibration complete\n"
              "HSTREAM_CALIBRATION stage=playback-restart status=started message=Starting playback", flush=True)
    print("HSTREAM_HIGH_BIT_DEPTH " + record, flush=True)
    if stitched and not application:
        print("HSTREAM_CALIBRATION stage=playback-restart status=complete message=Playback restarted", flush=True)
    pairs = math.ceil(length * rate) - (1 if fault == "short" else 0)
    said = 1 if fault == "pair_before_mask" and again else 0
    for index in range(pairs):
        if fault == "gap" and index == 2 or fault == "pair_before_mask" and again and index == 0:
            continue
        moment = first + round((index + (2 if fault == "late" else 0)) * period)
        if fault == "uneven" and index == 5:
            moment += 2_000_000
        print("HSTREAM_AMD_FRAME sequence=%d time-ns=%d" % (index, moment), flush=True)
        said += 1
        time.sleep(told["pace"])
    for sink in sinks:
        if sink in ARCHIVES or fault == "preview_writes" and sink == "RENDER":
            path = work / game / (NAMED[application] % ARCHIVES.get(sink, "preview"))
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(json.dumps(dict(
                whole=True, frames=said - (1 if fault == "archive_short" else 0), codec="hevc",
                pix_fmt="yuv420p" if fault == "archive_eight" else "yuv420p10le")))
    if application:
        print("App run successful", flush=True)
    counted = said + (1 if fault == "last_other_count" else 0)
    observed = " track-observations=%d" % (0 if stitched else 289 if ten else 277)
    print("HSTREAM_AMD_COMPLETE frames=%d%s" % (counted, observed), flush=True)
    if fault != "claim_left":
        claim.unlink()
    if fault == "process_left":
        # A process of the launch's session that outlives it by a few seconds, with none of its pipes.
        import subprocess
        subprocess.Popen(["sleep", "4"], stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                         stderr=subprocess.DEVNULL)
    return 3 if fault == "status" else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
