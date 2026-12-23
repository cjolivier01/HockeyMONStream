"""Reconcile packaged arena layouts with the administrator's installed copies."""

import json
import os
import shutil
import stat
import sys
import tempfile
from pathlib import Path

from scoreboard_layout_catalog import MAX_PROFILE_BYTES, validate_profile


def read_profile(contents):
    if len(contents) > MAX_PROFILE_BYTES:
        raise ValueError("layout exceeds 64 KiB")

    def unique_keys(pairs):
        result = dict(pairs)
        if len(result) != len(pairs):
            raise ValueError("duplicate layout key")
        return result

    profile = json.loads(contents, object_pairs_hook=unique_keys)
    validate_profile(profile)
    return profile


def merge_profile(base, local, incoming):
    missing = object()
    conflicts = []

    def choose(key, before, ours, theirs):
        if ours == before:
            return theirs
        if theirs != before and theirs != ours:
            conflicts.append(key)
        return ours

    result = {}
    for key in ("name", "schema", "illumination"):
        value = choose(key, base.get(key, missing), local.get(key, missing), incoming.get(key, missing))
        if value is not missing:
            result[key] = value
    if base["size"] != incoming["size"] or base["size"] != local["size"]:
        # Boxes on different reference canvases cannot be mixed, even when
        # each rectangle would still validate inside the resulting bounds.
        result["size"], result["fields"] = choose(
            "size/fields", *((p["size"], p["fields"]) for p in (base, local, incoming))
        )
    else:
        result["size"] = local["size"]
        result["fields"] = {}
        for key in sorted(local["fields"].keys() | incoming["fields"].keys()):
            value = choose(key, *(p["fields"].get(key, missing) for p in (base, local, incoming)))
            if value is not missing:
                result["fields"][key] = value
    validate_profile(result)
    return result, conflicts


def sync_directory(directory):
    fd = os.open(directory, os.O_RDONLY | os.O_DIRECTORY)
    try:
        os.fsync(fd)
    finally:
        os.close(fd)


def publish(path, contents):
    with tempfile.NamedTemporaryFile(dir=path.parent, prefix=".layout-", delete=False) as stream:
        tmp = Path(stream.name)
        try:
            stream.write(contents)
            stream.flush()
            if path.exists():
                previous = path.stat()
                if (previous.st_uid, previous.st_gid) != (os.geteuid(), os.getegid()):
                    os.fchown(stream.fileno(), previous.st_uid, previous.st_gid)
                shutil.copystat(path, tmp)
                os.utime(tmp, None)
            else:
                tmp.chmod(0o644)
            os.fsync(stream.fileno())
            os.replace(tmp, path)
            sync_directory(path.parent)
        finally:
            tmp.unlink(missing_ok=True)


def restore_legacy(state, active, factory, ancestors):
    legacy = state / "legacy"
    if not legacy.is_dir():
        return
    for record in sorted(legacy.glob("*.json")):
        path = active / record.name
        saved = record / "local"
        incoming = factory / record.name
        if not os.path.lexists(path):
            if os.path.lexists(saved):
                # Same-filesystem rename at the destination publishes symlinks
                # as symlinks and preserves old modes, timestamps and ownership.
                with tempfile.TemporaryDirectory(dir=active, prefix=".restore-") as tmp:
                    copy = Path(tmp) / "local"
                    shutil.copy2(saved, copy, follow_symlinks=False)
                    owner = saved.lstat()
                    if (owner.st_uid, owner.st_gid) != (os.geteuid(), os.getegid()):
                        os.chown(copy, owner.st_uid, owner.st_gid, follow_symlinks=False)
                    if not copy.is_symlink():
                        with copy.open("rb") as stream:
                            os.fsync(stream.fileno())
                    os.replace(copy, path)
                    sync_directory(active)
            elif incoming.is_file():
                # A missing file owned by an older package was deleted locally.
                publish(ancestors / path.name, incoming.read_bytes())
        shutil.rmtree(record)
    legacy.rmdir()


def reconcile_one(path, ancestor, incoming):
    old = ancestor.read_bytes() if ancestor.exists() else None
    if not os.path.lexists(path):
        if old is None and incoming is not None:
            publish(path, incoming)
        return
    mode = path.lstat().st_mode
    if not stat.S_ISREG(mode) or old is None or old == incoming:
        return
    with path.open("rb") as stream:
        local = stream.read(MAX_PROFILE_BYTES + 1)
    if local == old:
        if incoming is None:
            path.unlink()
            sync_directory(path.parent)
        else:
            publish(path, incoming)
        return
    if incoming is None:
        return  # An upstream removal leaves a locally modified file in place.
    try:
        current = read_profile(local)
        updated, conflicts = merge_profile(read_profile(old), current, read_profile(incoming))
        if conflicts:
            print(f"{path}: keeping local {', '.join(conflicts)}", file=sys.stderr)
        if updated != current:
            encoded = (json.dumps(updated, ensure_ascii=False, indent=2) + "\n").encode()
            if len(encoded) > MAX_PROFILE_BYTES:
                encoded = json.dumps(updated, ensure_ascii=False, separators=(",", ":")).encode()
            publish(path, encoded)
    except (ValueError, TypeError, RecursionError) as error:
        print(f"{path}: keeping local layout ({error})", file=sys.stderr)


def configure(root):
    active = root / "opt/hstream/configs/scoreboard-layouts"
    factory = root / "opt/hstream/share/scoreboard-layouts"
    state = root / "var/lib/hstream/scoreboard-layouts"
    ancestors = state / "base"
    active.mkdir(parents=True, exist_ok=True)
    ancestors.mkdir(mode=0o700, parents=True, exist_ok=True)
    if not factory.is_dir():
        raise ValueError(f"Missing packaged scoreboard layouts at {factory}")
    defaults = {path.name: path.read_bytes() for path in sorted(factory.glob("*.json"))}
    for contents in defaults.values():
        read_profile(contents)
    restore_legacy(state, active, factory, ancestors)
    for name in sorted(defaults.keys() | {p.name for p in ancestors.glob("*.json")}):
        ancestor = ancestors / name
        incoming = defaults.get(name)
        reconcile_one(active / name, ancestor, incoming)
        # Publish the new ancestor after the live file so a retried configure
        # can replay a merge interrupted between these two writes.
        if incoming is None:
            ancestor.unlink()
        elif not ancestor.exists() or ancestor.read_bytes() != incoming:
            publish(ancestor, incoming)


if __name__ == "__main__":
    configure(Path(os.environ.get("DPKG_ROOT") or "/"))
