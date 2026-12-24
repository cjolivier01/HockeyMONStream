#!/usr/bin/env python3
"""Load/save the desktop scoreboard catalog or preview an upright board."""

import argparse
import base64
import fcntl
import json
import os
import sys
import tempfile
from pathlib import Path

from scoreboard_layout_catalog import (
    MAX_CATALOG_BYTES,
    canonical_json,
    catalog_revision,
    empty_catalog,
    save_layout,
    validate_catalog,
)


def load_catalog(path):
    try:
        with path.open("rb") as stream:
            contents = stream.read(MAX_CATALOG_BYTES + 1)
    except FileNotFoundError:
        return empty_catalog()
    if len(contents) > MAX_CATALOG_BYTES:
        raise ValueError("Scoreboard layout catalog exceeds 512 KiB")
    return validate_catalog(json.loads(contents))


def publish(path, request):
    path.parent.mkdir(parents=True, exist_ok=True, mode=0o700)
    with path.with_suffix(".lock").open("a+b") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        updated = save_layout(load_catalog(path), **request)
        with tempfile.NamedTemporaryFile(dir=path.parent, prefix=".scoreboard-layouts-", delete=False) as new:
            try:
                new.write(canonical_json(updated).encode())
                new.flush()
                os.fsync(new.fileno())
                os.replace(new.name, path)
                directory = os.open(path.parent, os.O_DIRECTORY | os.O_RDONLY)
                try:
                    os.fsync(directory)
                finally:
                    os.close(directory)
            finally:
                Path(new.name).unlink(missing_ok=True)
    return updated


def request_json(limit):
    data = sys.stdin.buffer.read(limit + 1)
    if len(data) > limit:
        raise ValueError("Scoreboard editor request is too large")
    value = json.loads(data)
    if not isinstance(value, dict):
        raise ValueError("Expected a scoreboard editor request")
    return value


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("command", choices=("catalog", "save", "preview"))
    command = parser.parse_args().command
    if command == "preview":
        from scoreboard_layout_preview import preview_fields

        request = request_json(23 * 1024 * 1024)
        board = base64.b64decode(request["image"], validate=True)
        return preview_fields(request["profile"], board, include_offset=True)
    path = Path.home() / ".config/hstream-ui/scoreboard-layouts.json"
    catalog = load_catalog(path) if command == "catalog" else publish(path, request_json(MAX_CATALOG_BYTES))
    return {"catalog": catalog, "revision": catalog_revision(catalog)}


if __name__ == "__main__":
    try:
        print(canonical_json(main()))
    except (OSError, ValueError, TypeError, KeyError, ImportError) as exc:
        sys.exit(str(exc))
