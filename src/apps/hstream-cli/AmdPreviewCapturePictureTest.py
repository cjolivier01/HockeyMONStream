#!/usr/bin/env python3
"""The capture test's comparison, held to made-up pictures: no program, no device and no decoder.

AmdPreviewCaptureTest.py compares a captured picture with the frames its records name (compare, judge). This
gives that comparison pictures it makes itself: a scene as a rink's is, grey for the most part with a little
colour in it, in which green follows red as it does on ice, and a part that moves from frame to frame, as the
named frames and their neighbours, and a capture of the named frames as another decoder would have made it.
The comparison has to take that capture for the named frames', and to refuse, each for its own reason, a
capture whose levels are scaled and shifted, one that is shifted alone, one with one channel scaled, one with
two channels exchanged, whichever two, one whose green is another channel's, and a neighbour's frame.

In a scene that is grey for the most part an exchange of two channels changes no channel's fit and no frame's
error: the colour alone tells it, and the rows hold that it does. Where green follows red, red less blue
hardly moves when green and red change places: the row of that exchange holds that red less blue alone would
take the picture, and that red less green refuses it.

The bounds are held here by this test's own numbers as well: numbers at each bound are taken, and numbers a
step outside one are refused for it.

It needs numpy. A host whose Python has none is told so in a line, and nothing is played there.
"""

import contextlib
import importlib.util
import io
from pathlib import Path
import sys

# The comparison's bounds, as this test holds them: a channel's gain, its offset in levels of 255, and how
# well red less blue, red less green and green less blue must follow the named frames', each difference as
# the two channels it is of.
GAIN, OFFSET, COLOUR = (0.95, 1.05), 8.0, (0.8, 0.6, 0.8)
DIFFERENCES = ((0, 2), (0, 1), (1, 2))


def capture_test():
    spec = importlib.util.spec_from_file_location("capture", Path(__file__).with_name("AmdPreviewCaptureTest.py"))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def scene(numpy, place):
    """One frame, 180 by 320: a grey ground that changes slowly; a faint colouring in which red and blue part
    and green goes four fifths of red's way, with a fainter pattern of its own between red and green; a small
    reddish mark and a small bluish one, green with red in both; and a bright block that stands twelve pixels
    further right in each later frame."""
    rows, columns = numpy.mgrid[0:180, 0:320].astype(numpy.float32)
    ground = 112 + 60 * numpy.sin(columns / 37.0) + 45 * numpy.cos(rows / 23.0)
    warm = 3.5 * numpy.sin(rows / 11.0)
    apart = 3.0 * numpy.cos(columns / 17.0 + rows / 29.0)
    picture = numpy.stack([ground + warm + apart / 2, ground + 0.8 * warm - apart / 2, ground - warm], axis=2)
    picture[30:42, 40:70] += (16, 10, -8)
    picture[130:142, 230:260] += (-8, -4, 16)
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
    noise = numpy.random.default_rng(7).normal(0.0, 1.0, references[0].shape).astype(numpy.float32)
    decoded = numpy.clip(references[0] * (1.012, 1.008, 0.995) + (1.5, -1.0, 2.0) + noise, 0, 255).astype(numpy.float32)
    failures, pictures = [], [0]

    def failed(what, said):
        failures.append(what)
        print("FAILED: %s: %s" % (what, said))

    def judged(picture):
        pictures[0] += 1
        numbers = capture.compare(numpy.ascontiguousarray(picture, dtype=numpy.float32), references, covered)
        with contextlib.redirect_stdout(io.StringIO()) as said:
            wrong = capture.judge(numbers, True)
        return wrong, numbers, said.getvalue().strip()

    def expect(what, picture, wanted, alone=True):
        """The judgment's reasons are `wanted`, or with `alone` false hold `wanted` among others. Returns the
        comparison's numbers."""
        wrong, numbers, said = judged(picture)
        if not (wrong == wanted if alone else set(wanted) <= set(wrong)):
            failed(what, "judged %s, not %s: %s" % (wrong, wanted, said))
        return numbers

    def exchanged(one, other):
        order = [0, 1, 2]
        order[one], order[other] = other, one
        return decoded[..., order]

    if tuple(capture.COLOURS) != DIFFERENCES:
        failed("the comparison's colours are red less blue, red less green and green less blue", capture.COLOURS)
    good = expect("the named frames as another decoder made them are taken for the named frames", decoded, [])
    expect("every level 0.8 times itself plus 40: the fit's gain and offset are no decoder's",
           numpy.clip(decoded * 0.8 + 40, 0, 255), ["gain", "offset"])
    expect("every level 40 higher: the fit's offset is no decoder's", numpy.clip(decoded + 40, 0, 255), ["offset"])
    expect("the blue channel alone at 0.7 times itself: one channel's gain is no decoder's",
           decoded * (1.0, 1.0, 0.7), ["gain"])
    # The exchanges. Each is refused for its colour alone: every channel still fits as a decoder's would, at
    # least two hundredths inside the gain's bound, so no other reason stands in for the colour's.
    for one, other, what in ((0, 2, "red and blue"), (0, 1, "green and red"), (1, 2, "green and blue")):
        numbers = expect(what + " exchanged: the colour alone says that the picture is not the named frames'",
                         exchanged(one, other), ["colour"])
        if not all(GAIN[0] + 0.02 <= gain <= GAIN[1] - 0.02 for gain in numbers["gains"]):
            failed(what + " exchanged: each channel fits two hundredths inside the gain's bound", numbers["gains"])
        if not numbers["colour"][DIFFERENCES.index((one, other))] < 0:
            failed(what + " exchanged: the one less the other is turned round", numbers["colour"])
        if (one, other) == (0, 1) and not numbers["colour"][0] >= COLOUR[0]:
            failed("green and red exchanged: red less blue alone would take the picture, as on ice",
                   numbers["colour"])
    # Green given another channel's values: the two then have no difference to follow the named frames'.
    expect("green given red's values: the colour alone says that the picture is not the named frames'",
           decoded[..., [0, 0, 2]], ["colour"])
    expect("green given blue's values: the colour alone says that the picture is not the named frames'",
           decoded[..., [0, 2, 2]], ["colour"])
    expect("the next frame's picture is not the named frames'",
           numpy.clip(references[1] + noise, 0, 255).astype(numpy.float32), ["frames"], alone=False)

    # The bounds themselves, by this test's own numbers: the good picture's numbers with one of them put at a
    # bound are taken, and a step outside it they are refused for that number.
    def at(what, wanted, **changed):
        with contextlib.redirect_stdout(io.StringIO()):
            wrong = capture.judge(dict(good, **changed), True)
        if wrong != wanted:
            failed(what, "judged %s, not %s" % (wrong, wanted))

    at("gains at both ends of the gain's bound are a decoder's", [], gains=[GAIN[0], 1.0, GAIN[1]])
    at("a gain a thousandth under the bound is no decoder's", ["gain"], gains=[1.0, round(GAIN[0] - 0.001, 3), 1.0])
    at("a gain a thousandth over the bound is no decoder's", ["gain"], gains=[1.0, 1.0, round(GAIN[1] + 0.001, 3)])
    at("offsets at the bound, either way, are a decoder's", [], offsets=[OFFSET, -OFFSET, 0.0])
    at("an offset a tenth of a level over the bound is no decoder's", ["offset"], offsets=[0.0, OFFSET + 0.1, 0.0])
    at("an offset a tenth of a level under the bound's other side is no decoder's", ["offset"],
       offsets=[-OFFSET - 0.1, 0.0, 0.0])
    at("colours at their three bounds are the named frames'", [], colour=list(COLOUR))
    for place, name in enumerate(("red less blue", "red less green", "green less blue")):
        under = list(COLOUR)
        under[place] = round(under[place] - 0.001, 3)
        at(name + " a thousandth under its bound is not the named frames' colour", ["colour"], colour=under)

    # The judgment's record and its failure, from outside: a judgment by one fit of grey took the first two
    # faults and every exchange for the named frames.
    wrong, numbers, said = judged(numpy.clip(decoded * 0.8 + 40, 0, 255))
    if '"good": false' not in said:
        failed("the judgment says in its record that a picture is not good", said)
    try:
        pictures[0] += 1
        with contextlib.redirect_stdout(io.StringIO()):
            capture.judge(capture.compare(numpy.ascontiguousarray(exchanged(0, 1)), references, covered), False)
    except AssertionError as refused:
        if "colour" not in str(refused):
            failed("a picture that is refused says why", refused)
    else:
        failed("a picture that is not the named frames' fails the test",
               "a picture with green and red exchanged did not fail a run that judges")
    print("%d pictures judged, %d failed expectations" % (pictures[0], len(failures)))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
