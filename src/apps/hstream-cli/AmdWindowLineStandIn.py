#!/usr/bin/env python3
"""A program that takes the desktop's main window's line as each of the two AMD programs does, without a
device, and a finalizer beside it.

    AmdWindowLineStandIn.py WORD...
    AmdWindowLineStandIn.py --finalize --game-dir GAME --work-root ROOT --run-id ID [--telemetry-only] -- PROGRAM ...

It is what amd_window_line_case_test plays the cases of the window's lines against (AmdWindowLineCases.py): the
cases' expectations are held to a program that meets them in each of the two roles, and to the same program
doing one thing wrong.

WINDOW_LINE_STAND_IN is a JSON document:
    rate         [numerator, denominator]: the pairs a second
    pairs        how many pairs the recording holds from the launch's start
    application  true: the one application's role; false: the AMD launcher's
    structural   the one structural file a launch may name; the baseline stands beside it
    pace         seconds between two pairs
    fault        the one thing it does wrong, or nothing (the names are the branches below)
    control      true: the launch a case makes without the scoreboard layout's variable, which is no line of
                 the window's: the stand-in then plays a line only without that variable

The program. Every word of its line is a word the window writes (amd_sides/WindowLine.py), in a form the
window writes it in; any other is no line it plays. The structural file is the one, and the configuration
root is its directory. It claims the game while it plays, reports a pair every `pace` seconds from the
launch's start, says once that the channel the launch shows drew its first picture, under the request each
program answers a launch's own selection by, and stops at a `q` that ends a line of its input, with its last
record. It refuses a launch whose parent is not the process the desktop's variable names, as both programs do.
Under a manifest it registers what a managed run publishes: an archive for each archive of its line, and the
play tracker's database where the line records one, which it writes into the directory the line names last
and says with the play tracker's record. A line is the window's only with the words the window writes in its
state: a Play of Program without an archive is told to keep no timeline where the settings keep one, and no
other line is; a managed run that records names the database's directory twice, the manifest's own last; and
a launch that is no managed run has a runtime cache; a line with a preview says `--show` and no other does;
the stitched line names the stitched preview's whole group; a game whose reference is not the baseline's has
the reference's word on every line; and every launch has the scoreboard layout's variable. It says the rate
each archive of its line is encoded at, a rate of each role's own, as the two programs encode the window's
line, which names none; an archive it writes holds its pairs, that rate, which pictures they are, and its
sound: which samples, and how many, a count that is the same whatever pair a launch stops at, so that two
archives of one line decode the same count, as a device's did. It writes no scoreboard timeline.

The one application's role. A line under a runner's name is refused as a launch. The scoreboard layout's
variable, which the window sets for every native launch, is kept on a line that plays where its value is an
absolute path of a directory, and refused by name at any other value. A line whose synchronization method is
not the one the game's settings give without the line, and
a Program line whose precision is another mode than the game resolves is refused by name before anything is
claimed or written, with status 78: at eight bits on every line, in a sentence of its own, and at ten bits
over a frame the game's rink mask keeps at eight. The launcher reads neither key and plays such a line.

The launcher's role. A line with the stitched archive is ended once the game is claimed, before a pair, for the
scaling filter the window's structural file does not name; the application plays it.
"""

from fractions import Fraction
import json
import os
from pathlib import Path
import re
import select
import shutil
import subprocess
import sys
import time

sys.path.insert(0, str(Path(__file__).with_name("amd_sides")))
import WindowLine as window  # noqa: E402

REFUSED = "The AMD application does not yet support %s (hm::application::StartUp)"
LAYOUT_FRAME = ("the picture a paused run keeps for the scoreboard's layout (HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR): "
                "its value is no absolute path of a directory")
METHOD = ("synchronizing the cameras again: the launch's options or overlay name stitching.sync_method=%s, and the "
          "settings of %s under the launch's own give %s; for another method than a game's cameras were "
          "synchronized with the application's configurator can drop the game's saved camera roles and offsets and "
          "synchronize the cameras again, which a line that plays does not")
PRECISION = ("making the rink mask again at another precision: the launch's options or overlay name "
             "pipeline.hmstitcher.properties.high-bit-depth=%s, which stitches at %s, and the rink mask of %s keeps "
             "the frame it was made from at %s (%s): the application's configurator makes the mask again for "
             "another precision, which a line that plays does not")
VIDEOS = {"ENCODE_FILE": ("program", "-program_8k_output-with-audio"),
          "ENCODE_PROGRAM_4K_FILE": ("program-4k", "-program_4k_output-with-audio"),
          "ENCODE_PROGRAM_MOBILE_FILE": ("program-mobile", "-program_mobile_output-with-audio"),
          "ENCODE_STITCHED_FILE": ("stitched", "-stitched_output-with-audio")}
EIGHT_BITS = ("stitching at eight bits by the launch's own word: the launch's options or overlay name "
              "pipeline.hmstitcher.properties.high-bit-depth=%s, which stitches at eight bits, and the settings of "
              "%s under the launch's own give %s; a stitch at eight bits that a launch's own word asks for is not "
              "played yet")
BITS = {"half4-bits": "ten bits", "rgba8": "eight bits"}
TELEMETRY = "pipeline.ds-playtracker.private-properties.telemetry-db-dir"
# The rate each role encodes an archive at where the line names none, in kilobits a second: the two programs
# read the cameras' rate their own ways.
KBPS = {True: 29506, False: 29372}
# A rate that is neither role's, and how many samples an archive's sound decodes to.
ANOTHER_KBPS = 31000
SAMPLES = 59392
TIMELINE = "rink.scoreboard.readings.record"
NO_FILTER = ("hstream-cli: INVALID_ARGUMENT: The stitched archive needs a scaling filter: "
             "pipeline.sink5.interpolation-method")


def finalize(words):
    """The finalizer: a manifest, the program under it with what it prints kept in the working directory and
    its input handed on, and the publication of what the program registered."""
    told = json.loads(os.environ["WINDOW_LINE_STAND_IN"])
    fault = told.get("fault")
    separator = words.index("--")
    command = words[separator + 1:]
    alone = "--telemetry-only" in words[:separator]
    game = Path(words[words.index("--game-dir") + 1])
    run_id = words[words.index("--run-id") + 1]
    work = Path(words[words.index("--work-root") + 1]) / game.name / "runs" / run_id
    work.mkdir(parents=True)
    manifest = work / "run.yaml"
    manifest.write_text(json.dumps(dict(state="running", outputs=[])) + "\n")
    receipt_path = game / "_hockeymon" / ("hstream-job-" + run_id + ".yaml")
    (game / "_hockeymon" / ".hm-output-publication.lock").write_bytes(b"")
    receipt_path.write_text(json.dumps(dict(state="admitted")) + "\n")
    print("Encoding job; log: " + str(work / "pipeline.log"), flush=True)
    with open(work / "pipeline.log", "w") as log:
        done = subprocess.run(command, env=dict(os.environ, HSTREAM_JOB_MANIFEST=str(manifest)), stdout=log,
                              stderr=subprocess.STDOUT)
    if done.returncode != 0:
        # What the program said is the run's, where its supervisor ends for it.
        sys.stdout.write((work / "pipeline.log").read_text())
        return done.returncode
    artifacts = []
    for output in json.loads(manifest.read_text())["outputs"]:
        if output["kind"] == "telemetry" and fault == "no_recording":
            continue
        if output["kind"] == "program" and fault == "archive_missing":
            continue
        destination = game / (game.name + output["name"])
        shutil.copy2(output["path"], destination)
        artifacts.append(dict(kind=output["kind"], destination=str(destination)))
        if output["kind"] not in ("telemetry", "scoreboard") and fault != "no_sidecar":
            sidecar = Path(str(destination) + ".hstream-archive.json")
            sidecar.write_text(json.dumps(dict(schema=1, game_id=game.name)) + "\n")
            artifacts.append(dict(kind="sidecar", video_kind=output["kind"], destination=str(sidecar)))
    receipt = dict(state="failed" if fault == "receipt_state" else "complete",
                   telemetry_only=alone != (fault == "receipt_kind"), artifacts=artifacts)
    receipt_path.write_text(json.dumps(receipt) + "\n")
    if fault != "work_left":
        shutil.rmtree(work)
    return 0


def nanoseconds(text):
    """A time as the window writes one: hours, minutes and seconds, with thousandths where there are any."""
    found = re.fullmatch(r"(\d\d):(\d\d):(\d\d)(?:\.(\d\d\d))?", text)
    if not found:
        return None
    hours, minutes, seconds, thousandths = (int(part or 0) for part in found.groups())
    return ((hours * 60 + minutes) * 60 + seconds) * 10**9 + thousandths * 10**6


def setting(document, key):
    for part in key.split("."):
        if not isinstance(document, dict) or part not in document:
            return None
        document = document[part]
    return document


def mode(value):
    """The precision's mode a value names: `auto`, `on` or `off`."""
    spelled = value if isinstance(value, str) else {True: "true", False: "false"}.get(value, str(value))
    return {"auto": "auto", "true": "on", "1": "on", "false": "off", "0": "off"}.get(spelled.lower())


def program(words):
    import yaml
    told = json.loads(os.environ["WINDOW_LINE_STAND_IN"])
    fault, application = told.get("fault"), told["application"]
    line = " ".join(words)
    # Either program refuses a launch whose parent is not the process the desktop's variable names.
    if os.environ.get("HSTREAM_UI_PARENT_PID", str(os.getppid())) != str(os.getppid()):
        print("hstream-cli refused a stale or invalid HSTREAM_UI_PARENT_PID", file=sys.stderr)
        return 78
    game, start, sinks, files, options, stitched, paced = None, None, None, [], {}, False, False
    # Every directory the line names for the database, in the line's order: the last one is the launch's.
    databases = []
    windows, active, reference, sources, shows = [], None, None, False, False
    stems = [word.literal.split("%1")[0] for word in window.WORDS]

    def no_line(why):
        print("no line of the window's that the stand-in plays: " + why, file=sys.stderr)
        return 2

    words = list(words)
    while words:
        word = words.pop(0)
        if word == "--show":
            # A word of a line with the render sink, for both programs (unit 30e).
            shows = True
        elif word == "-g":
            game = words.pop(0)
        elif word == "-c":
            files.append(words.pop(0))
        elif word == "--enable-sources=URI-MULTIPLE":
            sources = True
        elif word == "--render-realtime":
            paced = True
        elif word == "--stitching-calibration-only":
            stitched = True
        elif word.startswith("--output-label="):
            pass
        elif word.startswith("--enable-sinks="):
            sinks = word.split("=", 1)[1].split(",")
        elif word.startswith("--start-time="):
            start = nanoseconds(word.split("=", 1)[1])
        elif word.startswith("--stitch-frame-time="):
            reference = word.split("=", 1)[1]
        elif word.startswith("--ui-preview-windows="):
            windows = [entry.split(":", 1)[0] for entry in word.split("=", 1)[1].split(",")]
        elif word.startswith("--ui-preview-active="):
            active = word.split("=", 1)[1]
        elif word.startswith("--options="):
            for item in word[len("--options="):].split(","):
                key, value = item.split("=", 1)
                options[key] = value
                if key == TELEMETRY:
                    databases.append(value)
        else:
            return no_line(word)
        if not any(word.startswith(stem) for stem in stems + ["--options="]):
            return no_line(word)
    if game is None or start is None or not sinks or not sources or len(files) != 1:
        return no_line("its game, its start, its sinks, its sources or its structural file")
    structural = Path(told["structural"])
    if os.path.realpath(files[0]) != os.path.realpath(structural) or os.path.realpath(
            os.environ.get("HM_CONFIG_ROOT", "")) != os.path.realpath(structural.parent):
        return no_line("a structural file or a configuration root that is not the program's")
    renders = "RENDER" in sinks
    archives = [sink for sink in sinks if sink in VIDEOS]
    if set(sinks) - set(VIDEOS) - {"RENDER", "FAKE"} or (renders != bool(windows)) or (paced and not renders):
        return no_line("its sinks or its windows")
    if shows != renders:
        return no_line("`--show` on a line with a preview, and on no other")
    if renders and (os.environ.get("HSTREAM_AMD_PREVIEW_OFFSCREEN") != "1" or (
            "stitched" not in windows or (not stitched and "program" not in windows))):
        return no_line("a preview into a window, or without the windows the window names")
    if stitched and archives:
        return no_line("an archive on the stitched line")
    # The stitched preview's group, whole, on the stitched line and on no other.
    group = dict(item.split("=", 1) for item in window.CONSTANT_GROUP.split(","))
    if stitched != all(options.get(key) == value for key, value in group.items()) or (
            not stitched and any(key in options for key in group)):
        return no_line("the stitched preview's whole group on the stitched line, and on no other")
    if (os.environ.get(window.LAYOUT_FRAMES) is None) != bool(told.get("control")):
        return no_line("the scoreboard layout's variable, which the window sets for every launch and a case's "
                       "launch without it leaves out")
    root = Path(os.environ["HM_GAME_DIR"]) / game
    state = root / "_hockeymon"
    saved = yaml.safe_load((state / "config.yaml").read_text()) or {}
    baseline = yaml.safe_load((structural.parent / "baseline.yaml").read_text())
    # The reference's word on every line of a game whose reference is not the baseline's, and on no other.
    REFERENCE = "stitching.stitch_frame_time"
    of_the_game = setting(saved, REFERENCE) if setting(saved, REFERENCE) is not None else setting(baseline, REFERENCE)
    expected = None if of_the_game == setting(baseline, REFERENCE) else str(of_the_game)
    if reference != expected:
        return no_line("the reference's word where the game's reference is not the baseline's, and nowhere else")
    manifest = os.environ.get("HSTREAM_JOB_MANIFEST")
    records = bool(databases) and options.get("hstream_ui.job.capture_telemetry") == "true"
    # The words the window writes in the line's state.
    kept_timeline = setting(saved, TIMELINE) if setting(saved, TIMELINE) is not None else setting(baseline, TIMELINE)
    told_none = options.get(TIMELINE) == "false"
    if TIMELINE in options and not told_none or told_none != bool(kept_timeline and not stitched and not archives):
        return no_line("a Play of Program without an archive is told to keep no timeline, and no other line is")
    if manifest:
        if records and (len(databases) != 2 or os.path.realpath(databases[1]) != os.path.realpath(
                Path(manifest).parent)):
            return no_line("a managed run that records names the database's directory twice, the run's own last")
    elif len(databases) > 2 or (len(databases) == 2) != records:
        return no_line("the database's directory once without a run, and twice for a run that records")
    cache = os.environ.get(window.RUNTIME_CACHE)
    if not manifest and not (records or archives) and not (cache and os.path.isdir(cache)):
        return no_line("a launch that is no managed run has a runtime cache")

    def refuse(words_of_it, wrong):
        """The application's refusal before the game is claimed: one line and the status, and nothing else."""
        print(REFUSED % ("something else" if fault == wrong + "_words" else words_of_it), file=sys.stderr)
        if fault == wrong + "_claims":
            (state / "game-operation.yaml").write_text("owner: stand-in\n")
        if fault == wrong + "_writes":
            (state / "manifest.json").write_bytes((state / "manifest.json").read_bytes())
        if fault == wrong + "_makes" and options.get("pipeline.ds-playtracker.private-properties.telemetry-db-dir"):
            Path(options["pipeline.ds-playtracker.private-properties.telemetry-db-dir"]).mkdir(parents=True)
        if fault == wrong + "_keeps":
            (Path(os.environ[window.LAYOUT_FRAMES]) / "frame.png").write_text("a picture nobody paused for\n")
        return 1 if fault == wrong + "_status" else 78

    if application:
        if os.environ.get("HSTREAM_AMD_PROGRAM_RUNNER"):
            print(REFUSED % ("starting a launch: " + line), file=sys.stderr)
            return 78
        frames = os.environ.get("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR")
        if frames is not None and not (frames.startswith("/") and os.path.isdir(frames)):
            print(REFUSED % LAYOUT_FRAME, file=sys.stderr)
            return 78
    # The two settings of the calibration the window names on every line: the launcher reads neither.
    method = options.get("stitching.sync_method")
    saved_method = setting(saved, "stitching.sync_method") or setting(baseline, "stitching.sync_method")
    refuses = application != (fault == "launcher_refuses")
    if refuses and method != saved_method and fault != "method_plays" or fault == "refuses_all":
        return refuse(METHOD % (method, game, saved_method), "method")
    key = "pipeline.hmstitcher.properties.high-bit-depth"
    named = mode(options.get(key))
    kept = None
    frame = setting(saved, "rink.mask_frame") or {}
    if frame.get("input_id") and frame.get("selection") != "auto":
        kept = yaml.safe_load((state / "rink-mask-input" / frame["input_id"] / "manifest.yaml").read_text())["format"]
    under = setting(saved, key) if setting(saved, key) is not None else setting(baseline, key)
    resolved = mode(under)
    moved = refuses and named != resolved and fault != "precision_plays"
    if moved or fault == "refuses_moved":
        # The cameras of the stand-in's recording are ten bits deep, so `auto` is ten bits.
        if named == "off" and fault != "eight_bits_compared":
            spelled = {True: "true", False: "false"}.get(under, str(under))
            return refuse(EIGHT_BITS % (options[key], game, spelled), "precision")
        compared = kept and not stitched
        if compared and (kept == "rgba8" or named == "off") or fault == "refuses_moved":
            ten = named != "off"
            return refuse(PRECISION % (options[key], "ten bits" if ten else "eight bits", game,
                                       BITS.get(kept, "no bits"), kept), "precision")

    claim = state / "game-operation.yaml"
    claim.write_text("owner: stand-in\n")
    # The launcher assumes no scaling filter for the stitched archive, and the window's structural file names
    # none: it ends the launch once the game is claimed, before a pair. The application plays.
    if "ENCODE_STITCHED_FILE" in archives and application == (fault == "filter_by_the_application") \
            and fault != "filter_plays":
        print(NO_FILTER if fault != "filter_words" else NO_FILTER + " at all", file=sys.stderr, flush=True)
        if fault == "filter_pair":
            print("HSTREAM_AMD_FRAME sequence=0 time-ns=%d" % start, flush=True)
        if fault == "filter_writes":
            (state / "seam_file.png").write_text("another seam\n")
        if fault == "filter_timeline":
            (root / (game + "_scoreboard-1.jsonl")).write_text("{}\n")
        if fault == "filter_keeps":
            (Path(os.environ[window.LAYOUT_FRAMES]) / "frame.png").write_text("a picture nobody paused for\n")
        if fault != "filter_claim_left":
            claim.unlink()
        return 3 if fault == "filter_status" else 1
    rate = Fraction(*told["rate"])
    period = Fraction(10**9) / rate
    shown = active if renders and active != "none" else None
    first = 2 if application else 1
    if fault == "other_request":
        first += 1
    played, pending, stopped = 0, "", False
    # The rate each archive is encoded at, said as it is opened, and which pictures the archives hold.
    kbps = KBPS[application != (fault == "the_others_rate")]
    with_the_variable = os.environ.get(window.LAYOUT_FRAMES) is not None
    if fault == "variable_changes_the_rate" and with_the_variable:
        kbps = ANOTHER_KBPS
    for number, sink in enumerate(archives if fault != "no_rate" else []):
        print("HSTREAM_AMD_ARCHIVE sink=%d width=3840 height=2160 bitrate-kbps=%d" % (number + 2, kbps), flush=True)
    pictures = dict(kbps=kbps, picture="the line's", times="the pairs'", codec="hevc", sound="the line's",
                    samples=SAMPLES)
    if fault == "variable_changes_the_picture" and with_the_variable:
        pictures["picture"] = "the line's as the variable changes them"
    if fault == "variable_changes_the_rate" and with_the_variable:
        pictures["picture"] = "the line's as another rate encodes them"
    if fault == "variable_changes_the_sound" and with_the_variable or fault == "other_sound":
        pictures["sound"] = "other samples"
    if fault == "longer_sound":
        # A stop at another pair: more samples, and the shorter archive's last are not the longer's there.
        pictures.update(sound="the line's to another end", samples=SAMPLES + 2048)
    if fault == "the_others_rate":
        pictures["picture"] = "the line's as the other program encodes them"
    if fault == "other_times":
        pictures["times"] = "other times"
    if fault == "another_codec":
        pictures["codec"] = "h264"
    if fault == "breaks_a_rule":
        pictures["rule"] = "the sound is 0.700000 s long and the video 0.600000 s: more than one AAC frame apart"
    # The play tracker's database, in the directory the line names last, said once.
    database = None
    if records:
        database = Path(databases[0 if fault == "records_in_the_first" else -1]) / (game + "_telemetry-1.db")
        print("HSTREAM_TELEMETRY manifest=%s" % database, flush=True)
    if fault == "names_a_database" and not records:
        print("HSTREAM_TELEMETRY manifest=%s" % (root / "telemetry.db"), flush=True)
    for pair in range(told["pairs"]):
        moment = start + int(pair * period) + (2 * int(period) if fault == "late_first" else 0)
        sequence = pair + (1 if fault == "gap" and pair >= 5 else 0)
        print("HSTREAM_AMD_FRAME sequence=%d time-ns=%d" % (sequence, moment), flush=True)
        played += 1
        if pair == 0 and (shown and fault != "never_ready" or fault == "ready_unshown"):
            for _ in range(2 if fault == "ready_twice" else 1):
                print("HSTREAM_PREVIEW channel=%s status=ready generation=%d message=First GPU frame presented "
                      "resolution=1280x720" % (shown or "program", first), flush=True)
        time.sleep(told["pace"])
        while select.select([sys.stdin], [], [], 0)[0]:
            byte = os.read(sys.stdin.fileno(), 1)
            if not byte:
                break
            pending += byte.decode()
            if pending.endswith("q\n"):
                stopped = True
        if stopped:
            break
    for channel in windows if renders else []:
        print("HSTREAM_AMD_PREVIEW_DRAWN channel=%s pictures=%d cleared=0" % (
            channel, played if channel == shown else 0), flush=True)
    print("HSTREAM_AMD_COMPLETE frames=%d track-observations=%d" % (
        played + (1 if fault == "last_other_count" else 0), 0 if stitched else played), flush=True)
    # What a playback writes into a game.
    (state / "manifest.json").write_bytes((state / "manifest.json").read_bytes())
    if fault == "writes_an_artifact":
        (state / "seam_file.png").write_text("another seam\n")
    if fault == "writes_where_it_stands":
        Path("left-here.txt").write_text("a file in the launch's working directory\n")
    if fault == "writes_a_timeline":
        # A scoreboard timeline, said as the application says one, and registered where a run has a manifest.
        timeline = (Path(manifest).parent if manifest else root) / (game + "_scoreboard.jsonl")
        print("Scoreboard timeline: 3 readings in %s" % timeline, flush=True)
        if manifest:
            timeline.write_text("{}\n")
            run = json.loads(Path(manifest).read_text())
            run["outputs"].append(dict(kind="scoreboard", path=str(timeline), name="_scoreboard-1.jsonl"))
            Path(manifest).write_text(json.dumps(run) + "\n")
    if fault == "leaves_a_timeline":
        (root / (game + "_scoreboard-1.jsonl")).write_text("{}\n")
    if fault == "timeline_under_the_output_root" and databases:
        # A timeline's file under the case's output root: in the game's directory there, which is the first
        # directory the line names for the database.
        Path(databases[0]).mkdir(parents=True, exist_ok=True)
        (Path(databases[0]) / (game + "_scoreboard-1.jsonl")).write_text("{}\n")
    if fault == "keeps_a_picture":
        (Path(os.environ[window.LAYOUT_FRAMES]) / "frame.png").write_text("a picture nobody paused for\n")
    if manifest:
        run = json.loads(Path(manifest).read_text())
        work = Path(manifest).parent
        for sink in archives:
            kind, stem = VIDEOS[sink]
            path = work / (kind + ".mp4")
            path.write_text(json.dumps(dict(pictures, frames=played)) + "\n")
            run["outputs"].append(dict(kind=kind, path=str(path), name=stem + "-1.mp4"))
        if records:
            database.parent.mkdir(parents=True, exist_ok=True)
            database.write_text(json.dumps(dict(samples=played)) + "\n")
            run["outputs"].append(dict(kind="telemetry", path=str(database), name="_telemetry-1.db"))
        Path(manifest).write_text(json.dumps(run) + "\n")
    if fault != "claim_left":
        claim.unlink()
    return 3 if fault == "status" else 0


def main():
    words = sys.argv[1:]
    if words and words[0] == "--finalize":
        return finalize(words[1:])
    return program(words)


if __name__ == "__main__":
    sys.exit(main())
