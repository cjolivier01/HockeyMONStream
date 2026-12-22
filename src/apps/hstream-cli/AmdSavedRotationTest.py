"""A game whose settings rotate the stitched output calibrates on AMD, plays, and keeps playing.

Runs ordinary AMD Play on a private recording that holds only the two cameras and a saved rotation. Requires
HM_GAME_DIR, HSTREAM_AMD_TEST_GAME_ID and HSTREAM_AMD_TEST_START_SECONDS, like the one-pass calibration test,
whose launch this uses.
"""
from pathlib import Path
import base64
import json
import os
import re
import sys
import tempfile

import yaml

from AmdOnePassCalibrationTest import check_restart, run, set_saved_scalar
from AmdProgramLifecycleTest import clean_environment, dialogue

ROTATION = 2.5
# The streaming runner says this once, where it configures the shared stitcher. The default runner has no
# such line: its own stitch stage does not rotate.
SHARED_GRAPH = "HSTREAM_HIGH_BIT_DEPTH mode=forced-on"


def frames(log):
    return len(re.findall(r"^HSTREAM_AMD_FRAME ", log, re.M))


def changed_settings(before, after, prefix=""):
    """The paths of the saved settings whose values differ between two readings of them."""
    if isinstance(before, dict) and isinstance(after, dict):
        return set().union(*(changed_settings(before.get(key), after.get(key), prefix + str(key) + ".")
                             for key in set(before) | set(after)))
    return set() if before == after else {prefix.rstrip(".")}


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
        # Another rotation, or none, is not the output the mask was saved for: refused before a frame, with
        # both angles, and with the saved game as it was.
        for other, angle in (("--stitch-rotate-degrees=4", "4"), ("--stitch-rotate-degrees=0", "0"),
                             ("--options=stitching.post_stitch_rotate_degrees=null", "0"),
                             ("--options=stitching.post_stitch_rotate_degrees=-%s" % ROTATION, "-%s" % ROTATION)):
            refused = run(cli, game, start, env, other, succeeds=False)
            assert "stitched output is rotated by %s degrees" % angle in refused, (other, refused[-4000:])
            assert "saved for one rotated by %s." % ROTATION in refused and frames(refused) == 0, (
                other, refused[-4000:])
            assert "HSTREAM_CALIBRATION " not in refused, (other, "a refused launch calibrated")
            # The launch's angle is not the game's saved setting, so saving it in the desktop is a way out.
            assert "Save Preset" in refused and "--force-reconfigure" in refused, (other, refused[-4000:])
            unchanged("A refused rotation")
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
        # A launch the desktop marks as calibrating takes the calibration's way in, with its completed
        # alignment. It would have to make the mask again for the other rotation, which is the same change:
        # refused before the mask pass, and the mask stays.
        reserved = set()
        for other, angle in (("--stitch-rotate-degrees=4", "4"), ("--stitch-rotate-degrees=0", "0"),
                             ("--options=stitching.post_stitch_rotate_degrees=null", "0"),
                             ("--options=stitching.post_stitch_rotate_degrees=-%s" % ROTATION, "-%s" % ROTATION)):
            before = yaml.safe_load(config.read_text())
            pending = run(cli, game, start, dict(env, HSTREAM_CALIBRATION_PENDING="1"), other, succeeds=False)
            assert "stitched output is rotated by %s degrees" % angle in pending and frames(pending) == 0, (
                other, pending[-4000:])
            assert "stage=rink-mask status=started" not in pending, (other, "A refused rotation started a mask pass")
            kept = yaml.safe_load(config.read_text())
            assert kept["rink"] == before["rink"] and mask.read_bytes() == picture, (other, "the mask or its output")
            calibration = kept["hstream_ui"]["stitching_calibration"]
            assert calibration["status"] == calibration["rink_mask_status"] == "complete", (other, calibration)
            # That launch reserved its calibration before it was refused, which the saved game records. The
            # settings it wrote are named in this test's last line; none is the mask's or its output's.
            reserved |= changed_settings(before, kept)
        assert not any(path == "rink" or path.startswith("rink.") for path in reserved), reserved
        settled = config.read_bytes()

        # The stitcher's own property reads the angle it applies.
        assert stitcher_rotation(cli, game, start, env) == ROTATION, "The stitcher's property is not the rotation"
        unchanged("A run the Pipeline tab read")

        # Stitched playback shows the same rotated panorama: its frames are checked against that output too.
        stitched = run(cli, game, start, env, "--stitching-calibration-only")
        assert check_restart(stitched) == 0, "Stitched playback ran analytics"
        final = yaml.safe_load(config.read_text())
        assert final["rink"]["stitched_output_generation"] == output and mask.read_bytes() == picture
        assert final["hstream_ui"]["stitching_calibration"]["rink_mask_status"] == "complete", final["hstream_ui"]

        # The way out the refusal names. Calibrated again at another rotation, the game is that output's: its
        # mask is made again, the record follows, and that rotation plays without calibrating.
        forced = run(cli, game, start, env, "--force-reconfigure", "--stitch-rotate-degrees=4")
        assert check_restart(forced) > 0 and SHARED_GRAPH in forced, "The game did not calibrate again"
        turned = yaml.safe_load(config.read_text())
        assert "\npost-stitch-rotate-degrees:4\n" in turned["rink"]["stitched_output_generation"], turned["rink"]
        assert turned["stitching"]["generated_field_mask_post_stitch_rotate_degrees"] == 4, turned["stitching"]
        assert turned["hstream_ui"]["stitching_calibration"]["rink_mask_status"] == "complete", turned["hstream_ui"]
        assert mask.read_bytes() != picture, "The mask of another rotation is the old one"
        replayed = run(cli, game, start, env, "--stitch-rotate-degrees=4")
        assert "HSTREAM_CALIBRATION " not in replayed and frames(replayed) > 0, replayed[-4000:]
        # The option was the launch's. The game's own settings still name the first rotation, which is now
        # the one that is not the mask's.
        settings = run(cli, game, start, env, succeeds=False)
        assert "stitched output is rotated by %s degrees" % ROTATION in settings, settings[-4000:]
        assert "saved for one rotated by 4." in settings and frames(settings) == 0, settings[-4000:]
        # Saving that rotation in the desktop would change nothing, so the refusal does not offer it.
        assert "Save Preset" not in settings and "Clean Stitching" in settings, settings[-4000:]

        # A rotation the desktop saved over the calibrated game: the desktop has dropped the old output's mask
        # itself. The next Play makes the mask for the new output with the alignment it has, and plays.
        alignment = (state / "stitching_generation_id").read_bytes()
        owner = turned["hstream_ui"]["stitching_calibration"]["invalidation_id"]
        save_rotation(state, 1.5)
        resaved = run(cli, game, start, env)
        assert check_restart(resaved) > 0 and SHARED_GRAPH in resaved, "The saved rotation did not play"
        kept = yaml.safe_load(config.read_text())
        assert (state / "stitching_generation_id").read_bytes() == alignment, "A saved rotation replaced the maps"
        assert kept["hstream_ui"]["stitching_calibration"]["invalidation_id"] == owner, kept["hstream_ui"]
        assert kept["hstream_ui"]["stitching_calibration"]["rink_mask_status"] == "complete", kept["hstream_ui"]
        assert "\npost-stitch-rotate-degrees:1.5\n" in kept["rink"]["stitched_output_generation"], kept["rink"]
        assert kept["stitching"]["generated_field_mask_post_stitch_rotate_degrees"] == 1.5, kept["stitching"]
        settled = config.read_bytes()
        once_more = run(cli, game, start, env)
        assert "HSTREAM_CALIBRATION " not in once_more and frames(once_more) > 0, once_more[-4000:]
        assert config.read_bytes() == settled, "A Play of the saved rotation changed the saved game"

        # An angle that six significant digits do not hold, saved the same way. Every frame is checked against
        # the output this launch names, so Program plays only if the stitcher turns by the configured number:
        # a stitcher given the angle through a stream's six digits, or through its own property after the
        # private settings, turns by 2.5 and names another output. NVIDIA's stitcher is given 2.5 for this
        # angle, so the mask is of an output NVIDIA cannot name and its launcher must not keep it: the game
        # is left without a record, and a rotated NVIDIA launch then makes its own mask.
        fine = 2.4999999
        save_rotation(state, fine)
        exact = run(cli, game, start, env)
        assert check_restart(exact) > 0 and SHARED_GRAPH in exact, "The finer rotation did not play"
        finer = yaml.safe_load(config.read_text())
        named = [line for line in finer["rink"]["stitched_output_generation"].splitlines()
                 if line.startswith("post-stitch-rotate-degrees:")]
        assert len(named) == 1 and float(named[0].split(":", 1)[1]) == fine, named
        assert (state / "stitching_generation_id").read_bytes() == alignment, "The finer rotation replaced the maps"
        assert "generated_field_mask_post_stitch_rotate_degrees" not in finer["stitching"], finer["stitching"]
        settled = config.read_bytes()
        replayed = run(cli, game, start, env)
        assert "HSTREAM_CALIBRATION " not in replayed and frames(replayed) > 0, replayed[-4000:]
        assert config.read_bytes() == settled, "A Play of the finer rotation changed the saved game"
        print(json.dumps(dict(rotation=ROTATION, frames=frames(again), output=output.splitlines()[-2:],
                              again=turned["rink"]["stitched_output_generation"].splitlines()[-2:],
                              saved=kept["rink"]["stitched_output_generation"].splitlines()[-2:],
                              finer=named, reserved=sorted(reserved))), flush=True)


if __name__ == "__main__":
    main()
