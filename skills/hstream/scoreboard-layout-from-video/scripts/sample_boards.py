#!/usr/bin/env python3
"""Cut the scoreboard out of a recording at sampled times.

For each time, the first frame at or after it is decoded as scripts/read_scoreboard.py decodes one,
and the board inside the geometry's four corners is rectified as that reader rectifies it. The output
directory gets one PNG for each board under boards/, contact sheets of them, and what every pixel
did over the samples: its brightest, mean and darkest value. The brightest picture is also written
enlarged under a coordinate grid, to find digit cells on.

    sample_boards.py game.mp4 --geometry board.json --out boards-1 --every 60
    sample_boards.py a.mp4 b.mp4 --geometry board.json --out boards-2 --times 12,340.5 --layout draft.json
"""

import argparse
import json
import math
import sys
from pathlib import Path
from types import SimpleNamespace

# The repository's reader is imported from the checkout: leave no bytecode behind in it.
sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[4] / "scripts"))

try:
    import av
    import cv2
    import numpy as np
    from read_scoreboard import Board, load_json
    from scoreboard_digits import Layout, size_pair
except ImportError as exc:
    raise SystemExit(f"sample_boards needs NumPy, OpenCV and PyAV in this python3: {exc}") from exc


def frames_at(path, times):
    """Yield (seconds, BGR frame) for the first frame at or after each of the times, which count from
    the recording's first frame. A time past the end yields (seconds, None)."""
    with av.open(str(path), options={"protocol_whitelist": "file"}) as source:
        if not source.streams.video:
            raise ValueError(f"{path} has no video stream")
        stream = source.streams.video[0]
        stream.thread_type = "AUTO"
        first = next(source.decode(stream), None)
        if first is None or first.pts is None:
            raise ValueError(f"{path} has no frame with a presentation time")
        origin = first.pts
        for seconds in times:
            target = origin + int(round(seconds / stream.time_base))
            source.seek(target, stream=stream)
            found = None
            for frame in source.decode(stream):
                if frame.pts is not None and frame.pts >= target:
                    found = frame
                    break
            if found is None:
                yield seconds, None
            else:
                yield float((found.pts - origin) * stream.time_base), found.to_ndarray(format="bgr24")


def duration(path):
    with av.open(str(path), options={"protocol_whitelist": "file"}) as source:
        stream = source.streams.video[0]
        if stream.duration is not None:
            return float(stream.duration * stream.time_base)
        if source.duration is not None:
            return source.duration / av.time_base
    raise ValueError(f"{path} does not state its duration: give --times or --end")


def labelled(image, text, width):
    scale = width / image.shape[1]
    tile = cv2.resize(image, (width, max(1, round(image.shape[0] * scale))), interpolation=cv2.INTER_AREA)
    bar = np.zeros((18, width, 3), np.uint8)
    cv2.putText(bar, text, (3, 13), cv2.FONT_HERSHEY_SIMPLEX, 0.42, (255, 255, 255), 1, cv2.LINE_AA)
    return np.vstack((bar, tile))


def contact_sheets(boards, out, per_sheet=24, columns=4, width=320):
    names = []
    for start in range(0, len(boards), per_sheet):
        tiles = [labelled(image, label, width) for label, image in boards[start : start + per_sheet]]
        height = max(tile.shape[0] for tile in tiles)
        tiles = [np.pad(tile, ((0, height - tile.shape[0]), (0, 0), (0, 0))) for tile in tiles]
        tiles += [np.zeros_like(tiles[0])] * (-len(tiles) % columns)
        rows = [np.hstack(tiles[i : i + columns]) for i in range(0, len(tiles), columns)]
        name = out / f"sheet-{start // per_sheet + 1:02d}.png"
        cv2.imwrite(str(name), np.vstack(rows))
        names.append(name.name)
    return names


def grid_image(image):
    """The image enlarged, with a line every 10 layout pixels and a labelled one every 50. The
    picture begins `margin` pixels in and is `factor` times the board's size: a place is read from
    the lines and their labels, which are the board's own pixels, never from this picture's."""
    factor = max(2, min(4, 1600 // image.shape[1]))
    big = cv2.resize(image, None, fx=factor, fy=factor, interpolation=cv2.INTER_NEAREST)
    margin = 34
    # Room on the right and below for the last labels.
    canvas = np.zeros((big.shape[0] + margin + 16, big.shape[1] + margin + 30, 3), np.uint8)
    canvas[margin : margin + big.shape[0], margin : margin + big.shape[1]] = big
    for axis, extent in ((0, image.shape[1]), (1, image.shape[0])):
        for value in range(0, extent, 10):
            major = value % 50 == 0
            color = (0, 200, 255) if major else (90, 90, 90)
            at = margin + value * factor
            if axis == 0:
                cv2.line(canvas, (at, margin if not major else 20), (at, margin + big.shape[0] - 1), color, 1)
                if major:
                    cv2.putText(canvas, str(value), (at + 2, 14), cv2.FONT_HERSHEY_SIMPLEX, 0.4, color, 1)
            else:
                cv2.line(canvas, (margin if not major else 0, at), (margin + big.shape[1] - 1, at), color, 1)
                if major:
                    cv2.putText(canvas, str(value), (1, at + 13), cv2.FONT_HERSHEY_SIMPLEX, 0.4, color, 1)
    note = f"lines every 10 board pixels, labelled every 50; this picture is {factor}x"
    cv2.putText(canvas, note, (margin, canvas.shape[0] - 4), cv2.FONT_HERSHEY_SIMPLEX, 0.4, (0, 200, 255), 1)
    return canvas


def write_summary(out, saved, samples, missed=()):
    """The contact sheets, and each pixel's brightest, mean and darkest value over the boards: from
    (label, board) pairs of one size, with what is known of each sample for samples.json and the
    times that gave no board."""
    if not saved:
        raise ValueError("no frame was sampled")
    sizes = {image.shape[:2] for _, image in saved}
    if len(sizes) > 1:
        raise ValueError(f"the boards have {len(sizes)} sizes: the corners changed between samples")
    stack = np.stack([image for _, image in saved])
    cv2.imwrite(str(out / "max.png"), stack.max(axis=0))
    cv2.imwrite(str(out / "min.png"), stack.min(axis=0))
    cv2.imwrite(str(out / "mean.png"), stack.mean(axis=0).round().astype(np.uint8))
    cv2.imwrite(str(out / "grid.png"), grid_image(stack.max(axis=0)))
    sheets = contact_sheets(saved, out)
    height, width = stack.shape[1:3]
    listed = {"size": [width, height], "samples": samples, "missed_seconds": list(missed)}
    (out / "samples.json").write_text(json.dumps(listed, indent=1) + "\n")
    print(
        f"{len(saved)} boards of {width} x {height} in {out}/boards; "
        f"max.png, mean.png, min.png, grid.png, {', '.join(sheets)}"
    )


def run(args):
    if args.out.exists() and any(args.out.iterdir()):
        raise ValueError(f"{args.out} exists and is not empty: name a new directory")
    geometry = load_json(args.geometry)
    reference = None
    if args.layout:
        reference = SimpleNamespace(size=Layout.parse(load_json(args.layout)).size)
    elif args.size:
        reference = SimpleNamespace(size=size_pair([int(n) for n in args.size.lower().split("x")]))
    (args.out / "boards").mkdir(parents=True)

    board = None
    saved, samples = [], []
    # Two recordings of one name (a chapter in each camera's directory) keep their boards apart.
    stems = [video.stem for video in args.video]
    prefixes = [stem if stems.count(stem) == 1 else f"{number}-{stem}" for number, stem in enumerate(stems, start=1)]
    for video, prefix in zip(args.video, prefixes):
        taken = set()
        if args.times:
            times = [float(t) for t in args.times.split(",")]
        else:
            end = args.end if args.end is not None else duration(video)
            times = [
                args.start + i * args.every for i in range(max(0, math.floor((end - args.start) / args.every)) + 1)
            ]
        for seconds, frame in frames_at(video, times):
            if frame is None:
                print(f"{video.name}: no frame at {seconds:.1f} s (past the end)", file=sys.stderr)
                continue
            if board is None:
                board = Board((frame.shape[1], frame.shape[0]), geometry, reference)
            name = f"{prefix}_t{seconds:09.2f}.png"
            if name in taken:
                # Two times before one frame: the frame is one board.
                continue
            taken.add(name)
            rectified = board.rectify(frame)
            cv2.imwrite(str(args.out / "boards" / name), rectified)
            saved.append((f"{prefix} {seconds:.1f}s" if len(args.video) > 1 else f"{seconds:.1f} s", rectified))
            samples.append({"file": f"boards/{name}", "video": str(video), "seconds": round(seconds, 3)})
            print(f"{name}", flush=True)
    write_summary(args.out, saved, samples)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("video", type=Path, nargs="+", help="local recording, in coded pixel orientation")
    parser.add_argument("--geometry", type=Path, required=True, help="JSON with the source size and four board corners")
    parser.add_argument("--out", type=Path, required=True, help="new directory for the boards and summary pictures")
    parser.add_argument("--every", type=float, default=60.0, help="seconds between samples (default 60)")
    parser.add_argument("--start", type=float, default=0.0, help="first sample, seconds from the first frame")
    parser.add_argument("--end", type=float, help="last time to sample (default: the recording's end)")
    parser.add_argument("--times", help="comma-separated seconds to sample instead of --every")
    size = parser.add_mutually_exclusive_group()
    size.add_argument("--layout", type=Path, help="rectify to this layout's reference size")
    size.add_argument("--size", metavar="WxH", help="rectify to this reference size")
    args = parser.parse_args()
    if args.every <= 0:
        parser.error("--every must be positive")
    try:
        run(args)
    except (OSError, ValueError, av.error.FFmpegError, cv2.error) as exc:
        parser.exit(1, f"sample_boards: {exc}\n")


if __name__ == "__main__":
    main()
