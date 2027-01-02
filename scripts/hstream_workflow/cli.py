"""Command interface to durable native workflow execution."""

import argparse
import json
import os
import shlex
import sys
import time
from pathlib import Path

from .controller import Controller, SubmissionRejected, serve
from .dispatch import dispatch
from .files import private_directory, read_json, sync_directory, write_json
from .schema import WorkflowError, digest, require, uuid_value, validate_plan
from .state import Registry
from .program import SetupRequired

def export_plan(registry, plan_path, output):
    controller = Controller(registry)
    plan = validate_plan(read_json(plan_path))
    for key, profile in plan["profiles"].items():
        require(
            key in controller.config["profiles"]
            and digest(profile) == digest(controller.config["profiles"][key]),
            "Export profile is not installed",
        )
    output = Path(output).absolute()
    private_directory(output.parent)
    sealed = output.with_name(output.name + ".plan.json")
    write_json(sealed, plan, exclusive=True)
    launcher = str(Path(__file__).resolve().parents[1] / "hstream-workflow")
    contents = (
        "#!/usr/bin/env bash\n"
        "# Workflow controller: run directly or in a CPU-only Slurm allocation.\n"
        "# GPU resources are requested independently for each ready task.\n"
        "set -euo pipefail\numask 077\n"
        "exec "
        + shlex.join(
            [
                launcher,
                "run",
                "--registry",
                str(Path(registry).absolute()),
                "--plan",
                str(sealed),
            ]
        )
        + ' "$@"\n'
    )
    try:
        with output.open("x", encoding="utf-8") as stream:
            stream.write(contents)
            stream.flush()
            os.fsync(stream.fileno())
        output.chmod(0o700)
        sync_directory(output.parent)
    except OSError:
        sealed.unlink(missing_ok=True)
        raise
    return {
        "script": str(output),
        "plan": str(sealed),
        "workflow_id": plan["workflow_id"],
        "plan_digest": digest(plan),
    }


def parser():
    root = argparse.ArgumentParser(description=__doc__)
    commands = root.add_subparsers(dest="command", required=True)
    setup = commands.add_parser("setup", help="Create, inspect or edit cluster setup")
    operation = setup.add_mutually_exclusive_group(required=True)
    operation.add_argument("--request", type=Path)
    operation.add_argument("--capabilities", action="store_true", help="Report supported setup features")
    for name in ("program-options", "program-submit", "program-status"):
        command = commands.add_parser(name)
        command.add_argument("--registry", required=True, type=Path)
        command.add_argument("--game-dir", required=True, type=Path)
        if name == "program-submit":
            command.add_argument("--request", required=True, type=Path)
        if name == "program-status":
            command.add_argument("--workflow")
            command.add_argument("--include-log", action="store_true")
    for name in (
        "profiles",
        "submit",
        "status",
        "cancel",
        "retry",
        "serve",
        "run",
        "export",
        "log",
        "events",
        "reconcile",
    ):
        command = commands.add_parser(name)
        command.add_argument("--registry", required=True, type=Path)
        if name in {"submit", "run", "export"}:
            command.add_argument("--plan", required=True, type=Path)
        if name in {"submit", "run"}:
            command.add_argument("--game-dir", type=Path)
        if name in {"status", "cancel", "retry", "log", "events", "reconcile"}:
            command.add_argument("--workflow", required=True)
        if name in {"cancel", "retry"}:
            command.add_argument("--epoch", required=True, type=int)
        if name == "retry":
            command.add_argument("--stage", required=True, action="append")
            command.add_argument("--candidate", action="append")
        if name == "log":
            command.add_argument("--stage", required=True)
            command.add_argument("--attempt")
        if name == "events":
            command.add_argument("--stage")
        if name == "export":
            command.add_argument("--output", required=True, type=Path)
        if name == "serve":
            command.add_argument("--once", action="store_true")
    return root


def main(argv=None):
    argv = list(sys.argv[1:] if argv is None else argv)
    args = parser().parse_args(argv)
    checking_config = args.command == "program-options"
    try:
        if args.command == "setup":
            from .setup import SETUP_RECOVERY, handle_request

            if args.capabilities:
                print(json.dumps({"schema": 1, "features": [SETUP_RECOVERY]}))
                return 0
            try:
                result = handle_request(read_json(args.request))
            except (KeyError, TypeError) as error:
                raise WorkflowError(
                    "Incomplete or invalid setup request: " + str(error)
                ) from error
            print(json.dumps(result))
            return 0
        dispatch(args.registry, argv)
        if args.command == "serve":
            serve(args.registry, args.once)
            return 0
        controller = Controller(args.registry)
        checking_config = False
        if args.command.startswith("program-"):
            from . import program

            if args.command == "program-options":
                result = program.options(controller, args.game_dir)
            elif args.command == "program-submit":
                result = program.submit(
                    controller, args.game_dir, read_json(args.request)
                )
            else:
                result = program.status(
                    controller,
                    args.game_dir,
                    args.workflow,
                    include_log=args.include_log,
                )
        elif args.command == "profiles":
            result = controller.profiles()
        elif args.command in {"submit", "run"}:
            plan = read_json(args.plan)
            game = args.game_dir or plan.get("source_identity", {}).get(
                "game_directory"
            )
            require(
                game is not None, "Specify --game-dir or a sealed source game_directory"
            )
            result = controller.register(
                plan, game, defer_admission=args.command == "submit"
            )
            if args.command == "run":
                while True:
                    controller.tick(plan["workflow_id"])
                    result = controller.status(plan["workflow_id"])
                    if (
                        result["state"] in {"succeeded", "failed", "cancelled"}
                        and "controller_error" not in result
                    ):
                        break
                    if result["state"] == "recovery" or "controller_error" in result:
                        print(json.dumps(result, sort_keys=True))
                        return 2
                    time.sleep(controller.defaults["poll_interval_ms"] / 1000)
                print(json.dumps(result, sort_keys=True))
                return 0 if result["state"] == "succeeded" else 1
        elif args.command == "export":
            result = export_plan(args.registry, args.plan, args.output)
        elif args.command == "status":
            result = controller.status(args.workflow)
        elif args.command == "cancel":
            result = controller.cancel(args.workflow, args.epoch)
        elif args.command == "retry":
            result = controller.retry(
                args.workflow, args.stage, args.epoch, args.candidate
            )
        elif args.command == "events":
            result = controller.events(args.workflow, args.stage)
        elif args.command == "log":
            result = controller.log(args.workflow, args.stage, args.attempt)
        else:
            result = controller.tick(args.workflow)
        print(json.dumps(result, sort_keys=True))
        return 0
    except SubmissionRejected as exc:
        print(
            json.dumps(
                {
                    "error": str(exc)[:8192],
                    "submission": "rejected",
                    "workflow_id": exc.workflow_id,
                }
            ),
            file=sys.stderr,
        )
        return 2
    except (OSError, WorkflowError, ValueError) as exc:
        response = {"error": str(exc)[:8192]}
        if isinstance(exc, SetupRequired):
            response["setup_required"] = True
        elif checking_config and isinstance(exc, FileNotFoundError):
            # A missing pinned launcher or runtime file on a configured cluster
            # is an operational error. Only a missing settings file is first use.
            try:
                (args.registry / "config.json").lstat()
            except FileNotFoundError:
                response["setup_required"] = True
            except OSError:
                pass
        if args.command == "setup":
            from .setup import readable_error

            response["error"] = readable_error(exc)[:8192]
        if args.command in {"submit", "program-submit"}:
            try:
                workflow_id = (
                    uuid_value(read_json(args.request)["id"], "Program job ID")
                    if args.command == "program-submit"
                    else validate_plan(read_json(args.plan))["workflow_id"]
                )
                registry = Registry(args.registry)
                with registry.lock():
                    if (
                        workflow_id not in registry.read()["workflows"]
                        and not registry.history_path(workflow_id).exists()
                    ):
                        response.update(submission="rejected", workflow_id=workflow_id)
            except (KeyError, OSError, ValueError):
                pass  # An unreadable registry cannot prove non-acceptance.
        print(json.dumps(response), file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
