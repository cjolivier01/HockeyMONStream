#!/usr/bin/env python3
"""Read time-stamped hockey scoreboard fields from a recording or still."""

import argparse
import json
from fractions import Fraction
from pathlib import Path

try:
    import cv2
    import numpy as np
    from scoreboard_digits import Layout, read_fields, size_pair
except ImportError as exc:
    raise SystemExit(f"read_scoreboard requires NumPy and OpenCV (python3-numpy and python3-opencv): {exc}") from exc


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


def due_frames(frames, interval_ms, expected_size):
    origin = previous = None
    due = Fraction(0)
    for frame in frames:
        if frame.is_corrupt or (frame.width, frame.height) != expected_size:
            raise ValueError("corrupt video frame or changed input dimensions")
        if frame.pts is None or frame.time_base is None or frame.time_base <= 0:
            raise ValueError("video frame has no presentation timestamp")
        pts = frame.pts * frame.time_base
        if previous is not None and pts < previous:
            raise ValueError("video presentation timestamp went backwards")
        previous = pts
        if origin is None:
            origin = pts
        elapsed_ms = (pts - origin) * 1000
        if elapsed_ms >= due:
            yield int(elapsed_ms * 1_000_000), frame
            due = (elapsed_ms // interval_ms + 1) * interval_ms


def samples(path, interval_ms, inspect):
    if not path.is_file():
        raise ValueError(f"input must be a local media file: {path}")
    if path.suffix.lower() in (".png", ".jpg", ".jpeg"):
        if interval_ms is not None:
            raise ValueError("--sample-ms applies only to video")
        image = cv2.imread(str(path), cv2.IMREAD_COLOR | cv2.IMREAD_IGNORE_ORIENTATION)
        if image is None:
            raise ValueError(f"cannot decode image: {path}")
        yield None, image
        return

    if not inspect and interval_ms is None:
        raise ValueError("video requires a positive --sample-ms")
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
        for time_ns, frame in due_frames(source.decode(stream), interval_ms or 1, size):
            yield time_ns, frame.to_ndarray(format="bgr24")


def inspect_image(path, board, layout):
    if layout:
        marked = board.copy()
        labels = []
        for index, (name, formats) in enumerate(layout.fields.items(), start=1):
            color = ((0, 255, 255), (255, 190, 0), (100, 255, 100))[index % 3]
            for fmt in formats:
                for x, y, w, h in (*fmt.digits, *fmt.dots, *fmt.dark_dots, *fmt.blank_digits):
                    cv2.rectangle(marked, (x, y), (x + w - 1, y + h - 1), color, 1)
            x, y = formats[0].digits[0][:2]
            cv2.putText(marked, str(index), (x, max(10, y)), cv2.FONT_HERSHEY_SIMPLEX, 0.4, color, 1)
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


def run(args):
    if args.sample_ms is not None and args.sample_ms <= 0:
        raise ValueError("--sample-ms must be positive")
    if not args.layout and not args.inspect:
        raise ValueError("readings require --layout")
    layout = Layout.parse(load_json(args.layout)) if args.layout else None
    geometry = load_json(args.geometry) if args.geometry else None
    if args.geometry and geometry is None:
        raise ValueError("empty geometry")
    board = None
    frames = samples(args.input, args.sample_ms, args.inspect)
    try:
        for time_ns, frame in frames:
            if board is None:
                board = Board((frame.shape[1], frame.shape[0]), geometry, layout)
            rectified = board.rectify(frame)
            if args.inspect:
                inspect_image(args.inspect, rectified, layout)
                return
            record = {
                "schema": "hstream-scoreboard-reading-v1",
                "layout": layout.name,
                "time_ns": time_ns,
                "fields": read_fields(rectified, layout),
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
    parser.add_argument("--sample-ms", type=int, help="required sampling interval for a video timeline")
    parser.add_argument("--inspect", type=Path, metavar="NEW.png", help="save the first rectified board and cell guide")
    args = parser.parse_args()
    try:
        run(args)
    except (OSError, ValueError, ImportError, cv2.error) as exc:
        parser.exit(1, f"read_scoreboard: {exc}\n")


if __name__ == "__main__":
    main()
