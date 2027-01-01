"""Opt-in real-camera qualification of `@capture-preview-frame` on the AMD runners.

Requires HSTREAM_AMD_TEST_GAME_ID and HSTREAM_AMD_TEST_START_SECONDS for a saved, unrotated calibrated game with
at least fifty seconds remaining, as the lifecycle suite does, plus ffmpeg/ffprobe, PyYAML, numpy and Pillow.
The game's two cameras must not be flipped. The previews draw offscreen, so the test needs no display.

Each capture is checked twice. Its records: the three the NVIDIA application gives, under the request that
showed the channel, with a receipt that names the two camera frames and, on Program, the crop. And its picture:
the camera frames the receipt names are decoded here on the CPU, with the frames before and after them, put
through the game's saved maps and the receipt's crop, and compared with the captured image, a channel at a
time. The picture must be the named frames', and no neighbour's, with their levels and their colours: each
channel fits theirs with a gain and an offset no further off than two decoders of one frame are, and each two
channels' difference follows theirs (compare, judge). Video readback here is solely an offline output
verifier.

Cases, taken from the command line after the runner, or by default both:
  program      Program, and with --streaming also Stitched and the first camera; a seek with a capture
               straight behind it; a paused capture; the channels the runner refuses. Then a second launch
               without the desktop's channels, whose one preview is always shown: request zero.
               With --one the runner is the one application (hstream-cli-one), which has the shared graph's
               channels and differs where the answer is its own: its launch names the stitcher's word for
               each frame's camera pair, which the launcher asks for itself; the launch's own channel is
               answered under request 2, and each later request is one more than the launcher's; a channel
               it has no preview of is refused without a reason; it takes no command while a seek replaces
               its sources and answers the seek once it has seen the new place's first picture, so its
               capture behind a seek is taken once the replacement is published, waits for the new place's
               first picture and is of a picture early on the new timeline, which is not always the first;
               and a window without the desktop's channels gives `main` a picture with no identity and no
               receipt, as the NVIDIA application's render sink does, and has no channel named `program`.
  calibration  --stitching-calibration-only: Stitched as the main channel, and a seek.
               With --one the stitched playback's window is the one application's stitched monitor, and the
               answers that are its own are Program's above: the frames' pairs named by the launch, the
               launch's own channel under request 2, a channel without a preview refused without a reason,
               and a capture behind a seek early on the new timeline. One more: `main` is the render sink's
               picture here too, under the desktop's channels, with no identity and no receipt: such a
               launch has no channel `program` for `main` to name.
  paced        Not run by default. Program at normal speed (--render-realtime, no sound), launched without the
               desktop's channels and looked at four times a second as it plays. A paced preview's pictures
               wait in its sink for their time, or come late: each picture kept must be the frames its
               receipt names.
The launches of one run of this test share a state directory inside the test's temporary directory, so that
a launch's diagnostics session does not take the place of one of the account's.
HSTREAM_AMD_CAPTURE_KEEP names a directory that keeps every capture, its records and the comparison's numbers;
`--compare DIRECTORY` in the runner's place compares kept captures, with no runner and no GPU: again, or for
the first time where their run left it. With HSTREAM_AMD_CAPTURE_DEFER_COMPARE=1 as well, the run checks the
records and leaves the pictures to that later comparison, which decodes on the CPU and needs no turn at the
GPU.
"""

from fractions import Fraction
import json
import math
import os
from pathlib import Path
import queue
import shutil
import subprocess
import sys
import tempfile
import threading
import time


def clean_environment():
    """The caller's environment without what would make a run a desktop's or a managed job's."""
    env = os.environ.copy()
    for name in ["HSTREAM_UI_PREVIEW_OVERLAYS", "HSTREAM_JOB_MANIFEST", "HSTREAM_UI_PARENT_PID",
                 "HSTREAM_UI_PREVIEW_RINK_MAP", "HSTREAM_UI_PREVIEW_RINK_MAP_RUN", "HSTREAM_UI_PREVIEW_RINK_MAP_SIZE",
                 "HSTREAM_UI_PREVIEW_RINK_MAP_POSITION"]:
        env.pop(name, None)
    return env


class Run:
    """One launch, talked to as the desktop talks to it: commands on its input, records from its output."""

    def __init__(self, args, env):
        self.process = subprocess.Popen(args, env=env, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                        stderr=subprocess.STDOUT, text=True, bufsize=1)
        self.lines = queue.Queue()
        self.log = []
        self.fence = 100

        def read():
            for line in self.process.stdout:
                self.lines.put(line)
            self.lines.put(None)

        self.reader = threading.Thread(target=read, daemon=True)
        self.reader.start()

    def say(self, *commands):
        self.process.stdin.write("".join(command + "\n" for command in commands))
        self.process.stdin.flush()

    def wait(self, text, limit=240):
        """The next line the run prints that holds `text`. The lines before it are kept in the log."""
        deadline = time.monotonic() + limit
        while time.monotonic() < deadline:
            try:
                line = self.lines.get(timeout=0.2)
            except queue.Empty:
                continue
            assert line is not None, ("the run ended before it said", text, "".join(self.log[-40:]))
            self.log.append(line)
            if text in line:
                return line
        raise AssertionError(("the run did not say", text, "".join(self.log[-40:])))

    def capture(self, channel, path, before=()):
        """Sends a capture, behind `before`, and returns its records.

        The run answers each command in its turn. A rate reset sent behind the capture is answered after every
        record of the capture, so the records are the lines up to that answer. `seconds` is the time from the
        command to that answer: on a paused run, which takes a command at once, what one capture costs.
        """
        self.fence += 1
        start = len(self.log)
        began = time.monotonic()
        self.say(*before, "@capture-preview-frame %s %s" % (channel, path), "@reset-progress-rate %d" % self.fence)
        self.wait("HSTREAM_PROGRESS status=reset generation=%d " % self.fence)
        answer = {"channel": channel, "path": str(path), "seconds": round(time.monotonic() - began, 3)}
        named = " channel=%s path=%s" % (channel, path)
        for line in self.log[start:]:
            at = line.find("runtime preview frame ")
            if at >= 0 and named in line:
                record = line[at:].rstrip("\n")
                words = record.split()
                if words[3] == "identity":
                    fields = dict(word.split("=", 1) for word in words[4:])
                    answer["generation"] = int(fields["generation"])
                    answer["pts"] = int(fields["pipeline-pts-ns"])
                elif words[3] in ("unavailable", "failed"):
                    answer["refused"] = words[3]
                    answer["message"] = record.split(" message=", 1)[1] if " message=" in record else ""
                else:
                    fields = dict(word.split("=", 1) for word in words[3:] if "=" in word)
                    answer["width"], answer["height"] = int(fields["width"]), int(fields["height"])
            at = line.find("HSTREAM_PREVIEW_CAPTURE ")
            if at >= 0:
                receipt = json.loads(line[at + len("HSTREAM_PREVIEW_CAPTURE "):])
                if receipt["path"] == str(path):
                    # The console frames this record: it begins its line.
                    assert at == 0, ("the receipt does not begin its line", line)
                    answer["receipt"] = receipt
        assert "width" in answer or "refused" in answer, ("the capture was not answered", channel, self.log[start:])
        return answer

    def finish(self):
        """An ordinary stop, and the run's exit code."""
        self.say("q")
        try:
            while True:
                line = self.lines.get(timeout=120)
                if line is None:
                    break
                self.log.append(line)
            return self.process.wait(timeout=120)
        finally:
            self.close()

    def close(self):
        if self.process.poll() is None:
            self.process.terminate()
            try:
                self.process.wait(timeout=30)
            except subprocess.TimeoutExpired:
                self.process.kill()
                self.process.wait()
        self.reader.join(timeout=2)
        self.process.stdout.close()
        if not self.process.stdin.closed:
            self.process.stdin.close()


class Calibration:
    """The game's saved maps: for each panorama pixel, the camera it shows and the place in that camera's picture."""

    def __init__(self, game):
        import numpy
        from PIL import Image
        Image.MAX_IMAGE_PIXELS = None
        state = game / "_hockeymon"
        self.cameras = []
        for index in (0, 1):
            placement = Image.open(state / ("mapping_%04d.tif" % index))
            tags = placement.tag_v2
            # A camera's place on the uncropped canvas, in resolution units, as nona writes it.
            left = float(tags.get(286, 0)) * float(tags[282])
            top = float(tags.get(287, 0)) * float(tags[283])
            self.cameras.append({
                "x": numpy.asarray(Image.open(state / ("mapping_%04d_x.tif" % index))),
                "y": numpy.asarray(Image.open(state / ("mapping_%04d_y.tif" % index))),
                "left": round(left), "top": round(top)})
        origin = (min(camera["left"] for camera in self.cameras), min(camera["top"] for camera in self.cameras))
        for camera in self.cameras:
            camera["left"] -= origin[0]
            camera["top"] -= origin[1]
        # Which camera each panorama pixel shows under a hard seam: the first where the seam is zero.
        self.seam = numpy.asarray(Image.open(state / "seam_file.png").convert("L"))
        self.height, self.width = self.seam.shape

    def panorama(self, x, y, frames, sizes):
        """The panorama's colours at the places (x, y), from the two cameras' decoded pictures.

        `frames` are the cameras' pictures at any size, and `sizes` the sizes the maps count them in. Returns
        the colours and which of the places the maps cover.
        """
        import numpy
        column = numpy.rint(x).astype(numpy.int64)
        row = numpy.rint(y).astype(numpy.int64)
        inside = (column >= 0) & (column < self.width) & (row >= 0) & (row < self.height)
        column = numpy.clip(column, 0, self.width - 1)
        row = numpy.clip(row, 0, self.height - 1)
        second = self.seam[row, column] != 0
        colours = numpy.zeros(x.shape + frames[0].shape[2:], numpy.float32)
        covered = numpy.zeros(x.shape, bool)
        for index, camera in enumerate(self.cameras):
            cx, cy = column - camera["left"], row - camera["top"]
            height, width = camera["x"].shape
            chosen = inside & (second == bool(index)) & (cx >= 0) & (cx < width) & (cy >= 0) & (cy < height)
            sx = camera["x"][cy[chosen], cx[chosen]].astype(numpy.int64)
            sy = camera["y"][cy[chosen], cx[chosen]].astype(numpy.int64)
            mapped = (sx != 65535) & (sy != 65535)
            picture = frames[index]
            px = numpy.clip(sx * picture.shape[1] // sizes[index][0], 0, picture.shape[1] - 1)
            py = numpy.clip(sy * picture.shape[0] // sizes[index][1], 0, picture.shape[0] - 1)
            values = numpy.zeros(px.shape + picture.shape[2:], numpy.float32)
            values[mapped] = picture[py[mapped], px[mapped]]
            colours[chosen] = values
            covered[chosen] = mapped
        return colours, covered


def chapter_rate(chapter):
    rate = subprocess.check_output(
        ["ffprobe", "-v", "error", "-select_streams", "v:0", "-show_entries", "stream=r_frame_rate", "-of", "csv=p=0",
         str(chapter)], text=True, timeout=60).strip().split(",")[0]
    numerator, denominator = rate.split("/")
    return Fraction(int(numerator), int(denominator))


def decode(chapter, pts, rate, around, width):
    """Frames of a chapter as RGB pictures `width` wide: the one at `pts` nanoseconds and `around` on each side.

    The frames are chosen by their own times in the file, so where the decoder started does not matter.
    Returns the pictures by their place from the named frame, -around to +around.
    """
    import numpy
    period = 1 / rate
    centre = Fraction(pts, 10**9)
    first, last = centre - (around + Fraction(1, 2)) * period, centre + (around + Fraction(1, 2)) * period
    count = 2 * around + 1
    size = subprocess.check_output(
        ["ffprobe", "-v", "error", "-select_streams", "v:0", "-show_entries", "stream=width,height:stream_side_data=rotation",
         "-of", "json", str(chapter)], text=True, timeout=60)
    stream = json.loads(size)["streams"][0]
    turned = any(abs(int(data.get("rotation", 0))) % 180 == 90 for data in stream.get("side_data_list", []))
    shown = (stream["height"], stream["width"]) if turned else (stream["width"], stream["height"])
    height = max(2, round(width * shown[1] / shown[0] / 2) * 2)
    raw = subprocess.run(
        ["ffmpeg", "-nostdin", "-v", "error", "-ss", "%.6f" % max(0.0, float(first) - 1.5), "-copyts", "-i", str(chapter),
         "-vf", "select='between(t\\,%.6f\\,%.6f)',scale=%d:%d:flags=area,format=rgb24" % (
             float(first), float(last), width, height),
         "-fps_mode", "passthrough", "-frames:v", str(count), "-f", "rawvideo", "-"],
        stdout=subprocess.PIPE, check=True, timeout=600).stdout
    assert len(raw) == 3 * count * width * height, (
        str(chapter), pts, "decoded", len(raw) // (3 * width * height), "of", count)
    pictures = numpy.frombuffer(raw, numpy.uint8).reshape(count, height, width, 3)
    return {place - around: pictures[place] for place in range(count)}, shown


def chapter_path(uri):
    assert uri.startswith("file://"), uri
    from urllib.parse import unquote, urlparse
    return Path(unquote(urlparse(uri).path))


def compare(image, references, covered):
    """How well a captured image is each candidate reference: the named frames' and their neighbours'.

    `references` maps a place (0 for the named frames) to an RGB reference of the image's size. The comparison
    is made a channel at a time and nothing is folded into grey. Each channel of the image is fitted to the
    named reference's by a gain and an offset, since the two were made by different decoders, and the fit is
    part of the answer: a picture whose levels are another's fits only with a gain or an offset no decoder
    accounts for (judge). Returns the least of the three channels' correlations with the named reference, the
    three gains and offsets (in levels of 255), how well the picture's colours are the named frames' (COLOURS:
    for each two channels, how the one less the other follows the named frames', which is what an exchange of
    the two turns round), and each candidate's error over the pixels in which the candidates differ, which are
    the ones that move: there the right frame has the least error.
    """
    import numpy
    named = references[0]
    weight = covered.astype(numpy.float32)
    count = float(weight.sum())
    assert count > 1000, ("the maps cover too little of the picture", count)

    def correlated(one, other):
        mean_one, mean_other = float((one * weight).sum() / count), float((other * weight).sum() / count)
        d_one, d_other = (one - mean_one) * weight, (other - mean_other) * weight
        variance = float((d_one * d_one).sum())
        correlation = float((d_one * d_other).sum() / math.sqrt(max(1e-9, variance * float((d_other * d_other).sum()))))
        gain = float((d_one * d_other).sum() / max(1e-9, variance))
        return correlation, gain, mean_other - gain * mean_one

    correlations, gains, offsets = [], [], []
    fitted = numpy.empty(image.shape, numpy.float32)
    for channel in range(3):
        correlation, gain, offset = correlated(image[..., channel], named[..., channel])
        correlations.append(correlation)
        gains.append(gain)
        offsets.append(offset)
        fitted[..., channel] = image[..., channel] * gain + offset
    colour = [correlated(fitted[..., one] - fitted[..., other], named[..., one] - named[..., other])[0]
              for one, other in COLOURS]
    spread = numpy.zeros(image.shape[:2], numpy.float32)
    for place, reference in references.items():
        if place:
            spread = numpy.maximum(spread, numpy.abs(reference - named).max(axis=2))
    moving = covered & (spread > 20)
    errors = {}
    if int(moving.sum()) >= 150:
        for place, reference in references.items():
            errors[place] = float(numpy.abs(fitted - reference)[moving].mean())
    return {"correlation": round(min(correlations), 4), "gains": [round(gain, 3) for gain in gains],
            "offsets": [round(offset, 1) for offset in offsets], "colour": [round(value, 3) for value in colour],
            "moving": int(moving.sum()),
            "errors": {str(place): round(error, 2) for place, error in sorted(errors.items())}}


def output_places(crop, width, height):
    """Where in the panorama each pixel of a Program picture of this size comes from, by the receipt's crop."""
    import numpy
    v, u = numpy.mgrid[0:height, 0:width].astype(numpy.float32)
    out_x = (u + 0.5) * crop["outputWidth"] / width - 0.5
    out_y = (v + 0.5) * crop["outputHeight"] / height - 0.5
    cx = crop["left"] + out_x * crop["width"] / crop["outputWidth"]
    cy = crop["top"] + out_y * crop["height"] / crop["outputHeight"]
    # The cropper turns the panorama about the anchor by the angle; a picture's place is turned back.
    radians = -crop["angleDegrees"] * math.pi / 180
    dx, dy = cx - crop["anchorX"], cy - crop["anchorY"]
    x = crop["anchorX"] + dx * math.cos(radians) - dy * math.sin(radians) + crop["sourceLeft"]
    y = crop["anchorY"] + dx * math.sin(radians) + dy * math.cos(radians) + crop["sourceTop"]
    return x, y


class Verifier:
    """Compares captures with the frames their receipts name, and keeps what it measured."""

    def __init__(self, game_root, game):
        import yaml
        self.game = game_root / game
        saved = yaml.safe_load((self.game / "_hockeymon" / "config.yaml").read_text())
        for name, camera in (saved.get("stitching", {}).get("input_cameras") or {}).items():
            assert not any("flip" in key and value for key, value in (camera or {}).items()), (
                "this test does not turn a flipped camera", name)
        self.calibration = None
        self.measured = []
        self.rates = {}
        # The captures to compare once their run has ended: what each is, its records, and for a camera's
        # picture the frame it should show.
        self.noted = []

    def frames(self, source, around, width):
        chapter = chapter_path(source["uri"])
        if chapter not in self.rates:
            self.rates[chapter] = chapter_rate(chapter)
        return decode(chapter, int(source["ptsNs"]), self.rates[chapter], around, width)

    def picture(self, answer, what, around=2):
        """The captured image against the frames its receipt names. Returns the numbers."""
        import numpy
        from PIL import Image
        image = numpy.asarray(Image.open(answer["path"]).convert("RGB")).astype(numpy.float32)
        assert image.shape == (answer["height"], answer["width"], 3), (what, image.shape, answer)
        receipt = answer["receipt"]
        sources = receipt["physicalSources"]
        assert len(sources) == 2 and receipt["physicalIdentityValid"], (what, receipt)
        if self.calibration is None:
            self.calibration = Calibration(self.game)
        decoded = [self.frames(source, around, 3840) for source in sources]
        # The maps count each camera's picture in the size it is displayed at, which the calibration saw.
        sizes = [shown for pictures, shown in decoded]
        height, width = image.shape[:2]
        if receipt["crop"] is None:
            v, u = numpy.mgrid[0:height, 0:width].astype(numpy.float32)
            x = (u + 0.5) * self.calibration.width / width - 0.5
            y = (v + 0.5) * self.calibration.height / height - 0.5
        else:
            crop = receipt["crop"]
            assert (crop["inputWidth"], crop["inputHeight"]) == (self.calibration.width, self.calibration.height), (
                what, "the crop is not of the saved panorama", crop)
            x, y = output_places(crop, width, height)
        references, covered = {}, None
        for place in range(-around, around + 1):
            colours, covered = self.calibration.panorama(
                x, y, [decoded[0][0][place], decoded[1][0][place]], sizes)
            references[place] = colours
        numbers = compare(image, references, covered)
        numbers.update(what=what, channel=answer["channel"], size=[width, height],
                       covered=round(float(covered.mean()), 3),
                       cameras=[[int(source["width"]), int(source["height"])] for source in sources])
        self.measured.append(numbers)
        return numbers

    def camera_picture(self, answer, source, what, around=2):
        """A source channel's image against one camera frame and its neighbours."""
        import numpy
        from PIL import Image
        image = numpy.asarray(Image.open(answer["path"]).convert("RGB")).astype(numpy.float32)
        height, width = image.shape[:2]
        pictures, shown = self.frames(source, around, max(width, 2) // 2 * 2)
        references = {}
        for place, picture in pictures.items():
            resized = numpy.asarray(Image.fromarray(picture).resize((width, height), Image.BILINEAR))
            references[place] = resized.astype(numpy.float32)
        numbers = compare(image, references, numpy.ones(image.shape[:2], bool))
        numbers.update(what=what, channel=answer["channel"], size=[width, height], covered=1.0)
        self.measured.append(numbers)
        return numbers


# What a channel's fit to the named frames may be: two decoders of one frame differ by little, and a picture
# whose levels are another's needs more. A gain between these two, and an offset of at most so many levels of
# 255. In the 68 kept pictures of the launcher's captures that are their named frames, on both Radeons, a
# channel's gain is 0.996 to 1.009 and its offset -1.3 to +2.1; a picture of the other range (full for
# limited, or the reverse) fits with 1.16 or 0.86 and an offset of 16 and more.
GAIN = (0.95, 1.05)
OFFSET = 8.0
# The colours, each as one channel of the fitted picture less another: red less blue, red less green, green
# less blue. An exchange of two channels turns their own difference round, and one difference does not tell
# every exchange: on ice green follows red, so with green and red exchanged red less blue still follows the
# named frames' (at 0.800 to 0.940 in the kept pictures) while red less green turns round (-0.987 to -0.676).
COLOURS = ((0, 2), (0, 1), (1, 2))
# How well each must follow the named frames'. In the 106 kept pictures that are their named frames (the 68
# above, and 38 that both programs' captures of this test left on both Radeons) red less blue follows at
# 0.918 to 0.994, red less green at 0.830 to 0.987 and green less blue at 0.964 to 0.989. With two channels of such a
# picture exchanged, whichever two, their own difference follows at -0.653 at the most; with green given red's
# values or blue's, the difference that is then none, at 0.354 at the most.
COLOUR = (0.8, 0.6, 0.8)


def judge(numbers, report_only):
    """The picture is the named frames': every channel correlates with them, and where pictures move the named
    frames are half again nearer than any neighbour; its levels are theirs, each channel fitting with a gain
    and an offset inside the bounds above; and its colours are theirs, each two channels' difference following
    the named frames' as its bound asks. Says which of the four it is not, and returns them."""
    errors = {int(place): error for place, error in numbers["errors"].items()}
    wrong = []
    if not (numbers["correlation"] >= 0.97 and errors and
            1.5 * errors[0] <= min(error for place, error in errors.items() if place)):
        wrong.append("frames")
    if not all(GAIN[0] <= gain <= GAIN[1] for gain in numbers["gains"]):
        wrong.append("gain")
    if not all(abs(offset) <= OFFSET for offset in numbers["offsets"]):
        wrong.append("offset")
    if not all(value >= least for value, least in zip(numbers["colour"], COLOUR, strict=True)):
        wrong.append("colour")
    print(json.dumps(dict(numbers, good=not wrong, wrong=wrong)), flush=True)
    assert not wrong or report_only, ("the captured picture is not the frames its records name", wrong, numbers)
    return wrong


def judge_noted(verifier, report_only, root=None):
    """Compares every capture noted and not yet compared. `root` is where kept captures are, for a later look."""
    if root is None and os.environ.get("HSTREAM_AMD_CAPTURE_DEFER_COMPARE") == "1":
        assert os.environ.get("HSTREAM_AMD_CAPTURE_KEEP"), "a deferred comparison needs HSTREAM_AMD_CAPTURE_KEEP"
        return
    for entry in verifier.noted:
        if entry.get("judged"):
            continue
        answer = dict(entry["answer"])
        if root is not None:
            answer["path"] = str(Path(root) / entry["file"])
        if entry.get("camera_frame"):
            judge(verifier.camera_picture(answer, entry["camera_frame"], entry["what"]), report_only)
        else:
            judge(verifier.picture(answer, entry["what"]), report_only)
        entry["judged"] = True


def identity(answer, channel, generation, what):
    assert "refused" not in answer, (what, answer)
    assert answer.get("generation") == generation, (what, "no identity under the request that showed it", answer)
    assert Path(answer["path"]).stat().st_size > 0, (what, "no image")
    return answer


def receipt(answer, what, pair, crop):
    """The receipt's context, and whether it names a camera pair and a crop."""
    found = answer.get("receipt")
    assert found, (what, "no receipt", answer)
    assert (found["version"], found["interface"], found["channel"]) == (1, "qt", answer["channel"]), (what, found)
    assert found["run"].startswith("native-pid:") and found["path"] == answer["path"], (what, found)
    assert found["rendererGeneration"] == str(answer["generation"]) and found["sourcePts"] == str(answer["pts"]), (
        what, "the receipt is not the identity's", found, answer)
    assert (len(found["physicalSources"]) == 2) == pair and found["physicalIdentityValid"] == pair, (what, found)
    assert (found["crop"] is not None) == crop, (what, found)
    return found


def placed(answer, start, position, what):
    """The receipt's camera frames are the run's at this place: `position` nanoseconds after its start, each
    camera within a quarter of a second on its own clock, which its saved trim sets against the game's."""
    expected = int(Fraction(start) * 10**9) + position
    for source in answer["receipt"]["physicalSources"]:
        assert abs(int(source["ptsNs"]) - expected) < 250_000_000, (
            what, "the receipt names a frame of another place", source, expected)


def same_paused(paused, again, what):
    """A paused run shows one picture: two captures of it are the same image, of the same frames."""
    for name in ("pts", "generation", "width", "height"):
        assert paused[name] == again[name], (what, "a paused run changed its picture", paused, again)
    assert paused["receipt"] == dict(again["receipt"], path=paused["path"]), (what, paused, again)
    assert Path(paused["path"]).read_bytes() == Path(again["path"]).read_bytes(), (what, "a paused picture changed")
    return {"size": [paused["width"], paused["height"]], "bytes": Path(paused["path"]).stat().st_size,
            "seconds": [paused["seconds"], again["seconds"]]}


def refused(answer, message, what):
    assert answer.get("refused") == "unavailable" and answer.get("message") == message, (what, answer)
    assert "generation" not in answer and "receipt" not in answer and not Path(answer["path"]).exists(), (what, answer)


ABSENT = "GPU preview has not presented a frame"
NO_CHANNEL = "This run has no preview of that channel"


# The stitcher's word for each frame's camera pair, which a receipt names: the launcher asks its stitcher
# itself, and a launch of the one application names it, as an NVIDIA launch does.
FRAME_PAIRS = "--options=pipeline.hmstitcher.private-properties.emit-frame-pair-meta=1"


def launch(cli, game, start, directory, extra):
    env = clean_environment()
    env["XDG_STATE_HOME"] = str(Path(directory).parent / "state")
    env["HSTREAM_AMD_PREVIEW_OFFSCREEN"] = "1"
    env["HSTREAM_PREVIEW_CAPTURE_METADATA"] = "1"
    args = [cli, "-g", game, "--enable-sources=URI-MULTIPLE", "--enable-sinks=RENDER", "--start-time=" + start,
            "-t=40", "--options=pipeline.primary-gie.config-file=config_infer_yolov8_hockey_fp16.yaml",
            "--options=pipeline.hmaudio.enable=0",
            # Each side of the panorama is one camera's pixels, which is what the comparison rebuilds.
            "--options=stitching.blend_mode=gpu-hard-seam"] + extra
    return Run(args, env)


def program_case(cli, game, start, directory, streaming, verifier, report_only, one=False):
    """Program's preview, and with the shared graph Stitched and the first camera's."""
    # The one application answers its launch's own channel under request 2, and names the frames' pairs.
    more = 1 if one else 0
    named_by_the_launch = [FRAME_PAIRS] if one else []
    # What a channel the run has no preview of is refused with: the application gives no reason.
    no_channel = "" if one else NO_CHANNEL
    run = launch(cli, game, start, directory,
                 ["--ui-preview-windows=program:1001,stitched:1002,source0:1003", "--ui-preview-active=program"] +
                 named_by_the_launch)
    try:
        ready = "HSTREAM_PREVIEW channel=%s status=ready generation=%d "
        # A host that has not compiled the game's detector yet does so first.
        run.wait(ready % ("program", 1 + more), limit=1500)
        # Program, as it plays: the picture, its identity under the request that showed it, and a receipt with
        # the camera pair and the crop.
        def note(answer, what, camera_frame=None):
            verifier.noted.append({"what": what, "answer": answer, "camera_frame": camera_frame,
                                   "file": str(Path(answer["path"]).relative_to(directory.parent))})

        first = identity(run.capture("program", directory / "program.png"), "program", 1 + more, "Program")
        receipt(first, "Program", pair=True, crop=True)
        # Before any seek the preview's time counts from the run's start.
        placed(first, start, first["pts"], "Program")
        note(first, "program")
        # `main` is the same window.
        named = identity(run.capture("main", directory / "main.png"), "main", 1 + more, "main")
        assert named["pts"] >= first["pts"], ("a capture went back in time", first, named)
        # A paused run still shows its picture, and shows the same one twice.
        run.say("@process-pause 2")
        run.wait("HSTREAM_PROCESS_PAUSE status=prepared generation=2")
        # The window comes to its last picture a moment after the pause is acknowledged.
        identity(run.capture("program", directory / "pausing.png"), "program", 1 + more, "pausing")
        time.sleep(1)
        paused = identity(run.capture("program", directory / "paused.png"), "program", 1 + more, "paused")
        again = identity(
            run.capture("program", directory / "paused-again.png"), "program", 1 + more, "paused again")
        cost = same_paused(paused, again, "Program")
        note(paused, "program-paused")
        run.say("@process-resume 2")
        run.wait("HSTREAM_PROCESS_PAUSE status=resumed generation=2")
        # A channel the run has no preview of is refused by its name.
        refused(run.capture("source1", directory / "source1.png"), no_channel, "a channel without a window")
        refused(run.capture("bogus", directory / "bogus.png"), no_channel, "an unknown channel")
        if not streaming:
            refused(run.capture("stitched", directory / "stitched.png"), NO_CHANNEL, "Stitched on the default runner")
        else:
            # Stitched has a preview, which is not the shown one.
            refused(run.capture("stitched", directory / "hidden.png"), ABSENT, "a hidden channel")
            run.say("@set-preview-active stitched %d" % (3 + more))
            run.wait(ready % ("stitched", 3 + more))
            stitched = identity(
                run.capture("stitched", directory / "stitched.png"), "stitched", 3 + more, "Stitched")
            receipt(stitched, "Stitched", pair=True, crop=False)
            note(stitched, "stitched")
            refused(run.capture("program", directory / "program-hidden.png"), ABSENT, "Program switched off")
            # The camera's picture. Its receipt names no pair, as the NVIDIA application's for a source channel:
            # the frame is the one the game clock gives the camera's own clock, which the Stitched receipt showed.
            run.say("@set-preview-active source0 %d" % (4 + more))
            run.wait(ready % ("source0", 4 + more))
            camera = identity(
                run.capture("source0", directory / "source0.png"), "source0", 4 + more, "the camera")
            receipt(camera, "the camera", pair=False, crop=False)
            # Both previews count their time from the run's first pair, and the first camera plays one frame a pair.
            left = stitched["receipt"]["physicalSources"][0]
            note(camera, "source0", dict(left, ptsNs=str(int(left["ptsNs"]) + camera["pts"] - stitched["pts"])))
            run.say("@set-preview-active program %d" % (5 + more))
            run.wait(ready % ("program", 5 + more))
        # A seek, with a capture straight behind it: the picture is the new place's first, at time zero of
        # the preview's new timeline, and its receipt names the frames ten seconds into the run. Then a second
        # seek at once, from a timeline that had hardly begun: its first picture has the time the last
        # timeline's first had, and the receipt names the frames of the new place, twelve seconds in.
        #
        # The one application takes no command while a seek replaces its sources: the capture is taken once
        # the replacement is published, waits for the first picture of the new place, and is made while the
        # run plays on. Its picture is early on the new timeline, a second at most, and its receipt names the
        # frames of that time behind the new place. The seek is answered once the application has seen the
        # new place's first picture, which can be behind the capture, and the next seek is sent behind that
        # answer: until then the application takes none.
        shown = (5 if streaming else 1) + more
        before = identity(run.capture("program", directory / "before-seek.png"), "program", shown, "before the seek")
        moved, behind = [], []
        for request, seconds in ((6, 10), (7, 12)):
            what = "after the seek to %d s" % seconds
            sought = run.capture("program", directory / ("after-seek-%d.png" % seconds),
                                 before=["@seek %d %d" % (seconds * 10**9, request)])
            taken = "HSTREAM_SEEK status=ok generation=%d " % request
            if one and not any(taken in line for line in run.log):
                run.wait(taken)
            assert any(taken in line for line in run.log), (what, "the seek was not taken")
            identity(sought, "program", shown, what)
            receipt(sought, what, pair=True, crop=True)
            if one:
                assert 0 <= sought["pts"] < 10**9, (what, "the capture is not early on the new timeline", sought)
            else:
                assert sought["pts"] == 0, (what, "the capture is not the new timeline's first picture", sought)
            behind.append(sought["pts"])
            placed(sought, start, seconds * 10**9 + sought["pts"], what)
            moved.append([int(sought["receipt"]["physicalSources"][side]["ptsNs"]) -
                          int(before["receipt"]["physicalSources"][side]["ptsNs"]) for side in (0, 1)])
            note(sought, "program-after-seek-%d" % seconds)
        code = run.finish()
        assert code == 0, ("the run did not end well", code, "".join(run.log[-30:]))
        print(json.dumps(dict(case="program", streaming=streaming, one=one, exit=code, seek_moved_ns=moved,
                              capture_behind_seek_ns=behind, paused_capture=cost)), flush=True)
    except BaseException:
        print("".join(run.log), file=sys.stderr)
        raise
    finally:
        run.close()
    # A launch without the desktop's channels: its one preview is always shown, and its
    # pictures are identified under request zero. `main` and `program` name it.
    run = launch(cli, game, start, directory, named_by_the_launch)
    try:
        run.wait("HSTREAM_AMD_FRAME sequence=8 ", limit=1500)
        size = None
        if one:
            # The application reads its render sink's picture here, which has no identity and no receipt: the
            # sink's picture reduced to fit 1600 by 900 (save_preview_frame), whatever a window is, and nothing
            # that names its frames. Its window has no channels, so none is named `program`.
            plain = run.capture("main", directory / "plain-main.png")
            assert "refused" not in plain and "generation" not in plain and "receipt" not in plain, (
                "a plain window's picture", plain)
            assert plain["width"] > 0 and plain["height"] > 0 and Path(plain["path"]).stat().st_size > 0, (
                "a plain window's picture", plain)
            size = [plain["width"], plain["height"]]
            refused(run.capture("program", directory / "plain-program.png"), no_channel, "a plain window by name")
        else:
            plain = identity(run.capture("main", directory / "plain-main.png"), "main", 0, "a plain window")
            receipt(plain, "a plain window", pair=True, crop=True)
            placed(plain, start, plain["pts"], "a plain window")
            verifier.noted.append({"what": "program-plain", "answer": plain, "camera_frame": None,
                                   "file": str(Path(plain["path"]).relative_to(directory.parent))})
            identity(run.capture("program", directory / "plain-program.png"), "program", 0, "a plain window by name")
        refused(run.capture("stitched", directory / "plain-stitched.png"), no_channel, "Stitched in a plain window")
        code = run.finish()
        assert code == 0, ("the plain run did not end well", code, "".join(run.log[-30:]))
        print(json.dumps(dict(case="program-plain", streaming=streaming, one=one, exit=code, size=size)), flush=True)
    except BaseException:
        print("".join(run.log), file=sys.stderr)
        raise
    finally:
        run.close()
    # The runs have ended: the pictures are compared with the frames their receipts name.
    judge_noted(verifier, report_only)


def paced_case(cli, game, start, directory, streaming, verifier, report_only):
    """Program at normal speed, launched without the desktop's channels, captured as it plays.

    A paced preview's pictures wait in its sink for their time. Where they come late, as on a host that plays
    slower than the recording and at any run's start, a sink that drops late pictures goes on showing an old
    one, and the run remembers the frames of its newest pictures only: a capture of a picture older than those
    has its identity and no receipt. So the window is looked at four times a second, and a look is kept when
    it shows a picture not yet kept whose frames the run still names. Each kept picture must be those frames'.
    """
    run = launch(cli, game, start, directory, ["--render-realtime"])
    try:
        run.wait("HSTREAM_AMD_FRAME sequence=8 ", limit=1500)
        last, kept, forgotten, looks = -1, [], 0, 0
        while looks < 60 and len(kept) < 6:
            time.sleep(0.25)
            what = "paced capture %d" % looks
            path = directory / ("paced-%02d.png" % looks)
            answer = identity(run.capture("main", path), "main", 0, what)
            looks += 1
            assert answer["pts"] >= last, (what, "a capture went back in time", answer)
            again = answer["pts"] == last
            last = answer["pts"]
            if again or "receipt" not in answer:
                forgotten += "receipt" not in answer
                path.unlink()
                continue
            receipt(answer, what, pair=True, crop=True)
            placed(answer, start, answer["pts"], what)
            kept.append(answer["pts"])
            verifier.noted.append({"what": "paced-%02d" % (looks - 1), "answer": answer, "camera_frame": None,
                                   "file": str(Path(answer["path"]).relative_to(directory.parent))})
        assert kept, ("no paced capture named its frames", looks, forgotten)
        code = run.finish()
        assert code == 0, ("the paced run did not end well", code, "".join(run.log[-30:]))
        print(json.dumps(dict(case="paced", streaming=streaming, exit=code, looks=looks, kept_pts_ns=kept,
                              without_receipt=forgotten)), flush=True)
    except BaseException:
        print("".join(run.log), file=sys.stderr)
        raise
    finally:
        run.close()
    judge_noted(verifier, report_only)


def calibration_case(cli, game, start, directory, verifier, report_only, one=False):
    """Calibration playback: the panorama is the main channel, as the desktop's Stitching Calibration shows it."""
    # The one application answers its launch's own channel under request 2, names the frames' pairs, and
    # refuses a channel it has no preview of without a reason, as on Program.
    more = 1 if one else 0
    named_by_the_launch = [FRAME_PAIRS] if one else []
    no_channel = "" if one else NO_CHANNEL
    shown = 1 + more
    run = launch(cli, game, start, directory,
                 ["--stitching-calibration-only", "--ui-preview-windows=stitched:1002,source0:1003",
                  "--ui-preview-active=stitched"] + named_by_the_launch)
    try:
        run.wait("HSTREAM_PREVIEW channel=stitched status=ready generation=%d " % shown)
        def note(answer, what):
            verifier.noted.append({"what": what, "answer": answer, "camera_frame": None,
                                   "file": str(Path(answer["path"]).relative_to(directory.parent))})

        first = identity(run.capture("stitched", directory / "calibration.png"), "stitched", shown, "Stitched")
        receipt(first, "Stitched", pair=True, crop=False)
        note(first, "calibration-stitched")
        if one:
            # `main` is the render sink's picture to the application, which has no channel `program` here to
            # name it: the monitor's picture, reduced by the application's own saving of a preview's frame to
            # fit 1600 by 900, with no identity and no receipt. No run has a window, and no size is held.
            plain = run.capture("main", directory / "calibration-main.png")
            assert "refused" not in plain and "generation" not in plain and "receipt" not in plain, (
                "the stitched monitor by the name main", plain)
            assert plain["width"] > 0 and plain["height"] > 0 and Path(plain["path"]).stat().st_size > 0, (
                "the stitched monitor by the name main", plain)
        else:
            identity(run.capture("main", directory / "calibration-main.png"), "main", 1, "main")
        refused(run.capture("program", directory / "calibration-program.png"), no_channel, "Program in calibration")
        refused(run.capture("source0", directory / "calibration-hidden.png"), ABSENT, "a hidden camera")
        # Paused, as the desktop's seek check captures it: the same picture twice.
        run.say("@process-pause 8")
        run.wait("HSTREAM_PROCESS_PAUSE status=prepared generation=8")
        identity(run.capture("stitched", directory / "calibration-pausing.png"), "stitched", shown, "pausing")
        time.sleep(1)
        paused = identity(
            run.capture("stitched", directory / "calibration-paused.png"), "stitched", shown, "paused")
        again = identity(
            run.capture("stitched", directory / "calibration-paused-again.png"), "stitched", shown, "paused")
        cost = same_paused(paused, again, "Stitched")
        note(paused, "calibration-paused")
        run.say("@process-resume 8")
        run.wait("HSTREAM_PROCESS_PAUSE status=resumed generation=8")
        # The seeks, as on Program: the one application takes no command while a seek replaces its sources and
        # answers the seek once it has seen the new place's first picture, so its capture is of a picture early
        # on the new timeline, and the next seek is sent behind the answer.
        behind = []
        for request, seconds in ((2, 10), (3, 12)):
            what = "after the seek to %d s" % seconds
            sought = run.capture("stitched", directory / ("calibration-after-seek-%d.png" % seconds),
                                 before=["@seek %d %d" % (seconds * 10**9, request)])
            taken = "HSTREAM_SEEK status=ok generation=%d " % request
            if one and not any(taken in line for line in run.log):
                run.wait(taken)
            assert any(taken in line for line in run.log), (what, "the seek was not taken")
            identity(sought, "stitched", shown, what)
            receipt(sought, what, pair=True, crop=False)
            if one:
                assert 0 <= sought["pts"] < 10**9, (what, "the capture is not early on the new timeline", sought)
            else:
                assert sought["pts"] == 0, (what, "the capture is not the new timeline's first picture", sought)
            behind.append(sought["pts"])
            placed(sought, start, seconds * 10**9 + sought["pts"], what)
            note(sought, "calibration-after-seek-%d" % seconds)
        code = run.finish()
        assert code == 0, ("the run did not end well", code, "".join(run.log[-30:]))
        print(json.dumps(dict(case="calibration", one=one, exit=code, capture_behind_seek_ns=behind,
                              paused_capture=cost)), flush=True)
        judge_noted(verifier, report_only)
    except BaseException:
        print("".join(run.log), file=sys.stderr)
        raise
    finally:
        run.close()


if __name__ == "__main__":
    game = os.environ["HSTREAM_AMD_TEST_GAME_ID"]
    if len(sys.argv) == 3 and sys.argv[1] == "--compare":
        # A later look at kept captures: the comparison alone, with no runner and no GPU.
        root = Path(os.environ.get("HM_GAME_DIR", str(Path.home() / "Videos")))
        verifier = Verifier(root, game)
        verifier.noted = [dict(entry, judged=False) for entry in json.loads((Path(sys.argv[2]) / "noted.json").read_text())]
        judge_noted(verifier, os.environ.get("HSTREAM_AMD_CAPTURE_REPORT_ONLY") == "1", sys.argv[2])
        sys.exit(0)
    start = os.environ["HSTREAM_AMD_TEST_START_SECONDS"]
    cli = os.path.abspath(sys.argv[1])
    # The one application plays the shared graph, and has its channels.
    one = "--one" in sys.argv[2:]
    streaming = one or "--streaming" in sys.argv[2:]
    cases = [arg for arg in sys.argv[2:] if arg not in ("--streaming", "--one")] or ["program", "calibration"]
    keep = os.environ.get("HSTREAM_AMD_CAPTURE_KEEP")
    # The numbers are printed either way. With this set, a picture that is not its frames' does not fail the
    # run: for a first look at a new game or a new host.
    report_only = os.environ.get("HSTREAM_AMD_CAPTURE_REPORT_ONLY") == "1"
    game_root = Path(os.environ.get("HM_GAME_DIR", str(Path.home() / "Videos")))
    with tempfile.TemporaryDirectory(prefix="amd-preview-capture-") as name:
        verifier = Verifier(game_root, game)
        try:
            for case in cases:
                directory = Path(name) / case
                directory.mkdir()
                if case == "program":
                    program_case(cli, game, start, directory, streaming, verifier, report_only, one)
                elif case == "calibration":
                    calibration_case(cli, game, start, directory, verifier, report_only, one)
                elif case == "paced":
                    paced_case(cli, game, start, directory, streaming, verifier, report_only)
                else:
                    raise SystemExit("unknown case " + case)
            assert not (game_root / game / "_hockeymon" / "game-operation.yaml").exists(), "claim left"
        finally:
            if keep:
                kept = Path(keep)
                kept.mkdir(parents=True, exist_ok=True)
                shutil.copytree(name, kept, dirs_exist_ok=True)
                (kept / "measured.json").write_text(json.dumps(verifier.measured, indent=1))
                (kept / "noted.json").write_text(json.dumps(verifier.noted, indent=1))
