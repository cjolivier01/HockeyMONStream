"""Bounded, pinned filesystem operations for private workflow state."""

import codecs
import contextlib
import fcntl
import hashlib
import json
import os
import stat
import tempfile
from pathlib import Path

from .schema import MAX_PLAN_BYTES, WorkflowError, canonical, require


def identity(info):
    return (info.st_dev, info.st_ino, info.st_size, info.st_mtime_ns, info.st_ctime_ns)


def private_directory(path, create=False):
    path = Path(path).absolute()
    require(
        path == path.resolve(), "Workflow state directories cannot contain symlinks"
    )
    if create:
        path.mkdir(parents=True, exist_ok=True, mode=0o700)
    info = path.lstat()
    require(
        stat.S_ISDIR(info.st_mode) and info.st_uid == os.getuid(),
        "Workflow directory needs the current owner",
    )
    require(
        not info.st_mode & 0o022,
        "Workflow directory must not be writable by other users",
    )
    return path


@contextlib.contextmanager
def _pinned_file(path, *, allow_append=False, parent_identity=None):
    """Traverse with openat and retain every ancestor through validation."""
    path = Path(path).absolute()
    require(".." not in path.parts, "Parent traversal is forbidden")
    directories = []
    descriptor = None
    try:
        parent = os.open("/", os.O_RDONLY | os.O_DIRECTORY | os.O_CLOEXEC)
        directories.append((parent, None, None))
        for part in path.parts[1:-1]:
            child = os.open(
                part,
                os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW | os.O_CLOEXEC,
                dir_fd=parent,
            )
            directories.append((child, parent, part))
            parent = child
        if parent_identity is not None:
            info = os.fstat(parent)
            require(
                (info.st_dev, info.st_ino) == parent_identity,
                "Workflow log directory changed",
            )
        descriptor = os.open(
            path.name,
            os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK | os.O_CLOEXEC,
            dir_fd=parent,
        )
        before = os.fstat(descriptor)
        require(stat.S_ISREG(before.st_mode), "Expected a regular workflow file")
        yield descriptor, before
        if allow_append:
            named = os.stat(path.name, dir_fd=parent, follow_symlinks=False)
            require(
                (before.st_dev, before.st_ino) == (named.st_dev, named.st_ino)
                and named.st_size >= before.st_size,
                "Workflow log was replaced or truncated while reading",
            )
        else:
            require(
                identity(before) == identity(os.fstat(descriptor)),
                "Workflow file changed while reading",
            )
            require(
                identity(before)
                == identity(os.stat(path.name, dir_fd=parent, follow_symlinks=False)),
                "Workflow file was replaced while reading",
            )
        for child, ancestor, name in directories[1:]:
            opened = os.fstat(child)
            current = os.stat(name, dir_fd=ancestor, follow_symlinks=False)
            require(
                stat.S_ISDIR(current.st_mode)
                and (opened.st_dev, opened.st_ino) == (current.st_dev, current.st_ino),
                "Workflow ancestor was replaced while reading",
            )
    finally:
        if descriptor is not None:
            os.close(descriptor)
        for descriptor, _, _ in reversed(directories):
            os.close(descriptor)


def read_bytes(path, maximum=MAX_PLAN_BYTES):
    with _pinned_file(path) as (descriptor, before):
        require(0 <= before.st_size <= maximum, "Workflow file exceeds its byte bound")
        chunks, size = [], 0
        while True:
            chunk = os.read(descriptor, min(65536, maximum + 1 - size))
            if not chunk:
                break
            chunks.append(chunk)
            size += len(chunk)
            require(size <= maximum, "Workflow file grew beyond its byte bound")
        require(
            identity(before) == identity(os.fstat(descriptor)),
            "Workflow file changed while reading",
        )
        require(
            identity(before) == identity(os.stat(path, follow_symlinks=False)),
            "Workflow file was replaced while reading",
        )
        return b"".join(chunks)


def read_json(path, maximum=MAX_PLAN_BYTES):
    return decode_json(read_bytes(path, maximum))


def decode_json(contents):
    try:

        def unique(pairs):
            result = {}
            for key, child in pairs:
                require(key not in result, "Duplicate workflow JSON key")
                result[key] = child
            return result

        value = json.loads(
            contents,
            object_pairs_hook=unique,
            parse_constant=lambda _: (_ for _ in ()).throw(
                ValueError("Non-finite JSON")
            ),
        )
    except (ValueError, UnicodeError, RecursionError) as exc:
        raise WorkflowError("Invalid workflow JSON document") from exc
    require(isinstance(value, dict), "Expected workflow JSON object")
    return value


def read_tail(path, maximum, *, allow_append=False, parent_identity=None):
    """Read a bounded tail, optionally allowing a live producer to append."""
    with _pinned_file(
        path, allow_append=allow_append, parent_identity=parent_identity
    ) as (descriptor, before):
        os.lseek(descriptor, max(0, before.st_size - maximum), os.SEEK_SET)
        maximum = min(maximum, before.st_size)
        chunks, size = [], 0
        while size < maximum:
            chunk = os.read(descriptor, maximum - size)
            if not chunk:
                break
            chunks.append(chunk)
            size += len(chunk)
        return b"".join(chunks)


def log_window(path, source, maximum, *, cursor=None, parent_identity=None):
    """Return exact source byte offsets for a UTF-8-safe window of a growing log."""
    path = Path(path)
    pending_prefix = False
    with _pinned_file(path, allow_append=True, parent_identity=parent_identity) as (
        fd,
        info,
    ):
        end = info.st_size
        if cursor is not None:
            require(
                type(cursor["generation"]) is int
                and cursor["generation"] >= 0
                and cursor["inode"] == str(info.st_ino)
                and type(cursor["end"]) is int
                and 0 <= cursor["end"] <= end,
                "Task log cursor no longer identifies this segment",
            )
            end = cursor["end"]
        start = max(0, end - maximum)
        data = os.pread(fd, end - start, start)
        require(len(data) == end - start, "Task log was truncated while reading")
        if cursor is not None and "stream" in cursor:
            stream = cursor["stream"]
            capacity = cursor["segment_bytes"]
            previous = cursor["previous_inode"]
            require(
                isinstance(stream, str)
                and len(stream) == 32
                and all(c in "0123456789abcdef" for c in stream)
                and type(capacity) is int
                and capacity > 0
                and end <= capacity
                and isinstance(previous, str)
                and (
                    not previous or (cursor["generation"] > 0 and previous.isdecimal())
                ),
                "Invalid rotating task log cursor",
            )
            origin = cursor["generation"] * capacity
            source += ":" + stream
            if previous and len(data) < maximum:
                count = min(capacity, maximum - len(data))
                # Keep the active file pinned while opening its predecessor.
                # Never borrow bytes from an unverified replacement of .1.
                try:
                    with _pinned_file(path.with_name(path.name + ".1")) as (
                        prior,
                        prior_info,
                    ):
                        require(
                            prior_info.st_dev == info.st_dev
                            and str(prior_info.st_ino) == previous
                            and prior_info.st_size == capacity,
                            "Previous task log segment changed",
                        )
                        prefix = os.pread(prior, count, capacity - count)
                        require(
                            len(prefix) == count,
                            "Previous task log was truncated while reading",
                        )
                except (OSError, WorkflowError):
                    prefix = b""
                    pending_prefix = True
                data = prefix + data
                start -= len(prefix)
            start += origin
            end += origin
        else:
            # Earlier workers certify a single file and its segment-local offsets.
            if cursor is not None:
                source += ":" + str(cursor["generation"])
            source += f":{info.st_dev:x}:{info.st_ino:x}"
    if start:
        # A retained tail may start inside a codepoint.
        skip = 0
        while skip < min(3, len(data)) and 0x80 <= data[skip] <= 0xBF:
            skip += 1
        start += skip
        data = data[skip:]
    decoder = codecs.getincrementaldecoder("utf-8")("surrogateescape")
    text = decoder.decode(data)
    pending, _ = decoder.getstate()
    # Preserve one output byte per malformed input byte, so offsets still apply
    # to the displayed UTF-8 text. A split final codepoint waits for its suffix.
    text = text.encode("utf-8", errors="replace").decode("utf-8")
    return {
        "source": source,
        "start": str(start),
        "end": str(end - len(pending)),
        "text": text,
        **({"pending_prefix": True} if pending_prefix else {}),
    }


def sync_directory(path):
    descriptor = os.open(
        path, os.O_RDONLY | os.O_DIRECTORY | os.O_CLOEXEC | os.O_NOFOLLOW
    )
    try:
        os.fsync(descriptor)
    finally:
        os.close(descriptor)


def write_json(path, value, *, exclusive=False):
    path = Path(path)
    contents = canonical(value) + b"\n"
    private_directory(path.parent)
    descriptor, temporary = tempfile.mkstemp(prefix=".workflow-", dir=path.parent)
    try:
        with os.fdopen(descriptor, "wb") as output:
            output.write(contents)
            output.flush()
            os.fsync(output.fileno())
        if exclusive:
            os.link(temporary, path, follow_symlinks=False)
            os.unlink(temporary)
        else:
            require(not path.is_symlink(), "Cannot replace a symlinked state file")
            os.replace(temporary, path)
        sync_directory(path.parent)
    finally:
        if os.path.exists(temporary):
            os.unlink(temporary)


@contextlib.contextmanager
def locked(path, *, blocking=True, shared=False):
    path = Path(path)
    private_directory(path.parent)
    descriptor = os.open(
        path,
        os.O_CREAT | os.O_RDWR | os.O_NOFOLLOW | os.O_NONBLOCK | os.O_CLOEXEC,
        0o600,
    )
    try:
        info = os.fstat(descriptor)
        require(
            stat.S_ISREG(info.st_mode) and info.st_uid == os.getuid(),
            "Invalid workflow lock owner/type",
        )
        require(not info.st_mode & 0o077, "Workflow lock must be private")
        mode = fcntl.LOCK_SH if shared else fcntl.LOCK_EX
        fcntl.flock(descriptor, mode | (0 if blocking else fcntl.LOCK_NB))
        require(
            identity(info) == identity(os.stat(path, follow_symlinks=False)),
            "Workflow lock was replaced",
        )
        yield descriptor
    finally:
        os.close(descriptor)


def file_digest(path, maximum):
    with _pinned_file(path) as (descriptor, before):
        require(0 <= before.st_size <= maximum, "Artifact exceeds its byte bound")
        result, size = hashlib.sha256(), 0
        while True:
            chunk = os.read(descriptor, 1024 * 1024)
            if not chunk:
                break
            size += len(chunk)
            require(size <= maximum, "Artifact grew beyond its byte bound")
            result.update(chunk)
        require(
            identity(before) == identity(os.fstat(descriptor)),
            "Artifact changed while hashing",
        )
        require(
            identity(before) == identity(os.stat(path, follow_symlinks=False)),
            "Artifact path changed while hashing",
        )
        return {"size": size, "sha256": result.hexdigest()}


def contained(root, relative):
    root = Path(root).resolve(strict=True)
    relative = Path(relative)
    require(
        not relative.is_absolute() and relative.parts and ".." not in relative.parts,
        "Invalid artifact relative path",
    )
    path = root
    for part in relative.parts:
        path = path / part
        require(not path.is_symlink(), "Artifact symlinks are forbidden")
    require(path.resolve().is_relative_to(root), "Artifact escaped its private root")
    return path
