#!/usr/bin/env python3
"""Read time-stamped hockey scoreboard fields from a recording or still."""

import argparse
import json
from pathlib import Path

from scoreboard_reading_filter import ReadingFilter

try:
    import cv2
    import numpy as np
    from scoreboard_digits import Layout, clock_offset, field_offsets, read_candidates, size_pair
    from scoreboard_registration import clock_registration
except ImportError as exc:
    raise SystemExit(f"read_scoreboard requires NumPy and OpenCV (python3-numpy and python3-opencv): {exc}") from exc


# As Program's reader: rink.scoreboard.readings.per_second.
MAXIMUM_PER_SECOND = 1000


def load_json(path):
    def unique(pairs):
        result = {}
        for key, value in pairs:
            if key in result:
                raise ValueError(f"duplicate key in {path}: {key}")
            result[key] = value
        return result

    with path.open(encoding="utf-8") as stream:
        return json.load(stream, object_pairs_hook=unique)


def geometry_points(data, size):
    if data is None:
        w, h = size
        return np.float32([(0, 0), (w - 1, 0), (w - 1, h - 1), (0, h - 1)])
    if not isinstance(data, dict) or set(data) != {"size", "corners"} or size_pair(data["size"]) != size:
        raise ValueError(f"geometry must match the input size {size[0]} x {size[1]}")
    points = data["corners"]
    if (
        not isinstance(points, list)
        or len(points) != 4
        or any(not isinstance(p, list) or len(p) != 2 or any(type(v) not in (int, float) for v in p) for p in points)
    ):
        raise ValueError("expected four ordered x,y corners")
    points = np.float32(points)
    if (
        not np.isfinite(points).all()
        or (points < 0).any()
        or (points > np.array(size) - 1).any()
        or not cv2.isContourConvex(points)
        or cv2.contourArea(points) < 4
    ):
        raise ValueError("expected a convex board inside the image in reading order (TL, TR, BR, BL)")
    return points


class Board:
    def __init__(self, size, geometry, layout):
        if min(size) < 2:
            raise ValueError("board input must span at least two pixels on each axis")
        self.source_size = size
        points = geometry_points(geometry, size)
        if layout:
            self.size = layout.size
        else:
            lengths = np.linalg.norm(points - np.roll(points, -1, axis=0), axis=1)
            extent = (lengths[:2] + lengths[2:]) / 2 + 1
            self.size = tuple(max(2, round(float(n))) for n in extent * min(1, 4096 / max(extent)))
        destination = geometry_points(None, self.size)
        # OpenCV's perspective sampler uses signed 16-bit source coordinates.
        # Most panorama boards occupy a small ROI even on a 65535-pixel canvas.
        left, top = np.floor(points.min(axis=0)).astype(int)
        right, bottom = np.ceil(points.max(axis=0)).astype(int) + 1
        self.roi = np.s_[top:bottom, left:right]
        local = points - np.float32([left, top])
        extent = np.array([right - left, bottom - top])
        reduced = np.minimum(extent, 32766)
        self.reduced_size = None
        if (reduced != extent).any():
            self.reduced_size = tuple(map(int, reduced))
            # cv::resize maps pixel centers, including along an unchanged axis.
            local = (local + 0.5) * (reduced / extent) - 0.5
        self.transform = cv2.getPerspectiveTransform(np.float32(local), destination)

    def rectify(self, frame):
        if (frame.shape[1], frame.shape[0]) != self.source_size:
            raise ValueError("source dimensions changed during the recording")
        roi = frame[self.roi]
        if self.reduced_size:
            roi = cv2.resize(roi, self.reduced_size, interpolation=cv2.INTER_AREA)
        return cv2.warpPerspective(
            roi, self.transform, self.size, flags=cv2.INTER_LINEAR, borderMode=cv2.BORDER_REPLICATE
        )


def frames_to_read(frames, per_second, expected_size, wants):
    """Yield (elapsed nanoseconds, whether a reading is due, whether to read, frame) for the frames
    that are read or published. wants(time_ns) alone says which frames are read, so that what is read
    does not depend on the rate; a frame at which a reading is due is published, read or not. One is
    due at the first frame, and then at the first frame at or after each multiple of 1 s / per_second
    from there, in whole nanoseconds rounded down as in Program's reader: at every frame that comes at
    least that step after the one before it, so at every frame of a recording with exact frame times
    when the rate is at least the recording's."""
    origin = previous = None
    interval_ns = 1_000_000_000 // per_second
    due_ns = 0
    for frame in frames:
        if frame.is_corrupt or (frame.width, frame.height) != expected_size:
            raise ValueError("corrupt video frame or changed input dimensions")
        if frame.pts is None or frame.time_base is None or frame.time_base <= 0:
            raise ValueError("video frame has no presentation timestamp")
        pts = frame.pts * frame.time_base
        if previous is not None and pts < previous:
            raise ValueError("video presentation timestamp went backwards")
        repeated = pts == previous
        previous = pts
        if origin is None:
            origin = pts
        time_ns = int((pts - origin) * 1_000_000_000)
        sample = time_ns >= due_ns
        if sample:
            due_ns = (time_ns // interval_ns + 1) * interval_ns
        # The filter counts its reads, so a frame that repeats a timestamp is not read again.
        read = not repeated and wants(time_ns)
        if sample or read:
            yield time_ns, sample, read, frame


def samples(path, per_second, inspect, wants):
    """Yield (time_ns, due, image) for each frame to read or publish. The image is None for a frame
    that is published without being read. A still has no time, and is due and read."""
    if not path.is_file():
        raise ValueError(f"input must be a local media file: {path}")
    if path.suffix.lower() in (".png", ".jpg", ".jpeg"):
        if per_second is not None:
            raise ValueError("--per-second applies only to video")
        image = cv2.imread(str(path), cv2.IMREAD_COLOR | cv2.IMREAD_IGNORE_ORIENTATION)
        if image is None:
            raise ValueError(f"cannot decode image: {path}")
        yield None, True, image
        return

    if not inspect and per_second is None:
        raise ValueError("video requires --per-second")
    try:
        import av
    except ImportError as exc:
        raise ValueError(f"reading video requires PyAV (python3-av): {exc}") from exc

    with av.open(str(path), options={"protocol_whitelist": "file"}) as source:
        if not source.streams.video:
            raise ValueError("input has no video stream")
        stream = source.streams.video[0]
        size = (stream.codec_context.width, stream.codec_context.height)
        stream.codec_context.options = {"err_detect": "explode"}
        for time_ns, due, read, frame in frames_to_read(source.decode(stream), per_second or 1, size, wants):
            yield time_ns, due, frame.to_ndarray(format="bgr24") if read else None


def inspect_image(path, board, layout):
    if layout:
        offset = clock_offset(board, layout)
        offsets = field_offsets(board, layout, offset)
        marked = board.copy()
        labels = []
        for index, (name, formats) in enumerate(layout.fields.items(), start=1):
            # Where the reader samples this field: at the game clock's offset, or at its own colon's.
            dx, dy = offsets.get(name, offset)
            color = ((0, 255, 255), (255, 190, 0), (100, 255, 100))[index % 3]
            for fmt in formats:
                for x, y, w, h in (*fmt.digits, *fmt.dots, *fmt.dark_dots, *fmt.blank_digits):
                    x, y = x + dx, y + dy
                    cv2.rectangle(marked, (x, y), (x + w - 1, y + h - 1), color, 1)
            x, y = formats[0].digits[0][:2]
            cv2.putText(marked, str(index), (x + dx, max(10, y + dy)), cv2.FONT_HERSHEY_SIMPLEX, 0.4, color, 1)
            labels.append((f"{index}  {name}", color))
        legend = np.zeros((20 * len(labels) + 5, max(280, board.shape[1]), 3), dtype=np.uint8)
        for i, (label, color) in enumerate(labels):
            cv2.putText(legend, label, (3, 19 + 20 * i), cv2.FONT_HERSHEY_SIMPLEX, 0.5, color, 1)
        pad = legend.shape[1] - board.shape[1]
        board = np.vstack(
            (np.pad(board, ((0, 0), (0, pad), (0, 0))), np.pad(marked, ((0, 0), (0, pad), (0, 0))), legend)
        )
    ok, encoded = cv2.imencode(".png", board)
    if not ok:
        raise ValueError("cannot encode inspection PNG")
    with path.open("xb") as output:
        output.write(encoded.tobytes())


def display_texts(candidates):
    """What each field shows, as the filter compares it: a number's digits or a clock's display. A
    field that does not read has None, and one that a read leaves between several values has the
    texts of all of them."""
    texts = {}
    for name, values in candidates.items():
        shown = tuple(str(value["display"] if isinstance(value, dict) else value) for value in values)
        texts[name] = None if not shown else shown[0] if len(shown) == 1 else shown
    return texts


def field_values(texts):
    """Published texts as a record's values: an integer, or a clock's display with its milliseconds."""
    values = {}
    for name, text in texts.items():
        if text is None or not name.endswith("_clock"):
            values[name] = None if text is None else int(text)
            continue
        separator = ":" if ":" in text else "."
        first, last = (int(part) for part in text.split(separator))
        milliseconds = (first * 60 + last) * 1000 if separator == ":" else first * 1000 + last * 100
        values[name] = {"display": text, "milliseconds": milliseconds}
    return values


def run(args):
    if args.per_second is not None and not 1 <= args.per_second <= MAXIMUM_PER_SECOND:
        raise ValueError(f"--per-second must be a whole number from 1 to {MAXIMUM_PER_SECOND}")
    if not args.layout and not args.inspect:
        raise ValueError("readings require --layout")
    layout = Layout.parse(load_json(args.layout)) if args.layout else None
    geometry = load_json(args.geometry) if args.geometry else None
    if args.geometry and geometry is None:
        raise ValueError("empty geometry")
    board = None
    # One frame can show a value the board never held. A recording is read as often as the
    # filter asks, and each reading is what the filter gives of those reads.
    reader = ReadingFilter({name: name.endswith("_clock") for name in layout.fields}) if layout else None
    # An inspection without a layout has no filter to ask, and reads its first frame.
    frames = samples(args.input, args.per_second, args.inspect, reader.wants if reader else lambda time_ns: True)
    try:
        for time_ns, due, frame in frames:
            if frame is not None:
                if board is None:
                    board = Board((frame.shape[1], frame.shape[0]), geometry, layout)
                rectified = board.rectify(frame)
                if args.inspect:
                    inspect_image(args.inspect, rectified, layout)
                    return
                # Where the game clock's cells are read, and whether its lamps were found there.
                offset, registered = clock_registration(rectified, layout)
                candidates = read_candidates(rectified, layout, offset=offset)
                # A still is published as it reads: a field left between several values has none.
                fields = {name: values[0] if len(values) == 1 else None for name, values in candidates.items()}
            if time_ns is not None:
                if frame is not None:
                    reader.push(time_ns, display_texts(candidates), offset, registered)
                if not due:
                    continue
                fields = field_values(reader.publish(time_ns))
            record = {
                "schema": "hstream-scoreboard-reading-v1",
                "layout": layout.name,
                "time_ns": time_ns,
                "fields": fields,
            }
            print(json.dumps(record, separators=(",", ":")), flush=True)
    finally:
        frames.close()
    if board is None:
        raise ValueError("input contains no displayed frames")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("input", type=Path, help="local video or PNG/JPEG, in coded pixel orientation")
    region = parser.add_mutually_exclusive_group(required=True)
    region.add_argument("--geometry", type=Path, help="JSON with source size and four board corners")
    region.add_argument("--whole-board", action="store_true", help="the input already contains only the board")
    parser.add_argument("--layout", type=Path, help="seven-segment field layout JSON")
    parser.add_argument(
        "--per-second", type=int, help=f"readings to publish each second of a video, 1 to {MAXIMUM_PER_SECOND}"
    )
    parser.add_argument("--inspect", type=Path, metavar="NEW.png", help="save the first rectified board and cell guide")
    args = parser.parse_args()
    try:
        run(args)
    except (OSError, ValueError, ImportError, cv2.error) as exc:
        parser.exit(1, f"read_scoreboard: {exc}\n")


if __name__ == "__main__":
    main()
