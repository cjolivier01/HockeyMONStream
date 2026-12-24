"""A game whose settings rotate the stitched output calibrates on AMD, plays, and keeps playing.

A launch at another rotation than the saved mask's makes the mask again with the alignment kept.
Runs ordinary AMD Play on a private recording that holds only the two cameras and a saved rotation. Requires
HM_GAME_DIR, HSTREAM_AMD_TEST_GAME_ID and HSTREAM_AMD_TEST_START_SECONDS, like the one-pass calibration test,
whose launch this uses.
"""
from pathlib import Path
import base64
import json
import os
import re
import signal
import subprocess
import sys
import tempfile

import yaml

from AmdOnePassCalibrationTest import check_restart, run, set_saved_scalar
from AmdProgramLifecycleTest import clean_environment, dialogue, write_scoreboard_corners

ROTATION = 2.5
# The streaming runner says this once, where it configures the shared stitcher. The default runner has no
# such line: its own stitch stage does not rotate.
SHARED_GRAPH = "HSTREAM_HIGH_BIT_DEPTH mode=forced-on"


def frames(log):
    return len(re.findall(r"^HSTREAM_AMD_FRAME ", log, re.M))


def leaves(node, path=""):
    """A settings document as its leaves by dotted path."""
    if not isinstance(node, dict):
        return {path[1:]: node}
    found = {}
    for key, value in node.items():
        found.update(leaves(value, path + "." + str(key)))
    return found


def save_rotation(state, rotation):
    """What the desktop's Save Preset leaves in a calibrated game whose Rotation control changed.

    It writes the angle, drops what belongs to the old output from the settings (the output's name and the
    mask's description, `invalidate_rotation_dependent_artifacts`), marks the mask pending and removes the
    mask's files. The alignment stays. Every byte outside those entries is kept: the camera receipt includes
    YAML scalar spellings.
    """
    config = state / "config.yaml"
    text = config.read_text()
    wanted = yaml.safe_load(text)
    assert not (wanted["rink"].get("scoreboard") or {}).get("perspective_polygon"), "This game has corners to retire"
    text = set_saved_scalar(text, ["stitching", "post_stitch_rotate_degrees"], str(rotation))
    text = set_saved_scalar(text, ["hstream_ui", "stitching_calibration", "rink_mask_status"], "pending")
    wanted["stitching"]["post_stitch_rotate_degrees"] = rotation
    wanted["hstream_ui"]["stitching_calibration"]["rink_mask_status"] = "pending"
    for name in ("stitched_output_generation", "stitched_output_persisted_rotation_degrees", "mask_frame",
                 "ice_contours_mask_count", "ice_contours_mask_centroid", "ice_contours_combined_bbox"):
        wanted["rink"].pop(name, None)
        rink = next(child for key, child in yaml.compose(text).value if key.value == "rink")
        for key, child in rink.value:
            if key.value == name:
                # The entry's lines: from the start of its key's line to the line after its value. A block
                # value ends at the next line's indentation, any other in the middle of its last line.
                first = text.rfind("\n", 0, key.start_mark.index) + 1
                end = child.end_mark.index
                line = text.rfind("\n", 0, end) + 1
                last = line if not text[line:end].strip() else (text.find("\n", end) + 1 or len(text))
                text = text[:first] + text[last:]
    assert yaml.safe_load(text) == wanted, "The saved game was not edited as intended"
    for stale in list(state.glob("rink_mask_*.png")) + [state / "s.png"]:
        stale.unlink(missing_ok=True)
    config.write_text(text)


def stopped_in_mask_pass(cli, game, start, env, *extra):
    """The launch of `run`, ended by SIGTERM as soon as its mask pass has started. Returns what it printed."""
    command = [cli, "-g", game.name, "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE", "--start-time=" + start,
               "-t=0.25",
               "--options=stitching.control_point_matcher=akaze-hamming,"
               "stitching.control_point_filtering.epipolar_ransac=true,"
               "stitching.control_point_filtering.homography_consistency=true,"
               "pipeline.hmstitcher.calibration-frame-count=1,stitching.max_output_width=2048,"
               "stitching.rink_mask_frame_time=-00:00:01,telemetry.enabled=0,pipeline.hmplaycropper.show-scoreboard=0",
               "--options=pipeline.primary-gie.config-file=config_infer_yolov8_hockey.yaml", *extra]
    process = subprocess.Popen(command, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                               text=True, env=env)
    log, stopped = [], False
    for line in process.stdout:
        log.append(line)
        if not stopped and line.startswith("HSTREAM_CALIBRATION stage=rink-mask status=started"):
            process.send_signal(signal.SIGTERM)
            stopped = True
    code = process.wait(timeout=300)
    assert stopped and code != 0, (stopped, code, "".join(log)[-4000:])
    assert not (game / "_hockeymon/game-operation.yaml").exists(), "Game still owned after a stopped launch"
    return "".join(log)


def stitcher_rotation(cli, game, start, env):
    """What the stitcher's own property reads while the game plays, asked for as the Pipeline tab asks."""
    prefix = "HSTREAM_PIPELINE_INSPECTOR "
    read = {}

    def record(kind, request):
        def match(line):
            if not line.startswith(prefix):
                return None
            parsed = json.loads(line[len(prefix):])
            wanted = parsed["kind"] == kind and parsed["requestId"] == request and parsed["status"] == "ok"
            return parsed if wanted else None
        return match

    def properties_of_stitcher(parsed):
        path = {node["name"]: node["path"] for node in parsed["nodes"]}["hmstitcher0"]
        return "@inspect-properties 2 0 1 0 " + base64.b64encode(path.encode()).decode()

    def rotation(parsed):
        read.update({entry["name"]: entry for entry in parsed["properties"]})
        return "@quit"

    steps = [(record("session", 0), "@inspect-pipeline 1 0 1"), (record("graph", 1), properties_of_stitcher),
             (record("properties", 2), rotation)]
    # The launch of `run`, long enough to be talked to.
    code, log, taken = dialogue(
        [cli, "-g", game.name, "--enable-sources=URI-MULTIPLE", "--enable-sinks=FAKE", "--start-time=" + start,
         "-t=20",
         "--options=stitching.control_point_matcher=akaze-hamming,"
         "stitching.control_point_filtering.epipolar_ransac=true,"
         "stitching.control_point_filtering.homography_consistency=true,"
         "pipeline.hmstitcher.calibration-frame-count=1,stitching.max_output_width=2048,"
         "stitching.rink_mask_frame_time=-00:00:01,telemetry.enabled=0,pipeline.hmplaycropper.show-scoreboard=0",
         "--options=pipeline.primary-gie.config-file=config_infer_yolov8_hockey.yaml"], env, steps)
    assert taken == len(steps) and code == 0, ("the run stopped answering at step", taken, code, "".join(log)[-3000:])
    assert not (game / "_hockeymon/game-operation.yaml").exists(), "Game still owned after CLI exit"
    return float(read["post-stitch-rotate-degrees"]["value"])


def main():
    cli, snapshot = (str(Path(arg).resolve()) for arg in sys.argv[1:])
    source = Path(os.environ["HM_GAME_DIR"]) / os.environ["HSTREAM_AMD_TEST_GAME_ID"]
    start = os.environ["HSTREAM_AMD_TEST_START_SECONDS"]
    cameras = yaml.safe_load((source / "_hockeymon/config.yaml").read_text())["game"]["videos"]
    with tempfile.TemporaryDirectory(prefix="amd-saved-rotation-") as tmp:
        root = Path(tmp)
        game = root / "rotated-game"
        for side in ("left", "right"):
            for chapter in cameras[side]:
                path = source / chapter
                destination = game / (path.relative_to(source) if path.is_relative_to(source) else path.name)
                destination.parent.mkdir(parents=True, exist_ok=True)
                destination.symlink_to(path.resolve(strict=True))
        env = clean_environment()
        env.update(HM_GAME_DIR=str(root), HM_OUTPUT_WORK_DIR=str(root / "output"),
                   HSTREAM_USER_CONFIG_SNAPSHOT=snapshot)
        state = game / "_hockeymon"
        config, mask = state / "config.yaml", state / "rink_mask_0.png"
        # The game's own settings ask for the rotation before anything is calibrated, as a saved preset does.
        state.mkdir()
        config.write_text("stitching:\n  post_stitch_rotate_degrees: %s\n" % ROTATION)

        # Ordinary Play calibrates the cameras, makes the rink mask of the rotated output and plays Program.
        log = run(cli, game, start, env)
        assert check_restart(log) > 0, "The calibrated game tracked nothing"
        assert SHARED_GRAPH in log, "A rotated output was not given to the shared graph"
        saved = yaml.safe_load(config.read_text())
        calibration = saved["hstream_ui"]["stitching_calibration"]
        assert calibration["status"] == calibration["rink_mask_status"] == "complete", calibration
        # The mask is the rotated output's: its name holds the angle, and the launcher's own record of the
        # angle a mask was made for holds it too, which is what keeps an NVIDIA launch from making it again.
        output = saved["rink"]["stitched_output_generation"]
        assert "\npost-stitch-rotate-degrees:%s\n" % ROTATION in output, output
        assert saved["rink"]["stitched_output_persisted_rotation_degrees"] == ROTATION, saved["rink"]
        assert saved["stitching"]["generated_field_mask_post_stitch_rotate_degrees"] == ROTATION, saved["stitching"]
        assert saved["stitching"]["post_stitch_rotate_degrees"] == ROTATION, saved["stitching"]
        settled, picture = config.read_bytes(), mask.read_bytes()

        def unchanged(what):
            assert config.read_bytes() == settled and mask.read_bytes() == picture, what + " changed the saved game"

        # Played again, the saved game calibrates nothing, and plays through the same graph.
        again = run(cli, game, start, env)
        assert "HSTREAM_CALIBRATION " not in again and frames(again) > 0 and SHARED_GRAPH in again, again[-4000:]
        unchanged("A second Play")
        # The option that names the saved rotation plays it too, whether or not the settings say the same.
        named = run(cli, game, start, env, "--stitch-rotate-degrees=%s" % ROTATION)
        assert "HSTREAM_CALIBRATION " not in named and frames(named) > 0, named[-4000:]
        unchanged("Play at the saved rotation")
        # Another rotation is not the output the mask was saved for. The launch drops that mask and the
        # scoreboard corners saved with it, makes the mask again for its own output with the alignment kept,
        # and plays, as the NVIDIA launcher does. The launch's angle is not saved.
        alignment = (state / "stitching_generation_id").read_bytes()
        owner = calibration["invalidation_id"]

        def played_another(log, angle, shared):
            assert "rotated by %s degrees and the game's rink mask was made for" % angle in log, log[-4000:]
            assert check_restart(log) > 0, "The launch at another rotation tracked nothing"
            assert (SHARED_GRAPH in log) == shared, "The launch at %s degrees ran the wrong graph" % angle
            now = yaml.safe_load(config.read_text())
            assert "\npost-stitch-rotate-degrees:%s\n" % angle in now["rink"]["stitched_output_generation"], now["rink"]
            assert now["stitching"]["generated_field_mask_post_stitch_rotate_degrees"] == float(angle), now["stitching"]
            assert now["stitching"]["post_stitch_rotate_degrees"] == ROTATION, "A launch's angle was saved"
            assert now["rink"]["scoreboard"]["perspective_polygon"] is None, now["rink"]["scoreboard"]
            assert (state / "stitching_generation_id").read_bytes() == alignment, "The launch replaced the maps"
            kept = now["hstream_ui"]["stitching_calibration"]
            assert kept["invalidation_id"] == owner and kept["status"] == kept["rink_mask_status"] == "complete", kept
            return now

        # Corners chosen on the saved output, to see them go with it. The overlay is off in these launches.
        config.write_text(set_saved_scalar(config.read_text(), ["rink", "scoreboard", "perspective_polygon"],
                                           "[[100, 100], [300, 100], [300, 180], [100, 180]]"))
        # A launch at another rotation writes nothing of the saved output until the calibration it resumes has
        # taken it: every refusal of the launch's own comes first, and leaves the saved output as it was. A
        # launch that must replay a recording needs the calibration the recording was made with.
        cornered = config.read_bytes()
        replay = run(cli, game, start, env, "--stitch-rotate-degrees=4", "--require-telemetry-replay", succeeds=False)
        assert "Historical telemetry requires its original completed calibration" in replay, replay[-4000:]
        assert "HSTREAM_CALIBRATION " not in replay and frames(replay) == 0, replay[-4000:]
        assert config.read_bytes() == cornered and mask.read_bytes() == picture, "A refused launch changed the game"
        # So is what the launch's own settings and sinks rule out: a blend the shared graph does not take, and
        # the stitched archive on the default runner, which an unrotated launch without telemetry is.
        for extra, said in ((("--stitch-rotate-degrees=4", "--options=stitching.max_blend_levels=5"),
                             "Streaming Program supports eleven Laplacian blend levels"),
                            (("--options=stitching.post_stitch_rotate_degrees=null",
                              "--enable-sinks=ENCODE_STITCHED_FILE"), "AMD Program has no stitched archive sink")):
            ruled_out = run(cli, game, start, env, *extra, succeeds=False)
            assert said in ruled_out and frames(ruled_out) == 0, (extra, ruled_out[-4000:])
            assert "making the mask again" not in ruled_out and "HSTREAM_CALIBRATION " not in ruled_out, (
                extra, ruled_out[-4000:])
            assert config.read_bytes() == cornered and mask.read_bytes() == picture, (
                "A refused launch changed the game", extra)
        # So is a launch the calibration turns down when it reserves: a reference of the launch's own that is
        # not the saved solve's. At the saved rotation Program refuses the same launch.
        referenced = run(cli, game, start, env, "--stitch-rotate-degrees=4", "--stitch-frame-time=00:00:45",
                         succeeds=False)
        assert "Calibration reference time changed for the current generation" in referenced, referenced[-4000:]
        assert "making the mask again" not in referenced and frames(referenced) == 0, referenced[-4000:]
        assert config.read_bytes() == cornered and mask.read_bytes() == picture, "A refused launch changed the game"
        # And one that is turned down behind the reservation, with its cameras open: a start past the end of
        # the recording, where no calibration frame is. The reservation has written the one setting it binds
        # for a completed calibration, `stitching.auto_input_lens_frozen`, and nothing else: the saved output,
        # its mask, the corners, the record and the calibration's own state are as they were.
        def behind_the_reservation():
            was, now = leaves(yaml.safe_load(cornered)), leaves(yaml.safe_load(config.read_text()))
            changed = sorted(key for key in set(was) | set(now) if was.get(key) != now.get(key))
            assert mask.read_bytes() == picture and changed in ([], ["stitching.auto_input_lens_frozen"]), (
                "A refused launch changed the game", changed)
            config.write_bytes(cornered)

        late = run(cli, game, "360000", env, "--stitch-rotate-degrees=4", succeeds=False)
        assert "First calibration frame is outside the synchronized recording" in late, late[-4000:]
        assert "making the mask again" not in late and frames(late) == 0, late[-4000:]
        behind_the_reservation()
        # So is a setting only the mask's own pass reads: the byte limits of the frame a mask of a selected
        # time keeps. The calibration reads them with its positions, ahead of the drop.
        limited = run(cli, game, start, env, "--stitch-rotate-degrees=4",
                      "--options=stitching.rink_mask_input.max_raw_bytes=0", succeeds=False)
        assert "stitching.rink_mask_input requires positive byte limits" in limited, limited[-4000:]
        assert "making the mask again" not in limited and frames(limited) == 0, limited[-4000:]
        behind_the_reservation()
        turned = played_another(run(cli, game, start, env, "--stitch-rotate-degrees=4"), "4", True)
        assert mask.read_bytes() != picture, "The mask of another rotation is the old one"
        settled, picture = config.read_bytes(), mask.read_bytes()
        replayed = run(cli, game, start, env, "--stitch-rotate-degrees=4")
        assert "HSTREAM_CALIBRATION " not in replayed and frames(replayed) > 0, replayed[-4000:]
        unchanged("A second launch at the other rotation")
        # A launch at another rotation that is stopped while it makes the mask. It has dropped the old mask,
        # and with the same edit written the record of the one it was making, as the NVIDIA launcher does: the
        # game is left without a mask, with the mask marked pending and that record, never with a mask its
        # record does not describe. The next launch makes the mask with the alignment kept.
        halted = stopped_in_mask_pass(cli, game, start, env, "--stitch-rotate-degrees=7")
        assert "rotated by 7 degrees and the game's rink mask was made for" in halted, halted[-4000:]
        left = yaml.safe_load(config.read_text())
        assert "stitched_output_generation" not in left.get("rink", {}) and not mask.exists(), left.get("rink")
        assert left["hstream_ui"]["stitching_calibration"]["rink_mask_status"] == "pending", left["hstream_ui"]
        assert left["stitching"]["generated_field_mask_post_stitch_rotate_degrees"] == 7, left["stitching"]
        assert left["stitching"]["post_stitch_rotate_degrees"] == ROTATION, "A launch's angle was saved"
        resumed = run(cli, game, start, env, "--stitch-rotate-degrees=7")
        assert check_restart(resumed) > 0 and SHARED_GRAPH in resumed, "The launch after a stopped one did not play"
        made = yaml.safe_load(config.read_text())
        assert "\npost-stitch-rotate-degrees:7\n" in made["rink"]["stitched_output_generation"], made["rink"]
        assert made["stitching"]["generated_field_mask_post_stitch_rotate_degrees"] == 7, made["stitching"]
        assert (state / "stitching_generation_id").read_bytes() == alignment, "The launch replaced the maps"
        kept = made["hstream_ui"]["stitching_calibration"]
        assert kept["invalidation_id"] == owner and kept["status"] == kept["rink_mask_status"] == "complete", kept
        # With the scoreboard overlay on, as the shipped settings have it, a launch at another rotation of a
        # game that has corners drops them and makes the mask, and says where it drops them that the Program
        # which follows asks for them again. That Program is the shared graph's by its rotation, and its
        # cropper, which finds no corners, asks at its first picture. Nobody answers here (HM_NO_SCOREBOARD):
        # the selector is not opened, the scoreboard is switched off, which is saved as four zeros, and the
        # run plays. The game is left whole: the new mask, its record, and none of the old output's corners.
        config.write_text(set_saved_scalar(config.read_text(), ["rink", "scoreboard", "perspective_polygon"],
                                           "[[100, 100], [300, 100], [300, 180], [100, 180]]"))
        shown = run(cli, game, start, dict(env, HM_NO_SCOREBOARD="1"), "--stitch-rotate-degrees=5", scoreboard="1")
        assert "rotated by 5 degrees and the game's rink mask was made for 7: making the mask again." in shown, (
            shown[-4000:])
        assert ("is dropped: where it draws or reads the board and has no scoreboard camera, the Program that follows "
                "asks for the corners again") in shown, shown[-4000:]
        assert "HSTREAM_CALIBRATION stage=rink-mask status=complete" in shown, shown[-4000:]
        assert "AMD scoreboard requires a saved polygon" not in shown, shown[-4000:]
        assert check_restart(shown) > 0 and SHARED_GRAPH in shown, "The launch did not play after its mask"
        cornerless = yaml.safe_load(config.read_text())
        assert "\npost-stitch-rotate-degrees:5\n" in cornerless["rink"]["stitched_output_generation"], cornerless["rink"]
        assert cornerless["stitching"]["generated_field_mask_post_stitch_rotate_degrees"] == 5, cornerless["stitching"]
        assert cornerless["rink"]["scoreboard"]["perspective_polygon"] == [[0, 0]] * 4 and mask.exists(), (
            cornerless["rink"])
        kept = cornerless["hstream_ui"]["stitching_calibration"]
        assert kept["invalidation_id"] == owner and kept["status"] == kept["rink_mask_status"] == "complete", kept
        # No rotation at all is another output too, and the default runner's. This launch is one the desktop
        # marks as calibrating, which takes the calibration's way in with its completed alignment.
        flat = played_another(
            run(cli, game, start, dict(env, HSTREAM_CALIBRATION_PENDING="1"),
                "--options=stitching.post_stitch_rotate_degrees=null"), "0", False)
        assert flat["rink"]["stitched_output_generation"] != turned["rink"]["stitched_output_generation"]
        settled, picture = config.read_bytes(), mask.read_bytes()
        # A benchmark measures the default runner's stitch stage, which does not rotate, and refuses a
        # rotation in its settings as it refuses the option. Here the saved output is unrotated and the game's
        # own setting still rotates, so nothing else stops the benchmark: without the refusal it would measure
        # the unrotated stitch as if the setting were not there. Neither kind runs.
        for kind in ("--benchmark-stitching", "--benchmark-detection"):
            bench = run(cli, game, start, env, kind, succeeds=False)
            assert "A benchmark measures the unrotated stitch" in bench and frames(bench) == 0, (kind, bench[-4000:])
            unchanged("A refused benchmark")
        # A game that does not record its completed calibration would be solved again by the mask pass, so
        # the launch is refused before it drops anything, with both angles.
        text, entry = config.read_text(), yaml.compose(config.read_text())
        for name in ("hstream_ui", "stitching_calibration", "invalidation_id"):
            key, entry = next((key, child) for key, child in entry.value if key.value == name)
        first = text.rfind("\n", 0, key.start_mark.index) + 1
        config.write_text(text[:first] + text[text.index("\n", entry.end_mark.index) + 1:])
        unowned = config.read_bytes()
        assert "invalidation_id" not in yaml.safe_load(unowned)["hstream_ui"]["stitching_calibration"]
        refused = run(cli, game, start, env, "--stitch-rotate-degrees=4", succeeds=False)
        assert "stitched output is rotated by 4 degrees" in refused and "saved for one rotated by 0." in refused, (
            refused[-4000:])
        assert "HSTREAM_CALIBRATION " not in refused and frames(refused) == 0, refused[-4000:]
        assert config.read_bytes() == unowned and mask.read_bytes() == picture, "A refused launch changed the game"
        config.write_bytes(settled)
        # Without an option the launch is at the game's own rotation again, which is now the other one. A
        # polygon under the cropper's own key goes with the output as one under the canonical key does, and
        # the launch says so for either.
        assert "pipeline" not in yaml.safe_load(settled), "The game has settings of the pipeline's own"
        config.write_text(config.read_text() + "pipeline:\n  hmplaycropper:\n"
                          "    scoreboard-perspective-polygon: \"100,100,300,100,300,180,100,180\"\n")
        own = run(cli, game, start, env)
        assert ("is dropped: where it draws or reads the board and has no scoreboard camera, the Program that follows "
                "asks for the corners again") in own, own[-4000:]
        played_another(own, str(ROTATION), True)
        assert "scoreboard-perspective-polygon" not in config.read_text(), "The cropper's own polygon stayed"
        output = yaml.safe_load(config.read_text())["rink"]["stitched_output_generation"]
        settled, picture = config.read_bytes(), mask.read_bytes()
        again = run(cli, game, start, env)
        assert "HSTREAM_CALIBRATION " not in again and frames(again) > 0, again[-4000:]
        unchanged("A Play at the game's own rotation")
        # No launch reads the rotation from the stitcher's own maps, and NVIDIA's stitcher takes four keys of
        # its private settings and one typed property as this setting. A rotation named under one of them
        # that is not the one the stitcher is given is refused, before anything is written: by Program, by
        # Stitched playback, and by Stitched playback that makes a mask.
        for mode, key in (((), "private-properties.post-stitch-rotate-degrees"),
                          ((), "private-properties.stitch_rotate_degrees"),
                          ((), "properties.post_stitch_rotate_degrees"),
                          (("--stitching-calibration-only",), "private-properties.stitch-rotate-degrees"),
                          (("--stitching-calibration-only", "--stitching-calibration-with-ice-mask"),
                           "private-properties.post_stitch_rotate_degrees")):
            unread = run(cli, game, start, env, *mode, "--options=pipeline.hmstitcher.%s=4" % key, succeeds=False)
            assert "stitching.post_stitch_rotate_degrees" in unread and "pipeline.hmstitcher." + key in unread, (
                mode, key, unread[-4000:])
            assert frames(unread) == 0 and "HSTREAM_CALIBRATION " not in unread, (mode, key, unread[-4000:])
            unchanged("A rotation under a setting the stitcher does not read")
        # The stitcher's own property reads the angle it applies.
        assert stitcher_rotation(cli, game, start, env) == ROTATION, "The stitcher's property is not the rotation"
        unchanged("A run the Pipeline tab read")

        # Stitched playback shows the same rotated panorama: its frames are checked against that output too.
        stitched = run(cli, game, start, env, "--stitching-calibration-only")
        assert check_restart(stitched) == 0, "Stitched playback ran analytics"
        final = yaml.safe_load(config.read_text())
        assert final["rink"]["stitched_output_generation"] == output and mask.read_bytes() == picture
        assert final["hstream_ui"]["stitching_calibration"]["rink_mask_status"] == "complete", final["hstream_ui"]

        # A launch at no rotation of this game, saved at one, with corners and the overlay on. It is the default
        # runner's while the game has corners. Its calibration drops them with the output they were chosen on,
        # and the question is asked again for the Program that follows: it draws the board, with the overlay on,
        # and has no scoreboard camera and no corners, so the cropper asks at its first picture, which the shared
        # graph's cropper can. Nobody answers here: the run plays on the shared graph and the four zeros are saved.
        dropped = ("is dropped: where it draws or reads the board and has no scoreboard camera, the Program that "
                   "follows asks for the corners again")
        write_scoreboard_corners(config, [[100, 100], [300, 100], [300, 180], [100, 180]])
        asked = run(cli, game, start, dict(env, HM_NO_SCOREBOARD="1"),
                    "--options=stitching.post_stitch_rotate_degrees=null", scoreboard="1")
        assert ("rotated by 0 degrees and the game's rink mask was made for %s: making the mask again." % ROTATION
                in asked) and dropped in asked, asked[-4000:]
        assert "AMD scoreboard requires a saved polygon" not in asked and "/?token=" not in asked, asked[-4000:]
        assert check_restart(asked) > 0 and SHARED_GRAPH in asked, "The launch did not play on the shared graph"
        unrotated = yaml.safe_load(config.read_text())
        assert "\npost-stitch-rotate-degrees:0\n" in unrotated["rink"]["stitched_output_generation"], unrotated["rink"]
        assert unrotated["stitching"]["generated_field_mask_post_stitch_rotate_degrees"] == 0, unrotated["stitching"]
        assert unrotated["rink"]["scoreboard"]["perspective_polygon"] == [[0, 0]] * 4 and mask.exists(), (
            unrotated["rink"])
        assert (state / "stitching_generation_id").read_bytes() == alignment, "The launch replaced the maps"
        kept = unrotated["hstream_ui"]["stitching_calibration"]
        assert kept["invalidation_id"] == owner and kept["status"] == kept["rink_mask_status"] == "complete", kept

        # Calibrated again at another rotation, the game is that output's: its maps and its mask are made
        # again, the record follows, and that rotation plays without calibrating.
        forced = run(cli, game, start, env, "--force-reconfigure", "--stitch-rotate-degrees=4")
        assert check_restart(forced) > 0 and SHARED_GRAPH in forced, "The game did not calibrate again"
        turned = yaml.safe_load(config.read_text())
        assert "\npost-stitch-rotate-degrees:4\n" in turned["rink"]["stitched_output_generation"], turned["rink"]
        assert turned["stitching"]["generated_field_mask_post_stitch_rotate_degrees"] == 4, turned["stitching"]
        assert turned["hstream_ui"]["stitching_calibration"]["rink_mask_status"] == "complete", turned["hstream_ui"]
        assert mask.read_bytes() != picture, "The mask of another rotation is the old one"
        forced_alignment = (state / "stitching_generation_id").read_bytes()
        replayed = run(cli, game, start, env, "--stitch-rotate-degrees=4")
        assert "HSTREAM_CALIBRATION " not in replayed and frames(replayed) > 0, replayed[-4000:]
        # The one refusal of a launch's own that comes behind the drop: the same unrotated launch with a
        # Laplacian blend of other than eleven levels. It is the default runner's while the game has corners,
        # and the shared graph, which takes eleven levels alone, is asked for only once they are gone. The mask
        # is made, the launch is refused for the blend and plays nothing, and the game is left whole: the new
        # output, its mask and record, the alignment, and no corners.
        write_scoreboard_corners(config, [[100, 100], [300, 100], [300, 180], [100, 180]])
        behind = run(cli, game, start, dict(env, HM_NO_SCOREBOARD="1"),
                     "--options=stitching.post_stitch_rotate_degrees=null", "--options=stitching.max_blend_levels=5",
                     scoreboard="1", succeeds=False)
        assert "rotated by 0 degrees and the game's rink mask was made for 4: making the mask again." in behind and (
            dropped in behind), behind[-4000:]
        assert "HSTREAM_CALIBRATION stage=rink-mask status=complete" in behind, behind[-4000:]
        assert "Streaming Program supports eleven Laplacian blend levels" in behind and frames(behind) == 0, (
            behind[-4000:])
        left = yaml.safe_load(config.read_text())
        assert "\npost-stitch-rotate-degrees:0\n" in left["rink"]["stitched_output_generation"], left["rink"]
        assert left["stitching"]["generated_field_mask_post_stitch_rotate_degrees"] == 0, left["stitching"]
        assert left["rink"]["scoreboard"]["perspective_polygon"] is None and mask.exists(), left["rink"]
        assert (state / "stitching_generation_id").read_bytes() == forced_alignment, "The launch replaced the maps"
        kept, was = left["hstream_ui"]["stitching_calibration"], turned["hstream_ui"]["stitching_calibration"]
        assert kept["invalidation_id"] == was["invalidation_id"], (kept, was)
        assert kept["status"] == kept["rink_mask_status"] == "complete", kept

        # A rotation the desktop saved over the calibrated game: the desktop has dropped the old output's mask
        # itself. The next Play makes the mask for the new output with the alignment it has, and plays. It
        # writes the record of that mask before the pass, as the NVIDIA launcher does: a Play stopped as the
        # pass begins leaves the record and no mask, and none stopped later a mask without its record. With an
        # automatic mask the pass that begins is the calibration's first; with a mask of a selected time it is
        # the mask's own.
        alignment = (state / "stitching_generation_id").read_bytes()
        owner = turned["hstream_ui"]["stitching_calibration"]["invalidation_id"]
        save_rotation(state, 1.25)
        stopped_in_mask_pass(cli, game, start, env, "--options=stitching.rink_mask_frame_time=auto")
        first = yaml.safe_load(config.read_text())
        assert first["stitching"]["generated_field_mask_post_stitch_rotate_degrees"] == 1.25, first["stitching"]
        assert "stitched_output_generation" not in first.get("rink", {}) and not mask.exists(), first.get("rink")
        save_rotation(state, 1.5)
        stopped_in_mask_pass(cli, game, start, env)
        early = yaml.safe_load(config.read_text())
        assert early["stitching"]["generated_field_mask_post_stitch_rotate_degrees"] == 1.5, early["stitching"]
        assert "stitched_output_generation" not in early.get("rink", {}) and not mask.exists(), early.get("rink")
        resaved = run(cli, game, start, env)
        assert check_restart(resaved) > 0 and SHARED_GRAPH in resaved, "The saved rotation did not play"
        kept = yaml.safe_load(config.read_text())
        assert (state / "stitching_generation_id").read_bytes() == alignment, "A saved rotation replaced the maps"
        assert kept["hstream_ui"]["stitching_calibration"]["invalidation_id"] == owner, kept["hstream_ui"]
        assert kept["hstream_ui"]["stitching_calibration"]["rink_mask_status"] == "complete", kept["hstream_ui"]
        assert "\npost-stitch-rotate-degrees:1.5\n" in kept["rink"]["stitched_output_generation"], kept["rink"]
        assert kept["stitching"]["generated_field_mask_post_stitch_rotate_degrees"] == 1.5, kept["stitching"]
        settled, picture = config.read_bytes(), mask.read_bytes()
        once_more = run(cli, game, start, env)
        assert "HSTREAM_CALIBRATION " not in once_more and frames(once_more) > 0, once_more[-4000:]
        unchanged("A Play of the saved rotation")

        # An angle that six significant digits do not hold. NVIDIA's stitcher is given the angle through a
        # stream's six digits, and no NVIDIA frame names the output of another angle (with a mask of a
        # selected time its launch at one ends without a frame; with a first-frame mask it plays the
        # six-digit output), so no rink mask is made for one. A launch option that would make it over the
        # saved mask is refused before anything is dropped, with the angle NVIDIA would be given.
        beyond = run(cli, game, start, env, "--stitch-rotate-degrees=12.345678", succeeds=False)
        assert "A rink mask is not made for a stitched output rotated by 12.345678 degrees" in beyond, beyond[-4000:]
        assert "Set the rotation to 12.3457 degrees" in beyond and frames(beyond) == 0, beyond[-4000:]
        assert "HSTREAM_CALIBRATION " not in beyond, "A refused launch calibrated"
        unchanged("A launch at an angle NVIDIA cannot name")
        # --force-reconfigure makes the mask again whatever the saved output is, so it is refused for such an
        # angle also where the saved mask is of that angle already, which a build before this refusal could
        # leave: before it reserves a calibration and cleans the game. The saved output's name is edited by
        # hand to be of that angle.
        fine = 2.4999999
        named = config.read_text()
        assert named.count("post-stitch-rotate-degrees:1.5\\n") == 1, "The saved output's name is not as expected"
        config.write_text(named.replace("post-stitch-rotate-degrees:1.5\\n", "post-stitch-rotate-degrees:%s\\n" % fine))
        renamed = config.read_bytes()
        assert yaml.safe_load(renamed)["rink"]["stitched_output_generation"] == yaml.safe_load(
            named)["rink"]["stitched_output_generation"].replace(":1.5\n", ":%s\n" % fine)
        # The option itself prints six decimals, so the angle is given as the setting.
        over = run(cli, game, start, env, "--force-reconfigure",
                   "--options=stitching.post_stitch_rotate_degrees=%s" % fine, succeeds=False)
        assert "A rink mask is not made for a stitched output rotated by %s degrees" % fine in over, over[-4000:]
        assert " status=started" not in over and frames(over) == 0, over[-4000:]
        assert config.read_bytes() == renamed and mask.read_bytes() == picture, "A refused launch changed the game"
        config.write_bytes(settled)
        # Saved by the desktop, such an angle is refused where Play would make the mask: before the
        # calibration reserves anything.
        save_rotation(state, fine)
        pending = config.read_bytes()
        refused = run(cli, game, start, env, succeeds=False)
        assert "A rink mask is not made for a stitched output rotated by %s degrees" % fine in refused, refused[-4000:]
        assert "Set the rotation to 2.5 degrees" in refused and frames(refused) == 0, refused[-4000:]
        assert "HSTREAM_CALIBRATION stage=rink-mask" not in refused, "A refused launch started a mask pass"
        assert config.read_bytes() == pending and not mask.exists(), "A refused launch changed the game"
        # Stitched playback that makes the ice mask is refused the same way.
        masked = run(cli, game, start, env, "--stitching-calibration-only", "--stitching-calibration-with-ice-mask",
                     succeeds=False)
        assert "Set the rotation to 2.5 degrees" in masked and frames(masked) == 0, masked[-4000:]
        assert "HSTREAM_CALIBRATION stage=rink-mask" not in masked, "A refused launch started a mask pass"
        assert config.read_bytes() == pending and not mask.exists(), "A refused launch changed the game"
        # Stitched playback without an ice mask makes none, and plays the panorama turned by that angle. Every
        # frame is checked against the output the launch names, so it plays only if the stitcher turns by the
        # configured number: a stitcher given the angle through a stream's six digits, or through its own
        # property after the private settings, turns by 2.5 and names another output.
        exact = run(cli, game, start, env, "--stitching-calibration-only")
        assert check_restart(exact) == 0 and SHARED_GRAPH in exact, "Stitched playback at the finer rotation"
        finer = yaml.safe_load(config.read_text())
        assert "stitched_output_generation" not in finer.get("rink", {}) and not mask.exists(), (
            "Stitched playback made a mask")
        print(json.dumps(dict(rotation=ROTATION, frames=frames(again), output=output.splitlines()[-2:],
                              again=turned["rink"]["stitched_output_generation"].splitlines()[-2:],
                              saved=kept["rink"]["stitched_output_generation"].splitlines()[-2:],
                              finer="Stitched playback at %s; no mask is made for it" % fine)), flush=True)

if __name__ == "__main__":
    main()
