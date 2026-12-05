"""The lifecycle harness's picture comparison, on clips made here: no GPU and no game.

`same_picture` is what says that an archive copy shows the Program picture. This holds each of its four checks
to a clip that only that check refuses, and all of them to a true copy.
"""

import importlib.util
from pathlib import Path
import subprocess
import sys
import tempfile


def harness():
    spec = importlib.util.spec_from_file_location(
        "lifecycle", Path(__file__).with_name("AmdProgramLifecycleTest.py"))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def ffmpeg(*arguments):
    subprocess.run(["ffmpeg", "-nostdin", "-v", "error", "-y", *arguments], check=True, timeout=120)


def encode(source, path, frames, quality, video_filter=None, timescale=None):
    ffmpeg(*source, *(["-vf", video_filter] if video_filter else []), "-frames:v", str(frames),
           "-c:v", "libx264", "-crf", str(quality), "-pix_fmt", "yuv420p",
           *(["-video_track_timescale", str(timescale)] if timescale else []), str(path))


def reordered(directory, copy, order, name):
    """The frames of `copy` in another order, each shown when the frame at its place was."""
    listing = directory / (name + ".txt")
    listing.write_text("".join("file '%s'\nduration 0.04\n" % (directory / ("f%02d.png" % n)) for n in order))
    path = directory / (name + ".mp4")
    encode(["-f", "concat", "-safe", "0", "-i", str(listing), "-fps_mode", "passthrough"], path, len(order), 10)
    return path


if __name__ == "__main__":
    formats = subprocess.run(["ffmpeg", "-hide_banner", "-formats"], capture_output=True, text=True).stdout
    encoders = subprocess.run(["ffmpeg", "-hide_banner", "-encoders"], capture_output=True, text=True).stdout
    if " lavfi " not in formats or " libx264 " not in encoders:
        # The clips are made with ffmpeg's own sources and x264. A host without them cannot make them.
        print("SKIPPED: this host's ffmpeg has no lavfi input or no libx264 encoder")
        sys.exit(0)
    lifecycle = harness()
    frames = 12
    with tempfile.TemporaryDirectory(prefix="lifecycle-picture-") as name:
        directory = Path(name)
        original = directory / "original.mp4"
        # A picture that changes a little with every frame: neighbouring frames measure above the floor.
        encode(["-f", "lavfi", "-i", "mandelbrot=s=640x360:r=25"], original, frames, 10)
        neighbours = lifecycle.frame_psnr(original, original, "640x360", frames - 1, ",trim=start_frame=1",
                                          ",trim=end_frame=%d" % (frames - 1))
        assert 30 <= min(neighbours) and max(neighbours) < 45, neighbours

        def refused(path, reason):
            try:
                lifecycle.same_picture(path, original, frames)
            except lifecycle.PictureMismatch as mismatch:
                assert mismatch.reason == reason, (str(path), "refused for", mismatch.reason, "expected", reason)
                return mismatch.detail
            raise SystemExit("%s was accepted as a copy; expected the %s check to refuse it" % (path.name, reason))

        # A smaller copy at another quality is the same picture, also in a container that counts time in
        # other units: its frames are paired with the original's by their place.
        copy = directory / "copy.mp4"
        encode(["-i", str(original)], copy, frames, 20, "scale=320:180:flags=area")
        own = lifecycle.same_picture(copy, original, frames)
        assert len(own) == frames and min(own) >= 30, own
        other_units = directory / "other-units.mp4"
        ffmpeg("-i", str(copy), "-c", "copy", "-video_track_timescale", "15360", str(other_units))
        assert lifecycle.same_picture(other_units, original, frames) == own, "another time base changed the scores"

        # The same copy with every frame from the third on showing the frame before it, and with every frame
        # but the last showing the frame after it. Each frame still measures above the floor against its own
        # original, so only the comparison with the neighbours tells.
        ffmpeg("-i", str(copy), "-fps_mode", "passthrough", str(directory / "f%02d.png"))
        late = reordered(directory, copy, [1, 2] + list(range(2, frames)), "late")
        assert min(lifecycle.frame_psnr(late, original, "320x180", frames)) >= 30
        assert refused(late, "neighbour")[1] == list(range(2, frames))
        early = reordered(directory, copy, list(range(2, frames + 1)) + [frames], "early")
        assert min(lifecycle.frame_psnr(early, original, "320x180", frames)) >= 30
        assert refused(early, "neighbour")[1] == list(range(0, frames - 1))

        # The right pictures in the right order, with four of them shown half a frame late.
        retimed = directory / "retimed.mp4"
        encode(["-i", str(copy), "-fps_mode", "passthrough"], retimed, frames, 10,
               "setpts='if(between(N,4,7),PTS+0.02/TB,PTS)'")
        assert refused(retimed, "presentation time")[1] == [4, 5, 6, 7]

        # Another picture measures under the floor on every frame.
        other = directory / "other.mp4"
        encode(["-f", "lavfi", "-i", "testsrc2=s=320x180:r=25"], other, frames, 10)
        assert max(refused(other, "under the floor")[2]) < 30

        # A copy with a frame missing is not a copy.
        short = directory / "short.mp4"
        encode(["-i", str(copy)], short, frames - 1, 10)
        refused(short, "frame count")
    print("lifecycle picture comparison: ok")
