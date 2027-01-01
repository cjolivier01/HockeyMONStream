#!/usr/bin/env python3
"""The kept records of the main window's launches that calibrate, made again by a desktop and compared.

    AmdWindowCalibrationRecorded.py [--keep DIRECTORY] [RECORD...]

A kept record (amd_cases/window_records/NAME.yaml) is what a desktop gave its runner for one state of a
calibration it had still to make. amd_window_calibration_record_test holds the records to the window's list
without a desktop. This starts one: for each record it makes a game of its own with the first recording of
each camera of a real game, starts the desktop's own test program on it offscreen with the switches the
record's state asks for and with the recorder as its runner (AmdWindowRecorder.py), and compares the launch
the desktop makes, in its normal form, with the kept record: the line, the variables and the game's settings
as the launch meets them. A desktop whose window plans a calibration otherwise, or writes another line for
the state, fails it; so does a pair of cameras other than the one the records are of, by the optics the
window reads of them.

The test asks for no GPU and no display: the desktop runs on Qt's offscreen platform and launches nothing
but the recorder, which ends at once. The desktop's test then reports its run as failed, which is what a
runner that ends is. Nothing in the rule keeps a GPU out of the desktop's reach: where it is run decides that.

Each desktop is a launch in a session of its own that ends with this test (AmdProgramLifecycleTest.py,
launched_apart): a desktop that outlives its limit is ended with its session's group, and a test that is
killed leaves none. Whatever is still in a desktop's session when it has ended fails the record.

The environment names what is not the rule's own:
  HSTREAM_AMD_TEST_DESKTOP   the desktop's built test program (//src/apps/hstream-ui:hstream_ui_test), with the
                             desktop and the launcher beside it as a build of them leaves them
  HM_GAME_DIR, HSTREAM_AMD_TEST_GAME_ID
                             a game with both cameras' recordings, whose settings list them
  HM_CONFIG_ROOT             the configuration's directory, where it is not the one of this file's checkout
With --keep the records are written, as the desktop gave them, into DIRECTORY (NAME.yaml, under the state the
kept record of that name has): a record is read before it is kept.
docs/gpu-backend-one-application-plan.md, unit 30i.
"""

import os
from pathlib import Path
import shlex
import signal
import subprocess
import sys
import tempfile

import yaml

from AmdProgramLifecycleTest import launched_apart
import AmdWindowRecorder as recorder

RECORDS = Path(__file__).resolve().parent / "amd_cases" / "window_records"
# How long the desktop's test waits for a run before it gives one up, in milliseconds: its runner ends at once.
PATIENCE_MS = "15000"
# How long a desktop may take for one record, in seconds, before it is ended with its session's group.
LIMIT = 900
# The desktop's names of the window's exports, by the sink each is.
EXPORTS = {"ENCODE_FILE": "archive-file", "ENCODE_STITCHED_FILE": "archive-stitched",
           "ENCODE_PROGRAM_4K_FILE": "archive-program-4k"}


def switches(state):
    """The switches of the desktop's test that put the window into a record's state."""
    named = {"HSTREAM_UI_E2E_OUTPUTS": ",".join(EXPORTS[sink] for sink in state.get("archives") or [])}
    if state.get("calibration_mode"):
        named["HSTREAM_UI_E2E_RUN_MODE"] = "stitch-calibration"
    if state.get("embedded", True):
        named["HSTREAM_UI_TEST_FORCE_EMBEDDED_PREVIEW"] = "1"
    assert not state.get("render", True), "the desktop's test switches Render off where it checks no window"
    assert state.get("archives"), "the desktop's test asks for an export where it checks no window"
    return named


def recorded(name, state, before, desktop, source, configuration, scratch):
    """The launch a desktop makes for `state` on a game of the test's own, in the record's normal form; with
    `before`, the settings the game has beside its cameras' lists when the desktop opens it."""
    listed = yaml.safe_load((source / "_hockeymon" / "config.yaml").read_text())["game"]["videos"]
    game = scratch / "games" / "game"
    (game / "_hockeymon").mkdir(parents=True)
    first = {}
    for side in ("left", "right"):
        first[side] = str(listed[side][0])
        (game / first[side]).symlink_to(os.path.realpath(source / first[side]))
    settings = dict(before or {})
    settings["game"] = dict(settings.get("game") or {}, videos={side: [first[side]] for side in ("left", "right")})
    (game / "_hockeymon" / "config.yaml").write_text(yaml.safe_dump(settings, sort_keys=False))
    for directory in ("config", "state", "cache", "runtime", "tmp", "output", "home", "stands"):
        (scratch / directory).mkdir()
    (scratch / "runtime").chmod(0o700)
    runner = scratch / "recorder"
    runner.write_text("#!/bin/sh\nexec %s -B %s \"$@\"\n" % (
        shlex.quote(sys.executable), shlex.quote(recorder.__file__)))
    runner.chmod(0o755)
    environment = dict(
        PATH="/usr/bin:/bin", HOME=str(scratch / "home"), LANG="C.UTF-8", QT_QPA_PLATFORM="offscreen",
        XDG_CONFIG_HOME=str(scratch / "config"), XDG_STATE_HOME=str(scratch / "state"),
        XDG_CACHE_HOME=str(scratch / "cache"), XDG_RUNTIME_DIR=str(scratch / "runtime"), TMPDIR=str(scratch / "tmp"),
        HM_GAME_DIR=str(scratch / "games"), HM_CONFIG_ROOT=str(configuration),
        HM_OUTPUT_WORK_DIR=str(scratch / "output"),
        HSTREAM_UI_E2E_GAME_ID="game", HSTREAM_UI_E2E_ARTIFACT_DIR=str(scratch / "artifacts"),
        HSTREAM_UI_E2E_TIMEOUT_MS=PATIENCE_MS, HSTREAM_UI_TEST_RUNNER=str(runner),
        WINDOW_RECORD=str(scratch / "records"))
    environment.update(switches(state))
    # A proxy the caller names is the desktop's too.
    environment.update({name: value for name, value in os.environ.items() if name.lower().endswith("_proxy")})
    process = launched_apart([str(desktop)], env=environment, cwd=scratch / "stands", stdin=subprocess.DEVNULL,
                             stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    late = False
    try:
        said, _ = process.communicate(timeout=LIMIT)
    except subprocess.TimeoutExpired:
        late = True
        try:
            # The desktop and what it started in its session's first group.
            os.killpg(process.pid, signal.SIGKILL)
        except OSError:
            pass
        said, _ = process.communicate()
    left = subprocess.run(["pgrep", "-s", str(process.pid)], capture_output=True, text=True).stdout.split()
    assert not late, (name, "the desktop did not end in %d s and was ended" % LIMIT, said[-3000:])
    assert not left, (name, "the desktop left processes in its session", left, said[-3000:])
    launches = sorted((scratch / "records").glob("launch-*")) if (scratch / "records").is_dir() else []
    assert launches, (name, "the desktop launched nothing", process.returncode, said[-3000:])
    return recorder.normal(launches[0]), len(launches)


def differences(kept, made, where=""):
    """Where two records differ, a line each."""
    if isinstance(kept, dict) and isinstance(made, dict):
        found = []
        for key in sorted(set(kept) | set(made), key=str):
            if key not in kept:
                found.append("%s%s: the desktop has %r, the record nothing" % (where, key, made[key]))
            elif key not in made:
                found.append("%s%s: the record has %r, the desktop nothing" % (where, key, kept[key]))
            else:
                found += differences(kept[key], made[key], "%s%s." % (where, key))
        return found
    if isinstance(kept, list) and isinstance(made, list) and len(kept) == len(made):
        return [line for index, pair in enumerate(zip(kept, made))
                for line in differences(pair[0], pair[1], "%s%d." % (where, index))]
    return [] if kept == made else ["%s the record has %r, the desktop %r" % (where.rstrip("."), kept, made)]


def main(arguments):
    keep = None
    if arguments[:1] == ["--keep"]:
        keep, arguments = Path(arguments[1]), arguments[2:]
        keep.mkdir(parents=True, exist_ok=True)
    desktop = Path(os.environ["HSTREAM_AMD_TEST_DESKTOP"]).resolve()
    source = Path(os.environ["HM_GAME_DIR"]) / os.environ["HSTREAM_AMD_TEST_GAME_ID"]
    configuration = Path(os.environ.get("HM_CONFIG_ROOT") or Path(__file__).resolve().parents[3] / "configs")
    assert desktop.is_file() and (configuration / "baseline.yaml").is_file(), (str(desktop), str(configuration))
    names = arguments or sorted(path.stem for path in RECORDS.glob("*.yaml"))
    failed = []
    for name in names:
        text = (RECORDS / (name + ".yaml")).read_text()
        kept = yaml.safe_load(text)
        with tempfile.TemporaryDirectory(prefix="window-recorded-") as scratch:
            try:
                made, launches = recorded(name, kept["state"], kept.get("before"), desktop, source, configuration,
                                          Path(scratch))
            except AssertionError as error:
                print("=== %s FAILED: %s" % (name, str(error)[:3000]), flush=True)
                failed.append(name)
                continue
        if keep:
            head = "".join(line + "\n" for line in text.splitlines() if line.startswith("#"))
            first = {key: kept[key] for key in ("state", "before") if key in kept}
            (keep / (name + ".yaml")).write_text(
                head + yaml.safe_dump(first, sort_keys=False, default_flow_style=None, width=110)
                + yaml.safe_dump(made, sort_keys=False, default_flow_style=False, width=110))
        found = [line for part in ("words", "variables", "settings")
                 for line in differences(kept.get(part) or type(made[part])(), made[part], part + ".")]
        print("=== %s: %d launches by the desktop; %d words, %d variables; %s" % (
            name, launches, len(made["words"]), len(made["variables"]),
            "the record" if not found else "%d differences" % len(found)), flush=True)
        for line in found[:40]:
            print("    " + line[:300])
        if found:
            failed.append(name)
    print("%d records made again, %d differ: %s" % (len(names), len(failed), " ".join(failed)))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
