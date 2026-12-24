#!/usr/bin/env python3
"""Real native still publication with pinned original media and bounded pixels."""

import json
import os
import subprocess
import sys
import tempfile
from pathlib import Path

binary = Path(sys.argv[1]).resolve()
baseline = Path(sys.argv[2]).resolve()
with tempfile.TemporaryDirectory() as temporary:
    root = Path(temporary)
    source = root / "camera.mp4"
    subprocess.run(
        [
            os.environ.get("HSTREAM_TEST_FFMPEG", "/usr/bin/ffmpeg"),
            "-v",
            "error",
            "-f",
            "lavfi",
            "-i",
            "testsrc2=s=384x216:r=25:d=1",
            "-c:v",
            "libx264",
            "-bf",
            "2",
            str(source),
        ],
        check=True,
    )
    info = source.stat()
    identity = {
        "dev": str(info.st_dev),
        "ino": str(info.st_ino),
        "size": str(info.st_size),
        "mtime_ns": str(info.st_mtime_ns),
        "ctime_ns": str(info.st_ctime_ns),
    }
    for name in ["valid", "changed", "unadmitted", "past-end"]:
        run = root / name
        (run / "game/_hockeymon").mkdir(parents=True)
        pin = dict(identity)
        if name == "changed":
            pin["mtime_ns"] = str(info.st_mtime_ns - 1)
        request = {
            "schema": 1,
            "run_id": "scoreboard-camera-test",
            "operation": "scoreboard-camera-preview",
            "root": str(run),
            "game_dir": "game",
            "payload": {
                "uri": None,
                "preview_time": "00:00:02.0000"
                if name == "past-end"
                else "00:00:00.4000",
            },
            "authorized_media": [] if name == "unadmitted" else [str(source)],
            "runtime": {"scoreboard_media": [{"path": str(source), "identity": pin}]},
        }
        path = run / "request.json"
        path.write_text(json.dumps(request))
        result = subprocess.run(
            [str(binary), "--request", str(path)],
            check=False,
            capture_output=True,
            text=True,
            timeout=20,
            env={**os.environ, "HM_CONFIG_ROOT": str(baseline.parent)},
        )
        if name == "valid":
            assert result.returncode == 0, result.stderr
            data = json.loads((run / "operation-data.json").read_text())
            assert data["source_width"] == 384 and data["source_height"] == 216
            assert data["time_ns"] == "400000000"
            image = (run / "scoreboard-camera.png").read_bytes()
            assert image.startswith(b"\x89PNG\r\n\x1a\n")
        else:
            assert result.returncode != 0, name
            assert not (run / "scoreboard-camera.png").exists(), name

    for name in ["camera-layout", "stitched-layout", "layout-unauthorized", "layout-stale", "layout-escape",
                 "generated-single", "single-no-receipt", "single-unadmitted", "single-changed-geometry"]:
        run = root / name
        state = run / "game/_hockeymon"
        state.mkdir(parents=True)
        payload = {"flip_horizontal": True, "flip_vertical": False}
        runtime = {}
        media = []
        corners = [[24, 12], [87, 12], [87, 43], [24, 43]]
        if name.startswith("single-") or name == "generated-single":
            # The staged config may retain original desktop path names. Only pinned media may be decoded.
            saved = {"game": {"videos": {"single": str(source) if name == "single-unadmitted" else "/absent/desktop.mp4"}},
                     "rink": {"scoreboard": {"perspective_polygon": corners}}}
            (state / "config.yaml").write_text(json.dumps(saved))
            if name != "single-unadmitted":
                payload["program_uri"] = None
                if name != "single-no-receipt":
                    payload["program_dimensions"] = [400 if name == "single-changed-geometry" else 384, 216]
                runtime["scoreboard_media"] = [{"path": str(source), "identity": identity}]
                media = [str(source)]
        elif name in {"stitched-layout", "layout-escape"}:
            mask = (root / "valid/scoreboard-camera.png").read_bytes()
            (state / "rink_mask_0.png").write_bytes(mask)
            saved = {"game": {"videos": {"single": "game.mp4"}},
                     "rink": {"ice_contours_mask_count": 1, "scoreboard": {"perspective_polygon": corners}}}
            (state / "config.yaml").write_text(json.dumps(saved))
            if name == "stitched-layout":
                (state / "s.png").write_bytes((root / "valid/scoreboard-camera.png").read_bytes())
            else:
                (state / "s.png").symlink_to(root / "valid/scoreboard-camera.png")
        else:
            dimension = 400 if name == "layout-stale" else 384
            payload.update(uri=None, preview_time="00:00:00.4000",
                           polygon=corners, source_dimensions=[dimension, 216])
            media = [] if name == "layout-unauthorized" else [str(source)]
            runtime["scoreboard_media"] = [{"path": str(source), "identity": identity}]
        request = {"schema": 1, "run_id": "board-layout", "operation": "scoreboard-layout-frame",
                   "root": str(run), "game_dir": "game", "payload": payload,
                   "authorized_media": media, "runtime": runtime}
        path = run / "operation-request.json"
        path.write_text(json.dumps(request))
        result = subprocess.run([str(binary), "--request", str(path)], check=False, capture_output=True, text=True,
                                timeout=20, env={**os.environ, "HM_CONFIG_ROOT": str(baseline.parent)})
        image = run / "scoreboard-layout-frame.png"
        if name in {"camera-layout", "stitched-layout", "generated-single", "single-no-receipt"}:
            assert result.returncode == 0, result.stderr
            data = json.loads((run / "operation-data.json").read_text())
            origin = {"camera-layout": "camera", "stitched-layout": "rink-mask"}.get(name, "playback-start")
            assert data == {"version": 1, "preview": image.name, "width": 64, "height": 32, "source": origin,
                            "time_ns": "400000000" if name == "camera-layout" else "0"}, data
            assert image.read_bytes()[:8] == b"\x89PNG\r\n\x1a\n"
        else:
            assert result.returncode != 0 and not image.exists(), name
