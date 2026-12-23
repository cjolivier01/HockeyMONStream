"""The lifecycle harness's picture comparisons, on clips made here: no GPU and no game.

`same_picture` is what says that an archive copy shows the Program picture. It makes four checks in order and
reports the first that fails. This holds it to a true copy, which it must accept, and to clips it must refuse,
each for the reason named here.

`tile_differences` is what says where a run drew its scoreboard. This holds it to a patch drawn into a copy,
to the same patch one square over, and to a copy without one.

`tile_levels` and `outlined_boxes` are what say that a run drew its players' boxes. This holds them to boxes
outlined in a copy, to a list that names other boxes than the drawn ones, to a label over a box and a patch
beside one, and to a change of colour alone.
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
    lifecycle = harness()
    # `native_preview_size` is what says how large a preview's picture must be. It needs no clip. These are the
    # sizes the streaming runner gave Program's picture, two panoramas and a camera's picture under the budget
    # the preview cases name, on an RX 9060 XT; a picture the budget has room for keeps its own size, and one
    # wider than a side may be is fitted to the side. `preview_resolution_test` holds the C++ rule, of which the
    # function is a copy, to the same six pairs: change one list and the other.
    for picture, shown in (((3840, 2160), (1192, 670)), ((12348, 3258), (1778, 468)), ((12050, 3258), (1736, 468)),
                           ((7680, 4320), (1192, 670)), ((640, 360), (640, 360)), ((32768, 8), (16384, 4))):
        assert lifecycle.native_preview_size(picture) == shown, (picture, lifecycle.native_preview_size(picture), shown)
    # The clips are made with ffmpeg's own sources and x264. A host that cannot make them says which it lacks.
    missing = capabilities()
    if missing is None:
        print("SKIPPED: this host has no ffmpeg")
        sys.exit(0)
    if missing:
        print("SKIPPED: this host's ffmpeg lacks " + " and ".join(missing))
        sys.exit(0)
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

        # `tile_levels` gives every frame's squares, from the luma and from both chroma planes. `outlined_boxes`
        # reads one frame of it against the boxes that should be outlined there. Two boxes are drawn into a
        # copy from the fourth frame on, each line 4 wide and centred on the box's side.
        boxes = [(100, 60, 220, 300), (400, 100, 520, 200)]

        def outline(box, colour="yellow", when="gte(n,3)"):
            left, top, right, bottom = box
            return "drawbox=x=%d:y=%d:w=%d:h=%d:color=%s:t=4:enable='%s'" % (
                left - 2, top - 2, right - left + 4, bottom - top + 4, colour, when)

        def levels_of(name, video_filter):
            path = directory / ("outlined-%s.mp4" % name)
            encode(["-i", str(original)], path, frames, 20, video_filter)
            columns, rows, levels = lifecycle.tile_levels(path, plain, 8)
            assert (columns, rows) == (80, 45) and len(levels) == frames and len(levels[0]) == 80 * 45
            return levels

        def read(levels, expected):
            return lifecycle.outlined_boxes(levels, 80, 45, 8, expected, 16, 24)

        drawn = levels_of("boxes", ",".join(outline(box) for box in boxes))
        # Before the boxes are there, nothing differs, and no box is found.
        for frame in range(3):
            aggregate, shown, unseen, stray, filled = read(drawn[frame], [])
            assert (shown, unseen, stray) == ([], [], []), (frame, shown, unseen, stray[:4])
            aggregate, shown, unseen, stray, filled = read(drawn[frame], boxes)
            assert shown == [0, 0] and not stray and not filled, (frame, shown, stray[:4])
        # From then on both are outlined along their sides, and nothing differs away from them. Each side is
        # scored on its own and the worst of the four is reported, so three quarters is well above what a box
        # missing a side can reach and below what a drawn one loses to a line over bright pixels. A yellow line
        # over a part of this picture that is as bright differs by less than a square needs, so a few points
        # of an outline can be missed.
        for frame in range(3, frames):
            aggregate, shown, unseen, stray, filled = read(drawn[frame], boxes)
            assert len(shown) == 2 and min(shown) >= 0.75 and not unseen and not stray and not filled, (
                frame, shown, unseen, stray[:4])
            # A box that is not on the list is a difference away from the listed one.
            aggregate, shown, unseen, stray, filled = read(drawn[frame], boxes[:1])
            assert len(shown) == 1 and shown[0] >= 0.75 and stray, (frame, shown, len(stray))
            # Boxes listed four squares from where they are drawn: little of either outline is found, and the
            # drawn outlines lie away from them.
            moved = [(left + 32, top + 32, right + 32, bottom + 32) for left, top, right, bottom in boxes]
            aggregate, shown, unseen, stray, filled = read(drawn[frame], moved)
            assert max(shown) < 0.5 and stray, (frame, shown, len(stray))
            # A box that lies almost wholly outside the picture is not judged.
            aggregate, shown, unseen, stray, filled = read(drawn[frame], boxes + [(-300, -200, 10, 10)])
            assert len(shown) == 2 and min(shown) >= 0.75 and unseen == [(-300, -200, 10, 10)] and not stray and not filled, (
                frame, shown, unseen)
        # A label over a box belongs to it: a patch 24 high within six times that width, above the box's left
        # corner. The same patch to the right of the box does not.
        over = levels_of("label", outline(boxes[0]) + ",drawbox=x=104:y=36:w=96:h=20:color=white:t=fill")
        aggregate, shown, unseen, stray, filled = read(over[frames - 1], boxes[:1])
        assert shown[0] >= 0.75 and not stray and not filled, (shown, stray[:4])
        beside = levels_of("beside", outline(boxes[0]) + ",drawbox=x=260:y=160:w=96:h=20:color=white:t=fill")
        aggregate, shown, unseen, stray, filled = read(beside[frames - 1], boxes[:1])
        assert shown[0] >= 0.75 and stray and all(31 <= column <= 45 and 19 <= row <= 23 for column, row in stray), (
            shown, stray)
        # A box at the picture's right edge has its label moved left to stay inside, as the drawing moves it.
        edge = (560, 100, 630, 200)
        at_edge = levels_of("edge", outline(edge) + ",drawbox=x=500:y=78:w=130:h=20:color=white:t=fill")
        aggregate, shown, unseen, stray, filled = read(at_edge[frames - 1], [edge])
        assert shown[0] >= 0.75 and not stray and not filled, (shown, stray[:4])
        # With `over`, a square's value is the share of its pixels that differ by more than that many levels,
        # where 255 is all of them. A yellow line 4 wide fills half of a square of 8 that it runs through, or a
        # quarter of each of two. Away from the boxes two encodings of one picture have no such pixel.
        columns, rows, counted = lifecycle.tile_levels(directory / "outlined-boxes.mp4", plain, 8, 48)
        assert (columns, rows) == (80, 45) and len(counted) == frames
        assert max(counted[0]) == max(counted[2]) == 0, (max(counted[0]), max(counted[2]))
        aggregate, shown, unseen, stray, filled = lifecycle.outlined_boxes(counted[frames - 1], 80, 45, 8, boxes, 15, 24)
        assert len(shown) == 2 and min(shown) >= 0.75 and not stray and not filled, (shown, stray[:4])
        # A row of squares through the first box's top side, away from its corners: each is a quarter or a
        # half changed.
        top_row = [counted[frames - 1][(60 // 8) * 80 + column] for column in range(110 // 8 + 1, 210 // 8)]
        assert all(48 <= value <= 144 for value in top_row), top_row
        # A change of colour alone is a difference: the chroma planes are read, not the luma alone. Here one
        # chroma plane is raised by 30. Half of the squares differ by 20 or more, and the luma of no square
        # differs by the 16 these readings use.
        tinted_levels = levels_of("chroma", "lutyuv=u=clipval+30")
        _, _, _, luma = lifecycle.tile_differences(directory / "outlined-chroma.mp4", plain, 8)
        middle = sorted(tinted_levels[0])[len(tinted_levels[0]) // 2]
        assert middle >= 20 and max(luma) < 16, (middle, max(luma))
        # The other chroma plane on its own, through the counting mode the drawing case uses: a reading that
        # dropped V would call every square unchanged. The planes are joined pixel by pixel, so a square whose
        # pixels all differ in V alone reads 255, as one whose pixels differ in the luma alone does.
        # A rectangle filled rather than outlined, and a box drawn with two of its four sides: the first is
        # reported as filled and the second scores about a quarter on its worst side, where the whole outline of
        # either reads as drawn. These are what the recorded game's case cannot produce.
        solid = levels_of("solid", "drawbox=x=%d:y=%d:w=%d:h=%d:color=yellow:t=fill:enable='%s'" % (
            boxes[0][0], boxes[0][1], boxes[0][2] - boxes[0][0], boxes[0][3] - boxes[0][1], "gte(n,3)"))
        aggregate, shown, unseen, stray, filled = read(solid[frames - 1], boxes[:1])
        assert aggregate[0] >= 0.9 and filled and filled[0][0] == boxes[0], (aggregate, filled)
        left, top, right, bottom = boxes[0]
        two_sides = levels_of("two-sides", ",".join(
            "drawbox=x=%d:y=%d:w=4:h=%d:color=yellow:t=fill:enable='gte(n,3)'" % (x - 2, top, bottom - top)
            for x in (left, right)))
        aggregate, shown, unseen, stray, filled = read(two_sides[frames - 1], boxes[:1])
        assert aggregate[0] >= 0.4 and shown[0] <= 0.4 and not filled, (aggregate, shown, filled)

        for plane, expression in (("v-plane", "v=clipval+60"), ("luma", "y=clipval+60")):
            path = directory / ("outlined-%s.mp4" % plane)
            encode(["-i", str(original)], path, frames, 20, "lutyuv=" + expression)
            _, _, counted = lifecycle.tile_levels(path, plain, 8, 48)
            assert max(counted[0]) == 255, (plane, max(counted[0]))
    print("lifecycle picture comparison: ok")
