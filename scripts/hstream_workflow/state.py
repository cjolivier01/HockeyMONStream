"""Private workflow registry, atomic state and shared capacity reservations."""

import os
import stat
from contextlib import contextmanager
from pathlib import Path

from .files import locked, private_directory, read_json, write_json
from .schema import digest, require, uuid_value


def indexed_owner(workflow, entry):
    """Return the owner of a reachable run, or None if its execution files are gone."""
    from .graph import STATES

    directory = Path(entry["directory"])
    try:
        # Check completeness before interpreting any leftover document. An
        # incomplete history cannot run even if one of its remnants is corrupt.
        files = [
            (directory / name).lstat()
            for name in ("owner.json", "state.json", "plan.json")
        ]
        require(
            all(stat.S_ISREG(info.st_mode) for info in files),
            "Invalid workflow history file",
        )
        owner = read_json(directory / "owner.json")
        require(
            owner.get("workflow_id") == workflow
            and type(owner.get("released")) is bool,
            "Invalid workflow ownership journal",
        )
        if not owner["released"]:
            state = read_json(directory / "state.json")
            require(
                state.get("workflow_id") == workflow
                and state.get("plan_digest") == entry["plan_digest"]
                and isinstance(state.get("nodes"), dict)
                and state["nodes"]
                and all(
                    isinstance(node, dict) and node.get("state") in STATES
                    for node in state["nodes"].values()
                ),
                f"Invalid saved state for workflow {workflow}",
            )
            plan = read_json(directory / "plan.json")
            require(
                plan.get("workflow_id") == workflow
                and digest(plan) == entry["plan_digest"],
                f"Invalid saved plan for workflow {workflow}",
            )
        return owner
    except (FileNotFoundError, NotADirectoryError):
        return None


class Registry:
    def __init__(self, root):
        self.root = private_directory(root)

    def lock(self):
        return locked(self.root / "registry.lock")

    def read(self):
        path = self.root / "registry.json"
        if not path.exists():
            return {"schema": 1, "workflows": {}, "reservations": {}}
        value = read_json(path)
        require(
            set(value) == {"schema", "workflows", "reservations"}
            and value["schema"] == 1,
            "Invalid workflow registry",
        )
        require(
            isinstance(value["workflows"], dict) and len(value["workflows"]) <= 4096,
            "Invalid workflow registry members",
        )
        require(
            isinstance(value["reservations"], dict)
            and len(value["reservations"]) <= 4096,
            "Invalid resource reservation ledger",
        )
        return value

    def write(self, value):
        write_json(self.root / "registry.json", value)

    def history_path(self, workflow_id):
        return self.root / (
            "unavailable-" + uuid_value(workflow_id, "workflow ID") + ".json"
        )

    def admission_lock(self, workflow_id, *, blocking=True, shared=False):
        path = self.root / (
            "admission-" + uuid_value(workflow_id, "workflow ID") + ".lock"
        )
        return locked(path, blocking=blocking, shared=shared)

    @contextmanager
    def admission(self, workflow):
        with self.admission_lock(workflow, shared=True) as gate:
            with self.lock():
                require(
                    workflow in self.read()["workflows"],
                    "This workflow is no longer scheduled.",
                )
            yield gate

    def archive_missing(self, workflows, ledger=None):
        """Call under the registry lock. Preserve each reference before retiring it."""
        if not workflows:
            return
        if ledger is None:
            ledger = self.read()
        for workflow in workflows:
            require(
                not any(
                    row["workflow_id"] == workflow
                    for row in ledger["reservations"].values()
                ),
                "A workflow with reserved capacity cannot be archived",
            )
            try:
                with self.admission_lock(workflow, blocking=False):
                    entry = ledger["workflows"][workflow]
                    require(
                        indexed_owner(workflow, entry) is None,
                        "The workflow history became available. Try again.",
                    )
                    # A durable copy precedes the atomic removal from the scheduler.
                    # The active entry takes precedence after an interrupted write.
                    write_json(self.history_path(workflow), entry)
                    del ledger["workflows"][workflow]
            except BlockingIOError as error:
                raise ValueError(
                    "A recording ownership change is in progress. Try again when it finishes."
                ) from error
        self.write(ledger)

    def require_available(self, workflow_id):
        require(
            not self.history_path(workflow_id).exists(),
            f"Workflow {workflow_id} was archived because its recording history was unavailable. "
            "Submit a new job to process this recording.",
        )

    def lookup(self, workflow_id):
        uuid_value(workflow_id, "workflow ID")
        with self.lock():
            entry = self.read()["workflows"].get(workflow_id)
            if entry is None:
                self.require_available(workflow_id)
        require(entry is not None, "Unknown workflow")
        directory = private_directory(entry["directory"])
        require(
            directory == Path(entry["game"]) / "_hockeymon/workflows" / workflow_id,
            "Workflow registry directory changed",
        )
        return directory, entry

    def reserve(
        self, workflow_id, stage_id, attempt_id, profile_id, profile, request_digest
    ):
        """Call while holding this workflow's lock; never launch under registry lock."""
        with self.lock():
            ledger = self.read()
            existing = ledger["reservations"].get(attempt_id)
            if existing:
                require(
                    existing["workflow_id"] == workflow_id
                    and existing["stage_id"] == stage_id
                    and existing["request_digest"] == request_digest,
                    "Reservation identity changed",
                )
                return existing
            require(
                workflow_id in ledger["workflows"],
                "Cannot reserve an unregistered workflow",
            )
            active = [
                row
                for row in ledger["reservations"].values()
                if row["pool"] == profile["pool"]
            ]
            if (
                len(active) >= profile["limits"]["concurrency"]
                or sum(row["user"] == os.getuid() for row in active)
                >= profile["limits"]["per_user"]
            ):
                return None
            device = None
            if profile["executor"] == "local" and profile["resources"]["gpus"]:
                # Device exclusion spans pool aliases and even differently named
                # pools in this registry: one physical GPU cannot be leased twice.
                occupied = {
                    row["device"]
                    for row in ledger["reservations"].values()
                    if row["device"]
                }
                available = [
                    item
                    for item in profile["resources"]["devices"]
                    if item not in occupied
                ]
                if not available:
                    return None
                device = available[0]
            row = {
                "workflow_id": workflow_id,
                "stage_id": stage_id,
                "attempt_id": attempt_id,
                "profile_id": profile_id,
                "profile_digest": digest(profile),
                "pool": profile["pool"],
                "user": os.getuid(),
                "device": device,
                "request_digest": request_digest,
            }
            ledger["reservations"][attempt_id] = row
            self.write(ledger)
            return row

    def release(self, workflow_id, attempt_id, *, stopped, cleanup_complete):
        require(
            stopped is True and cleanup_complete is True,
            "Capacity release requires shutdown and cleanup proof",
        )
        with self.lock():
            ledger = self.read()
            reservation = ledger["reservations"].get(attempt_id)
            if reservation is None:
                return
            require(
                reservation["workflow_id"] == workflow_id,
                "Cannot release another workflow's reservation",
            )
            del ledger["reservations"][attempt_id]
            self.write(ledger)


def attempt_directory(directory, attempt_id):
    uuid_value(attempt_id, "attempt ID")
    return private_directory(Path(directory) / "attempts" / attempt_id, create=True)
