#!/usr/bin/env python3
"""The capture test's comparison, held to made-up pictures: no program, no device and no decoder.

AmdPreviewCaptureTest.py compares a captured picture with the frames its records name (compare, judge). This
gives that comparison pictures it makes itself: a scene as a rink's is, grey for the most part with a little
colour in it and a part that moves from frame to frame, as the named frames and their neighbours, and a capture
of the named frames as another decoder would have made it. The comparison has to take that capture for the
named frames', and to refuse, each for its own reason, a capture whose levels are scaled and shifted, one that
is shifted alone, one with one channel scaled, one whose red and blue are exchanged, and a neighbour's frame.
In a scene that is grey for the most part an exchange of red and blue changes no channel's fit and no frame's
error: the colour alone tells it, and the row holds that it does.

It needs numpy. A host whose Python has none is told so in a line, and nothing is played there.
"""

import contextlib
import importlib.util
import io
from pathlib import Path
import sys


def capture_test():
    spec = importlib.util.spec_from_file_location("capture", Path(__file__).with_name("AmdPreviewCaptureTest.py"))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def scene(numpy, place):
    """One frame, 180 by 320: a grey ground that changes slowly, a small reddish mark and a small bluish one,
    and a bright block that stands twelve pixels further right in each later frame."""
    rows, columns = numpy.mgrid[0:180, 0:320].astype(numpy.float32)
    ground = 110 + 40 * numpy.sin(columns / 37.0) + 30 * numpy.cos(rows / 23.0)
    picture = numpy.stack([ground + 3 * numpy.sin(rows / 11.0), ground, ground - 3 * numpy.sin(rows / 11.0)], axis=2)
    picture[30:42, 40:70] += (40, -10, -20)
    picture[130:142, 230:260] += (-20, -10, 40)
    left = 130 + 12 * place
    picture[75:105, left:left + 24] = (235, 235, 235)
    return numpy.clip(picture, 0, 255).astype(numpy.float32)


def main():
    try:
        import numpy
    except ImportError:
        print("SKIPPED: this host's Python has no numpy, which the comparison needs")
        return 0
    capture = capture_test()
    references = {place: scene(numpy, place) for place in range(-2, 3)}
    covered = numpy.ones(references[0].shape[:2], bool)
    # As another decoder made the named frames: each channel a little off in its levels, and noise.
    noise = numpy.random.default_rng(7).normal(0.0, 2.0, references[0].shape).astype(numpy.float32)
    decoded = numpy.clip(references[0] * (1.012, 1.008, 0.995) + (1.5, -1.0, 2.0) + noise, 0, 255).astype(numpy.float32)
    failures = []

    def judged(picture):
        with contextlib.redirect_stdout(io.StringIO()) as said:
            wrong = capture.judge(capture.compare(picture, references, covered), True)
        return wrong, said.getvalue().strip()

    def expect(what, picture, wanted, alone=True):
        """The judgment's reasons are `wanted`, or with `alone` false hold `wanted` among others."""
        wrong, said = judged(picture)
        if not (wrong == wanted if alone else set(wanted) <= set(wrong)):
            failures.append(what)
            print("FAILED: %s: judged %s, not %s: %s" % (what, wrong, wanted, said))

    expect("the named frames as another decoder made them are taken for the named frames", decoded, [])
    expect("every level 0.8 times itself plus 40: the fit's gain and offset are no decoder's",
           numpy.clip(decoded * 0.8 + 40, 0, 255), ["gain", "offset"])
    expect("every level 40 higher: the fit's offset is no decoder's", numpy.clip(decoded + 40, 0, 255), ["offset"])
    expect("the blue channel alone at 0.7 times itself: one channel's gain is no decoder's",
           decoded * (1.0, 1.0, 0.7), ["gain"])
    expect("red and blue exchanged: the colour alone says that the picture is not the named frames'",
           decoded[..., ::-1].copy(), ["colour"])
    expect("the next frame's picture is not the named frames'",
           numpy.clip(references[1] + noise, 0, 255).astype(numpy.float32), ["frames"], alone=False)
    # The bounds are held from outside as well: a judgment by one fit of grey took the first two faults and
    # the exchange for the named frames.
    wrong, said = judged(numpy.clip(decoded * 0.8 + 40, 0, 255))
    if '"good": false' not in said:
        failures.append("the judgment says in its record that a picture is not good")
        print("FAILED: the judgment's record of a picture with other levels: %s" % said)
    try:
        with contextlib.redirect_stdout(io.StringIO()):
            capture.judge(capture.compare(decoded[..., ::-1].copy(), references, covered), False)
    except AssertionError as refused:
        if "colour" not in str(refused):
            failures.append("a refused picture's reason")
            print("FAILED: a picture that is refused says why: %s" % refused)
    else:
        failures.append("a picture that is not the named frames' fails the test")
        print("FAILED: a picture with red and blue exchanged did not fail a run that judges")
    print("8 pictures judged, %d failed expectations" % len(failures))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
