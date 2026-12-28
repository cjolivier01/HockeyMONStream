#!/usr/bin/env python3
"""Actual bounded CPU diagnosis adapter, including scope and filesystem fences."""

import copy
import hashlib
import json
import os
import subprocess
import sys
import tempfile
from pathlib import Path


def encoded(value):
    return json.dumps(value, sort_keys=True, separators=(",", ":")).encode()


TOKEN = "a" * 64
INVOCATION = "b" * 32
CONTEXT = {
    "version": 1,
    "selected": {
        "matcher": "akaze-hamming",
        "mapping_backend": "opencv-magsac",
        "projection": "rectilinear",
        "frame_count": 4,
        "control_point_limit": 1500,
        "max_output_width": 8192,
        "camera": {
            "configuration": "gopro-mission-1",
            "horizontal_fov": 127.2,
            "vertical_fov": 95.0,
        },
    },
    "defaults": {
        "control_point_limit": 1500,
        "camera": {
            "configuration": "gopro-mission-1",
            "horizontal_fov": 127.2,
            "vertical_fov": 95.0,
        },
    },
    "camera_differs_from_defaults": False,
    "calibration_required": True,
    "calibration_start_stage": "input",
    "calibration_only": False,
}


def records(generation=1, context=None):
    envelope = {
        "version": 1,
        "binding": TOKEN,
        "invocation": INVOCATION,
        "generation": generation,
    }
    return (
        b"HSTREAM_FAILURE_SCOPE "
        + encoded({**envelope, "native_stage": 0, "instances": 1})
        + b"\nHSTREAM_FAILURE_CONTEXT "
        + encoded({**envelope, "context": context or CONTEXT})
        + b"\n"
    )


# What the runner printed, after its scope record, for a recording whose
# cameras could not be synchronized: it ends in configuration, before its
# context record and before any calibration stage.
EARLY = (
    b"Using persisted stitching calibration control-point limit 1500\n"
    b"Using persisted stitching calibration frame count 4\n"
    b"HSTREAM_TIMING scope=startup step=sync ms=120.4 detail=audio\n"
    b"FAILED_PRECONDITION: Audio synchronization could not find a reliable match. "
    b"Set each camera's source start to roughly the same event before retrying synchronization.\n"
)


def launch(pending):
    return lambda value: value.update(launch={"calibration_pending": pending})


def run(
    binary,
    root,
    name,
    log,
    *,
    alter=None,
    prepare=None,
    success=True,
    invocation=INVOCATION,
):
    directory = root / name
    directory.mkdir()
    (directory / "game").mkdir()
    path = directory / "pipeline.log"
    path.write_bytes(log)
    info = path.stat()
    request = {
        "schema": 1,
        "root": str(directory),
        "game_dir": "game",
        "run_id": "diagnostic-" + name,
        "operation": "calibration-failure-diagnose",
        "authorized_media": [],
        "runtime": {},
        "payload": {
            "version": 1,
            "binding": {
                "parent_run_id": "c" * 32,
                "native_run_id": "native-failure-test",
                "binding_token": TOKEN,
                "deployment_digest": "d" * 64,
                "supervisor_request_sha256": "e" * 64,
                "admission_digest": "f" * 64,
                "workflow": None,
            },
            "terminal": {
                "returncode": 1,
                "message": "INTERNAL: App run failed",
                "cancelled": False,
            },
            "log": {
                "path": "pipeline.log",
                "size": len(log),
                "sha256": hashlib.sha256(log).hexdigest(),
                "complete": True,
                "original_identity": {
                    "device": str(info.st_dev),
                    "inode": str(info.st_ino),
                    "size": str(info.st_size),
                    "mtime_ns": str(info.st_mtime_ns),
                    "ctime_ns": str(info.st_ctime_ns),
                },
            },
        },
    }
    if alter:
        alter(request["payload"])
    (directory / "operation-request.json").write_bytes(encoded(request))
    if prepare:
        prepare(directory, path)
    environment = {
        **os.environ,
        "CUDA_VISIBLE_DEVICES": "",
        "HIP_VISIBLE_DEVICES": "",
        "ROCR_VISIBLE_DEVICES": "",
        "HSTREAM_JOB_MANAGED_RUNTIME": "1",
    }
    process = subprocess.run(
        [str(binary), "--request", str(directory / "operation-request.json")],
        env=environment,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        timeout=10,
        check=False,
    )
    assert (process.returncode == 0) is success, (name, process.stdout.decode())
    receipt = json.loads((directory / "operation-result.json").read_text())
    assert receipt["state"] == ("complete" if success else "failed"), receipt
    assert not list((directory / "game").iterdir())
    if success:
        assert receipt["request_sha256"] == hashlib.sha256(encoded(request)).hexdigest()
        assert receipt["operation"] == "calibration-failure-diagnose"
        assert receipt["run_id"] == request["run_id"]
        assert len(receipt["artifacts"]) == 1
        assert receipt["artifacts"][0]["path"] == "operation-data.json"
        result = json.loads((directory / "operation-data.json").read_text())
        assert result == receipt["result"]
        assert result["binding"] == request["payload"]["binding"]
        assert result["log"] == request["payload"]["log"]
        assert result["invocation"] == invocation
        return result
    assert not (directory / "operation-data.json").exists()
    return None


def test(binary, root):
    capabilities = json.loads(subprocess.check_output([str(binary), "--capabilities"]))
    assert "calibration-failure-diagnosis-v1" in capabilities["features"]
    assert "calibration-failure-launch-v1" in capabilities["features"]
    assert "calibration-failure-diagnose" in capabilities["operations"]
    log = (
        records()
        + b"Cuda failure: status=2\nERROR from hmstitcher_conv0: failed to activate bufferpool\n"
    )
    log += b"ordinary output without diagnostic meaning\n" * 5000
    log += b"HSTREAM_CALIBRATION stage=calibration status=failed message=Pipeline failed during stitching calibration\n"
    result = run(binary, root, "input-oom", log)
    assert result["category"] == "cuda-oom-input-pool"
    assert result["applicability"] == "calibration"
    assert "try 4096 pixels (half)" in result["action"]
    context_record = records().splitlines()[1]
    assert result["context_record_sha256"] == hashlib.sha256(context_record).hexdigest()

    final_context = copy.deepcopy(CONTEXT)
    final_context["calibration_required"] = False
    final_context["calibration_start_stage"] = ""
    final_context["selected"]["max_output_width"] = 16384
    log = (
        records()
        + b"HSTREAM_CALIBRATION stage=calibration status=complete\n"
        + records(2, final_context)
    )
    failed = (
        log
        + b"HSTREAM_CALIBRATION stage=playback-restart status=failed message=Playback could not restart\nCUDA error at cudaBlend.cu:875: out of memory\n"
    )
    result = run(binary, root, "restart-oom", failed)
    assert result["cause_generation"] == 2 and result["category"] == "cuda-oom-blender"
    assert (
        result["solve_outcome"] == "complete" and result["restart_outcome"] == "failed"
    )
    assert result["applicability"] == "playback-restart"
    assert "try 8192 pixels (half)" in result["action"]
    completed = (
        log
        + b"HSTREAM_CALIBRATION stage=playback-restart status=complete\nPERMISSION_DENIED: archive output failed\n"
    )
    result = run(binary, root, "later-output", completed)
    assert result["applicability"] == "none" and result["restart_outcome"] == "complete"

    pending = (
        records()
        + b"HSTREAM_CALIBRATION stage=calibration status=complete\n"
        + b"PERMISSION_DENIED: post-solve output setup failed\n"
    )
    result = run(binary, root, "unconfirmed-restart", pending)
    assert result["solve_outcome"] == "complete"
    assert result["restart_outcome"] == "pending" and result["applicability"] == "none"

    for stage, label in (
        ("projection", "Apply panorama projection"),
        ("materialize", "Prepare selected calibration frames"),
    ):
        log = (
            records()
            + b"HSTREAM_CALIBRATION stage=optimizer status=started\n"
            + b"HSTREAM_CALIBRATION stage=optimizer status=complete\n"
            + f"HSTREAM_CALIBRATION stage={stage} status=started\n".encode()
            + b"HSTREAM_CALIBRATION stage=calibration status=failed message=Native substep failed\n"
        )
        result = run(binary, root, "substep-" + stage, log)
        assert result["stage"] == label and result["solve_outcome"] == "failed"
        assert f"Failed stage: {label}" in result["rendered_text"]

    scope, context = records().splitlines()
    before_context = (
        scope
        + b"\nCuda failure: status=2\n"
        + context
        + b"\nHSTREAM_CALIBRATION stage=calibration status=failed message=App run failed\n"
    )
    result = run(binary, root, "pre-context", before_context)
    assert result["category"] == "cuda-oom" and result["applicability"] == "calibration"
    assert result["cause_generation"] == 0 and result["context_record_sha256"] == ""
    assert result["configuration"] == "Native launch context unavailable"
    assert "8192" not in result["action"]

    # A launch that ends before the runner's context has no verdict of its
    # own. The supervisor's launch statement decides, as the desktop's pending
    # state does: a calibration that was still to be made has failed.
    scope_only = records().splitlines()[0] + b"\n" + EARLY
    result = run(binary, root, "early-pending", scope_only, alter=launch(True))
    assert result["applicability"] == "calibration"
    assert result["solve_outcome"] == result["restart_outcome"] == "not-observed"
    assert result["stage"] == "calibration" and result["category"] == "terminal"
    assert result["configuration"] == "Native launch context unavailable"
    assert result["cause_generation"] == 0 and result["context_record_sha256"] == ""
    assert result["reported_cause"].startswith(
        "FAILED_PRECONDITION: Audio synchronization could not find a reliable match."
    )
    assert result["rendered_text"].startswith(
        "Failed stage: calibration\nConfiguration: Native launch context unavailable\n"
    )
    assert result["evidence"] == [result["reported_cause"]]
    # Without a pending calibration, and for a supervisor that says nothing,
    # such a run has no diagnosis, as before.
    run(binary, root, "early-settled", scope_only, alter=launch(False), success=False)
    run(binary, root, "early-unstated", scope_only, success=False)
    # A runner that ends before its scope record is the same failure.
    result = run(
        binary, root, "unscoped-pending", EARLY, alter=launch(True), invocation=""
    )
    assert result["applicability"] == "calibration" and result["cause_generation"] == 0
    # Rejected records leave no verdict either; the rest is still read.
    result = run(
        binary,
        root,
        "duplicate-pending",
        records() + records() + EARLY,
        alter=launch(True),
    )
    assert result["applicability"] == "calibration"
    assert result["configuration"] == "Native launch context unavailable"
    assert result["cause_generation"] == 0 and result["context_record_sha256"] == ""
    assert "Audio synchronization" in result["reported_cause"]
    # A verdict stands whatever the launch statement says, and a calibration
    # the log shows complete and restarted is no longer pending.
    result = run(binary, root, "later-output-pending", completed, alter=launch(True))
    assert result["applicability"] == "none"
    done = (
        b"HSTREAM_CALIBRATION stage=calibration status=complete\n"
        b"HSTREAM_CALIBRATION stage=playback-restart status=complete\n"
        b"PERMISSION_DENIED: archive output failed\n"
    )
    result = run(
        binary, root, "unscoped-done", done, alter=launch(True), invocation=""
    )
    assert result["applicability"] == "none"
    assert result["solve_outcome"] == result["restart_outcome"] == "complete"
    restart = (
        b"HSTREAM_CALIBRATION stage=calibration status=complete\n"
        b"HSTREAM_CALIBRATION stage=playback-restart status=failed message=Playback could not restart\n"
    )
    result = run(
        binary, root, "unscoped-restart", restart, alter=launch(True), invocation=""
    )
    assert result["applicability"] == "playback-restart"
    # A solve that is interrupted: the runner's process is ended while a stage
    # is in progress and prints no cause. The supervisor has the exit status
    # and no words of its own; the helper tells the analysis how the process
    # ended in the sentence the desktop uses, made in one place for both.
    interrupted = (
        records()
        + b"HSTREAM_CALIBRATION stage=canvas status=started message=Building stitch maps\n"
    )
    unnamed = "The calibration process ended without reporting a specific cause."

    def ended(code, message=""):
        return lambda value: value["terminal"].update(returncode=code, message=message)

    result = run(binary, root, "killed-wrapper", interrupted, alter=ended(137))
    wrapped = "The calibration process ended before it finished (exit 137, normal exit)."
    assert result["applicability"] == "calibration"
    assert result["solve_outcome"] == "started"
    assert result["stage"] == "Build stitch maps and panorama"
    assert result["reported_cause"] == wrapped
    assert "Reported cause\n" + wrapped + "\n" in result["rendered_text"]
    # A runner that a signal ended is the desktop's "crashed", by the signal.
    result = run(binary, root, "killed-signal", interrupted, alter=ended(-9))
    assert (
        result["reported_cause"]
        == "The calibration process ended before it finished (exit 9, crashed)."
    )
    # The ends of the two ranges: 1 to 255 is an exit status, -2 to -64 a signal.
    for name, code, words in (
        ("exit-lowest", 1, "exit 1, normal exit"),
        ("exit-highest", 255, "exit 255, normal exit"),
        ("signal-lowest", -2, "exit 2, crashed"),
        ("signal-highest", -64, "exit 64, crashed"),
    ):
        result = run(binary, root, "ended-" + name, interrupted, alter=ended(code))
        assert (
            result["reported_cause"]
            == "The calibration process ended before it finished (" + words + ")."
        ), name
    # -1 is also what a supervisor holds that observed no status, and a number
    # outside both ranges is neither an exit status nor a signal: no sentence
    # prints a number the supervisor does not have.
    for name, code in (("unobserved", -1), ("no-status", 256), ("no-signal", -65)):
        result = run(binary, root, "ended-" + name, interrupted, alter=ended(code))
        assert result["applicability"] == "calibration"
        assert result["reported_cause"] == unnamed
    # The supervisor's own cause stands, and so does one the output names.
    result = run(
        binary,
        root,
        "ended-reason",
        interrupted,
        alter=ended(137, "Processing log allowance exceeded."),
    )
    assert result["reported_cause"] == "Processing log allowance exceeded."
    result = run(
        binary,
        root,
        "ended-named",
        interrupted + b"FAILED_PRECONDITION: Hugin could not write the panorama\n",
        alter=ended(137),
    )
    assert (
        result["reported_cause"]
        == "FAILED_PRECONDITION: Hugin could not write the panorama"
    )
    # A playback restart that failed has said why in its record. The desktop's
    # dialog failed on that record, and no exit status replaces its message.
    refused = (
        records()
        + b"HSTREAM_CALIBRATION stage=calibration status=complete\n"
        + b"HSTREAM_CALIBRATION stage=playback-restart status=failed"
        + b" message=Playback did not start\n"
    )
    result = run(binary, root, "ended-restart", refused, alter=ended(1))
    assert result["applicability"] == "playback-restart"
    assert result["restart_outcome"] == "failed"
    assert result["reported_cause"] == "Playback did not start"
    # A run whose calibration had completed and restarted did not end before
    # its calibration finished, and is not said to have.
    later = (
        records()
        + b"HSTREAM_CALIBRATION stage=calibration status=complete\n"
        + b"HSTREAM_CALIBRATION stage=playback-restart status=complete\n"
    )
    result = run(binary, root, "ended-later", later, alter=ended(137))
    assert result["applicability"] in ("none", "runtime")
    assert result["solve_outcome"] == result["restart_outcome"] == "complete"
    assert result["reported_cause"] == unnamed
    for name, statement in (
        ("launch-empty", {}),
        ("launch-text", {"calibration_pending": "yes"}),
        ("launch-extra", {"calibration_pending": True, "start_stage": "input"}),
        ("launch-list", [True]),
    ):
        run(
            binary,
            root,
            name,
            scope_only,
            alter=lambda value, statement=statement: value.update(launch=statement),
            success=False,
        )

    for name, altered in (
        ("token", lambda value: value["binding"].update(binding_token="c" * 64)),
        ("hash", lambda value: value["log"].update(sha256="0" * 64)),
        ("tail", lambda value: value["log"].update(complete=False)),
        ("path", lambda value: value["log"].update(path="../pipeline.log")),
        ("cancelled", lambda value: value["terminal"].update(cancelled=True)),
    ):
        run(binary, root, name, log, alter=altered, success=False)
    run(binary, root, "unscoped", b"Cuda failure: status=2\n", success=False)
    run(binary, root, "duplicate", records() + records(), success=False)

    # The pipeline answers its operator on the same output. The reply to a graph
    # read is one line, and for a Program pipeline with a preview peer it is
    # 76,461 bytes: more than a line the analysis reads. The session passes
    # such a line over, so a log is diagnosed as it is without the line,
    # wherever the line falls. While the helper refused such a log, a Program
    # run that failed after its graph was read had no diagnosis, and the
    # service, which keeps a solved calibration on the verdict, kept none.
    def reply(size):
        head = (
            b'HSTREAM_PIPELINE_INSPECTOR {"version":1,"kind":"graph",'
            b'"requestId":4308727222744075,"status":"ok","stage":0,"generation":3,'
            b'"nodes":['
        )
        element = (
            b'{"id":"0:8:pipeline/16:processing_bin_0/16:hmstitcher_conv0","appIndex":0,'
            b'"path":"8:pipeline/16:processing_bin_0/16:hmstitcher_conv0",'
            b'"parentId":"0:8:pipeline/16:processing_bin_0","name":"hmstitcher_conv0",'
            b'"factory":"nvvideoconvert","type":"Gstnvvideoconvert","state":"PLAYING",'
            b'"bin":false},'
        )
        last, end = b'{"id":"0:8:pipeline","name":"pipeline', b'"}],"edges":[]}'
        text = head + element * ((size - len(head + last + end)) // len(element)) + last
        text += b"0" * (size - len(text + end)) + end
        assert len(text) == size
        return text

    def unlogged(result):
        return {key: value for key, value in result.items() if key != "log"}

    def both(*changes):
        return lambda value: [change(value) for change in changes]

    result = run(binary, root, "long-line", records() + b"x" * 65537)
    without = run(binary, root, "long-line-without", records())
    assert unlogged(result) == unlogged(without), "long-line"
    graph = reply(76461)
    for kind, line in (("graph", graph), ("megabyte", reply(1 << 20))):
        for case, original, alter in (
            # A run that solved and restarted and was ended while it played, as
            # its supervisor states it: the verdict the service keeps a
            # calibration on.
            ("ended", completed, both(launch(True), ended(137))),
            # A restart that failed: the advice needs the launch's own width.
            ("restart", failed, None),
        ):
            name = "long-" + kind + "-" + case
            expected = unlogged(
                run(binary, root, name + "-without", original, alter=alter)
            )
            if case == "ended":
                assert expected["applicability"] == "none"
                assert (
                    expected["solve_outcome"]
                    == expected["restart_outcome"]
                    == "complete"
                )
                assert (
                    expected["cause_generation"] == 2
                    and expected["context_record_sha256"]
                )
            else:
                assert expected["category"] == "cuda-oom-blender"
                assert "try 8192 pixels (half)" in expected["action"]
            # Before every line of the log, the scope and context records
            # among them, and after the last one, with and without a line end.
            lines = original.split(b"\n")
            for place in range(len(lines)):
                changed = b"\n".join(lines[:place] + [line] + lines[place:])
                result = run(
                    binary, root, name + "-" + str(place), changed, alter=alter
                )
                assert unlogged(result) == expected, (name, place)
            result = run(binary, root, name + "-last", original + line, alter=alter)
            assert unlogged(result) == expected, name
    # What the session still refuses leaves no verdict, and no diagnosis of a
    # launch that had no calibration to make: a NUL, in a line of any length
    # (in a short line, among the first 65,536 bytes of a graph reply, and as
    # that reply's last byte), and either record's prefix on a line over the
    # record's bound, whatever the line's length. A record is never passed
    # over.
    long_nul = graph[:40000] + b"\0" + graph[40001:]
    for name, line in (
        ("nul", b"ordinary\0output"),
        ("long-nul", long_nul),
        ("last-nul", graph[:-1] + b"\0"),
        ("long-record", b"HSTREAM_FAILURE_CONTEXT " + b"x" * 4096),
        ("longer-record", b"HSTREAM_FAILURE_SCOPE " + graph),
        ("longer-context", b"HSTREAM_FAILURE_CONTEXT " + graph),
    ):
        run(binary, root, name, records() + line + b"\n", success=False)
    # For a launch that had a calibration to make, a log of which the session
    # refused a line is read to its end and answered without a verdict, as it
    # always was. That now holds whatever the refused line's length: the
    # helper's own check refused the log whole when that line was also over
    # the line's bound. So a run that solved and restarted, whose log then
    # holds a graph reply with a NUL in it or with a record's prefix before
    # it, is answered: solved, restarted, no calibration failure, no context.
    for name, line in (
        ("long-nul-pending", long_nul),
        ("longer-record-pending", b"HSTREAM_FAILURE_SCOPE " + graph),
    ):
        result = run(
            binary,
            root,
            name,
            completed + line + b"\n",
            alter=both(launch(True), ended(137)),
        )
        assert result["solve_outcome"] == result["restart_outcome"] == "complete", name
        assert result["applicability"] == "none", name
        assert result["cause_generation"] == 0, name
        assert result["context_record_sha256"] == "", name
        assert result["configuration"] == "Native launch context unavailable", name
    # The bound is the line's own length, without its line end, as it is in
    # the session: a line of exactly 65,536 bytes that ends with a carriage
    # return and a line feed is read. The helper's own check counted the
    # return and refused the log.
    exact = b"HSTREAM_CALIBRATION stage=calibration status=failed message="
    exact += b"x" * (65536 - len(exact))
    result = run(binary, root, "exact-bound-crlf", records() + exact + b"\r\n")
    read = (result["solve_outcome"], result["applicability"])
    assert read == ("failed", "calibration"), ("exact-bound-crlf", read)
    run(
        binary, root, "large-log", records() + b"x\n" * (8 * 1024 * 1024), success=False
    )

    def symlink(directory, path):
        path.rename(directory / "other.log")
        path.symlink_to("other.log")

    def fifo(_directory, path):
        path.unlink()
        os.mkfifo(path)

    run(binary, root, "symlink", log, prepare=symlink, success=False)
    run(binary, root, "fifo", log, prepare=fifo, success=False)
    run(
        binary,
        root,
        "modified",
        log,
        prepare=lambda _directory, path: path.write_bytes(b"changed"),
        success=False,
    )
    print("Actual CPU failure diagnosis adapter passed")


if __name__ == "__main__":
    executable = Path(sys.argv[1]).resolve()
    if len(sys.argv) > 2:
        evidence_root = Path(sys.argv[2]).resolve()
        evidence_root.mkdir(parents=True, exist_ok=False)
        test(executable, evidence_root)
    else:
        with tempfile.TemporaryDirectory(
            prefix="hstream-failure-diagnosis-"
        ) as temporary:
            test(executable, Path(temporary))
