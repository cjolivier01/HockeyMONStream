"""The lifecycle harness's picture comparisons, on clips made here: no GPU and no game.

`same_picture` is what says that an archive copy shows the Program picture. It makes four checks in order and
reports the first that fails. This holds it to a true copy, which it must accept, and to clips it must refuse,
each for the reason named here.

`tile_differences` is what says where a run drew its scoreboard. This holds it to a patch drawn into a copy,
to the same patch one square over, and to a copy without one.
"""

from fractions import Fraction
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


def capabilities():
    """What this host's ffmpeg lacks of what the clips need, or None where there is no ffmpeg at all.

    An ffmpeg that is there and fails to answer is an error: it is not taken for one that lacks something.
    """
    try:
        formats = subprocess.run(
            ["ffmpeg", "-hide_banner", "-formats"], capture_output=True, text=True, check=True, timeout=60).stdout
        encoders = subprocess.run(
            ["ffmpeg", "-hide_banner", "-encoders"], capture_output=True, text=True, check=True, timeout=60).stdout
    except FileNotFoundError:
        return None
    return [name for name, present in (("the lavfi input", " lavfi " in formats),
                                       ("the libx264 encoder", " libx264 " in encoders)) if not present]


if __name__ == "__main__":
    # The clips are made with ffmpeg's own sources and x264. A host that cannot make them says which it lacks.
    missing = capabilities()
    if missing is None:
        print("SKIPPED: this host has no ffmpeg")
        sys.exit(0)
    if missing:
        print("SKIPPED: this host's ffmpeg lacks " + " and ".join(missing))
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
        # original, so the floor passes them and the comparison with the neighbours refuses them.
        ffmpeg("-i", str(copy), "-fps_mode", "passthrough", str(directory / "f%02d.png"))
        late = reordered(directory, copy, [1, 2] + list(range(2, frames)), "late")
        assert min(lifecycle.frame_psnr(late, original, "320x180", frames)) >= 30
        assert refused(late, "neighbour")[1] == list(range(2, frames))
        early = reordered(directory, copy, list(range(2, frames + 1)) + [frames], "early")
        assert min(lifecycle.frame_psnr(early, original, "320x180", frames)) >= 30
        assert refused(early, "neighbour")[1] == list(range(0, frames - 1))

        # The right pictures in the right order, with frames 4 to 7 shown late. These clips count time in
        # ten-thousandths of a second, and each clip's times are read back before it is used. Half a
        # millisecond late is still the same time. Six tenths of one is not, and neither is half a frame.
        def shown_late(name, ticks):
            path = directory / (name + ".mp4")
            ffmpeg("-i", str(copy), "-vf", "settb=1/10000,setpts='PTS+if(between(N,4,7),%d,0)'" % ticks,
                   "-fps_mode", "passthrough", "-enc_time_base", "1/10000", "-c:v", "libx264", "-crf", "10",
                   "-pix_fmt", "yuv420p", "-video_track_timescale", "10000", str(path))
            delays = [after - before for after, before in
                      zip(lifecycle.presentation_times(path), lifecycle.presentation_times(copy))]
            assert delays == [Fraction(ticks, 10000) if 4 <= index <= 7 else 0 for index in range(frames)], (
                name, delays)
            return path

        assert len(lifecycle.same_picture(shown_late("on-time", 5), original, frames)) == frames
        assert refused(shown_late("just-late", 6), "presentation time")[1] == [4, 5, 6, 7]
        assert refused(shown_late("half-frame-late", 200), "presentation time")[1] == [4, 5, 6, 7]

        # The right pictures in the right order, with frames 4 and 5 carrying each other's times. Read in the
        # order ffprobe returns the frames, the two times are out of place.
        in_order = directory / "in-order.mp4"
        ffmpeg("-i", str(copy), "-c:v", "libx264", "-bf", "0", "-crf", "10", "-pix_fmt", "yuv420p", str(in_order))
        exchanged = directory / "exchanged.mp4"
        ffmpeg("-i", str(in_order), "-c", "copy", "-bsf:v",
               "setts=pts=PTS+DURATION*(eq(N\\,4)-eq(N\\,5)):dts=DTS-DURATION", str(exchanged))
        before, after = lifecycle.presentation_times(in_order), lifecycle.presentation_times(exchanged)
        step = before[5] - before[4]
        assert step > 0 and [moment - was for moment, was in zip(after, before)] == [
            step if index == 4 else -step if index == 5 else 0 for index in range(frames)], (before, after)
        assert refused(exchanged, "presentation time")[1] == [4, 5]

        # Another picture measures under the floor on every frame.
        other = directory / "other.mp4"
        encode(["-f", "lavfi", "-i", "testsrc2=s=320x180:r=25"], other, frames, 10)
        assert max(refused(other, "under the floor")[2]) < 30

        # A copy with a frame missing is not a copy.
        short = directory / "short.mp4"
        encode(["-i", str(copy)], short, frames - 1, 10)
        refused(short, "frame count")

        # Two encodings of one picture differ by a few levels in every square. A patch drawn into one of them
        # shows in the squares it covers, by tens of levels, and in no other. The comparison keeps two values
        # for each square: the least difference over the frames and the greatest.
        def squares(name, patch, quality):
            path = directory / ("patched-%s.mp4" % name)
            encode(["-i", str(original)], path, frames, quality,
                   "drawbox=%s:w=96:h=48:color=white:t=fill" % patch if patch else None)
            columns, rows, least, greatest = lifecycle.tile_differences(path, plain, 48)
            assert (columns, rows) == (640 // 48, 360 // 48) and len(least) == len(greatest) == columns * rows

            def marked(levels):
                return {(index % columns, index // columns) for index, level in enumerate(levels) if level >= 16}

            return marked(least), marked(greatest), max(level for level in greatest if level < 16)

        plain = directory / "plain.mp4"
        encode(["-i", str(original)], plain, frames, 20)
        # The same picture at a coarser quality differs, and in no square by much.
        always, ever, unchanged = squares("nowhere", None, 28)
        assert not always and not ever and unchanged > 0, (always, ever, unchanged)
        always, ever, unchanged = squares("here", "x=96:y=48", 20)
        assert always == ever == {(2, 1), (3, 1)} and unchanged < 8, (always, ever, unchanged)
        always, ever, unchanged = squares("moved", "x=144:y=48", 20)
        assert always == ever == {(3, 1), (4, 1)} and unchanged < 8, (always, ever, unchanged)
        # A patch that is there from the seventh frame on: the greatest difference shows it and the least does
        # not, so a comparison that looked at the first frame alone would miss it.
        always, ever, unchanged = squares("late", "x=96:y=48:enable='gte(n,6)'", 20)
        assert not always and ever == {(2, 1), (3, 1)} and unchanged < 8, (always, ever, unchanged)

        # A colour that fills a region from the seventh frame on. `colour_share` gives the least share over the
        # frames and the greatest: a check that the colour is there on every frame reads the first, and a check
        # that it is there on none reads the second.
        tinted = directory / "tinted.mp4"
        encode(["-i", str(original)], tinted, frames, 10,
               "drawbox=x=96:y=48:w=96:h=48:color=0x2010A0:t=fill:enable='gte(n,6)'")
        least, greatest = lifecycle.colour_share(tinted, (64, 32, 112, 56), (0x20, 0x10, 0xA0), 24)
        assert least <= 0.01 and greatest >= 0.99, (least, greatest)
    print("lifecycle picture comparison: ok")
