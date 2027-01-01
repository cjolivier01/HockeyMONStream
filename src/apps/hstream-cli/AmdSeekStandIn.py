#!/usr/bin/env python3
"""A stand-in for a program that plays Program and seeks: no GPU and no recording.

It is told what to be in SEEK_STAND_IN, as JSON: the recording (its rate, where its first pair lies, how many
pairs it has), how long a pair takes, whether it plays in the AMD launcher's role or in the one application's,
and one fault or none. It reads the command line a seek case launches a program with (AmdSeekCases.py), plays
pairs, and answers the commands in its input as the program of its role answers them.

The launcher's role: a seek is served between two pairs, after the pairs under way have come out; its answer
names the place of the first pair found and comes before that pair; a time limit counts the pairs of every run
of pairs and a clip ends at its last place; commands in the input at the launch are served before the first
pair; a pause sent behind a seek is taken; and a run that a seek put where no pair is ends before it reads its
next command.

The application's role: the input is read once the first pairs have come, or, where the stand-in is told so,
before them; a seek read before the first pair is carried out, and a jump read there is refused, for a run
with no position yet; the pairs under way are dropped; the new place's first pair comes a moment after the
seek is said to be published, and the input is read meanwhile; the answer names the place asked for, moved to
the last place a seek can go to, and comes eight pairs into the new place; until it has answered, a second
seek and a pause of the process are refused, and a seek while the process is paused is refused with a line
that says why; and after a seek the run ends where its position reaches its limit or its clip's end.

Either role: a launch whose start has no pair (the recording's end, the time behind its last pair, a place
past the end) plays nothing and says why in its program's words, with its program's status. A stitched
playback reads its input from the start. One that is stopped before its first pair plays no pair in the
launcher's role and its first pair in the application's, and says its last record with its program's own
word beside it. A Program launch that is stopped before its first pair is cancelled in the launcher's role,
with its line and status 130. A stop behind a seek shows one pair of the new place in the launcher's role,
which looks at the new place before it reads on; the application answers the seek as stopped and shows the
new place's first pair.

The application stops its sources some time behind the stop it reads, and the pairs that come out until then
are played: its first, and as many more as there are. `stop_pairs` is how many pairs of the new place the
stand-in shows behind a stop that came with a seek, and `first_pairs` how many pairs a stitched playback
shows that is stopped before its first: one each, unless the stand-in is told another number.

A launch that finds STAND_IN_READ_IN_STEP=1 in its environment is read in step (AmdSeekCases.py, play): its
input says how many of its lines its case has read (`#read N`), and the run stands behind each line it says
until that line is read, so a command finds the run where the line that asked for it left it. With the fault
`out_of_step` it takes no such word: it plays on, and its run is over before it takes a line of its input.
Where it is told a file (`input`), it keeps there what it found in its environment and every line of its input.

A fault makes it do one thing wrong: amd_seek_case_test names, beside each, the case that has to refuse it.
"""

from decimal import Decimal
from fractions import Fraction
import json
import math
import os
from pathlib import Path
import queue
import signal
import subprocess
import sys
import threading
import time


IN_STEP = "STAND_IN_READ_IN_STEP"
# Whether the launch is read in step, the lines it has said, how many of them its case has read, and whether
# its input has ended.
STEP = dict(on=False, said=0, read=0, closed=False)


def stand(text):
    """In a launch that is read in step, the run stands behind what it has just said until its case has read
    it, and has sent what it made the case send."""
    STEP["said"] += text.count("\n") + 1
    while STEP["on"] and STEP["read"] < STEP["said"] and not STEP["closed"]:
        time.sleep(0.0002)


def say(line):
    sys.stdout.write(line + "\n")
    sys.stdout.flush()
    stand(line)


def complain(line):
    sys.stderr.write(line + "\n")
    sys.stderr.flush()
    stand(line)


def main():
    told = json.loads(os.environ["SEEK_STAND_IN"])
    application, fault = told["application"], told.get("fault")
    STEP["on"] = os.environ.get(IN_STEP) == "1" and fault != "out_of_step"
    heard = open(told["input"], "a") if told.get("input") else None
    if heard:
        heard.write("%s=%s\n" % (IN_STEP, os.environ.get(IN_STEP, "")))
        heard.flush()
    rate = Fraction(*told["rate"])
    period = Fraction(10**9) / rate
    phase, length, pace = told["phase_ns"], told["pairs"], told["pace"]

    # The command line.
    arguments = sys.argv[1:]
    game = arguments[arguments.index("-g") + 1]
    options, start, limit, clip, sinks = {}, None, None, None, ""
    # A stitched playback has no model to make ready: either program reads its input from the start.
    stitched = "--stitching-calibration-only" in arguments
    for word in arguments:
        if word.startswith("--options="):
            for setting in word[len("--options="):].split(","):
                key, _, value = setting.partition("=")
                options[key] = value
        elif word.startswith("--start-time="):
            start = Decimal(word.split("=", 1)[1])
        elif word.startswith("-t="):
            limit = Decimal(word[3:])
        elif word.startswith("--clip-end-time="):
            clip = Decimal(word.split("=", 1)[1])
        elif word.startswith("--enable-sinks="):
            sinks = word.split("=", 1)[1]
    start_ns = int(start * 10**9)
    archive = options.get("video_out.output_video_path") if "ENCODE" in sinks else None
    recordings = options.get("pipeline.ds-playtracker.private-properties.telemetry-db-dir")
    recorded_as = options.get("pipeline.ds-playtracker.private-properties.telemetry-game-id")
    root = Path(os.environ["HM_GAME_DIR"]) / game
    claim = root / "_hockeymon" / "game-operation.yaml"
    claim.write_text("claimed\n")

    def pair_at(index):
        """The time of the recording's pair of this number."""
        return int(phase + index * period)

    def first_at(moment):
        """The number of the first pair at or after a time of the recording."""
        return max(0, math.ceil(Fraction(moment - phase) / period))

    # The run's horizon, from its start: the recording's end, the limit's, the clip's.
    horizon = int(phase + length * period) - start_ns
    limit_ns = None if limit is None else int(limit * 10**9)
    clip_ns = None if clip is None else int((clip - start) * 10**9)
    for bound in (limit_ns, clip_ns):
        if bound is not None:
            horizon = min(horizon, bound)
    count = None if limit is None else math.ceil(Fraction(limit) * rate)
    clip_count = None if clip is None else math.ceil(Fraction(clip - start) * rate)

    commands = queue.Queue()

    def read():
        for line in sys.stdin:
            line = line.rstrip("\n")
            if heard:
                heard.write(line + "\n")
                heard.flush()
            if line.startswith("#read "):
                # How many of the run's lines its case has read: the word of a launch that is read in step.
                STEP["read"] = int(line.split()[1])
            else:
                commands.put(line)
        STEP["closed"] = True
        commands.put(None)

    threading.Thread(target=read, daemon=True).start()

    def ended(status):
        if fault != "claim_left":
            claim.unlink(missing_ok=True)
        if fault == "leaves_a_process":
            subprocess.Popen(["sleep", "30"], stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                             stderr=subprocess.DEVNULL)
        try:
            sys.stdout.flush()
        except RuntimeError:
            # A termination's handler ends the run here, and it can come while the run is inside the
            # stream's own write: the interpreter lets no second call in, and what that write held goes
            # with the run. The run still ends with the termination's status.
            pass
        os._exit(status)

    signal.signal(signal.SIGTERM, lambda *_: ended(143))

    # A start where the recording has no pair: past its end, at its end, or behind its last pair. Nothing
    # plays. The launcher refuses the start by name; the application's source fails with the same words.
    end_ns = int(phase + length * period)
    no_pair = ("Seek exceeds the synchronized video duration" if start_ns > end_ns
               else "The requested start has no complete stereo frame" if first_at(start_ns) >= length else None)
    if no_pair:
        if fault == "start_stands_still":
            # A source that queued an end which never left it: nothing more is said, and nothing ends.
            time.sleep(600)
        status = 13 if application else 1
        words = ("ERROR from multi_src_bin: " + no_pair) if application else "hstream-cli: %s: %s" % (
            "OUT_OF_RANGE" if start_ns > end_ns else "FAILED_PRECONDITION", no_pair)
        if fault == "start_ends_clean":
            say("HSTREAM_AMD_COMPLETE frames=0 track-observations=0")
            ended(0)
        if fault == "start_plays":
            say("HSTREAM_AMD_FRAME sequence=0 time-ns=%d" % pair_at(length - 1))
        if fault == "start_other_words":
            words = words.replace("no complete stereo frame", "no pair").replace("exceeds", "is past")
        say(words)
        if application:
            say("INTERNAL: App run failed")
        ended(0 if fault == "start_other_status" else status)

    # The run: the next pair's number, the run's first pair's, the count in this run of pairs and in all, how
    # many seeks were carried out, the last generation, and whether the process's pause stands.
    state = dict(next=first_at(start_ns), sequence=0, total=0, sought=0, generation=0, paused=False, last=None,
                 look_first=False, busy=0, quit=False, late_answer=None, fresh=False, answer_in=0)
    first = state["next"] + (1 if fault == "first_late" else 0)
    state["next"] = first
    began = time.monotonic()
    said_progress = [began]

    def stands():
        """Where the run stands, from its start: the end of the last pair it delivered."""
        return 0 if state["last"] is None else pair_at(state["last"]) + int(period) - start_ns

    def deliver():
        index = state["next"]
        sequence = state["sequence"]
        if fault == "gap" and state["total"] == 4:
            sequence += 1
            state["sequence"] += 1
        say("HSTREAM_AMD_FRAME sequence=%d time-ns=%d" % (sequence, pair_at(index)))
        state.update(next=index + 1, sequence=state["sequence"] + 1, total=state["total"] + 1, last=index)
        if state["late_answer"]:
            # The application answers a seek behind the new place's first picture, here some pairs into the
            # place, and takes no other seek and no pause until then; a launcher that answers late (a fault)
            # answers behind the first.
            state["answer_in"] -= 1
            if state["answer_in"] <= 0:
                for line in state["late_answer"]:
                    say(line)
                state["late_answer"] = None
                state["busy"] = 0
        if state["fresh"]:
            state["fresh"] = False
            if fault == "old_frame_after_seek":
                # One more record of the place the run left, under the new run's count.
                say("HSTREAM_AMD_FRAME sequence=%d time-ns=%d" % (state["sequence"], pair_at(first)))
                state.update(sequence=state["sequence"] + 1, total=state["total"] + 1)

    def more_to_deliver():
        """Whether the run has a pair to deliver where it stands."""
        index = state["next"]
        if index >= length:
            return False
        past = 5 if fault == "limit_ignored" and state["sought"] else 0
        if application and state["sought"]:
            # By its position: the run ends once a pair's end has reached its bound.
            late = 2 * 10**9 if fault == "limit_ignored" else 0
            for bound in (limit_ns, clip_ns):
                if bound is not None and state["last"] is not None and stands() >= bound + late:
                    return False
            return True
        if count is not None and state["total"] >= count + past:
            return False
        if clip_count is not None and index - first >= clip_count + (1 if fault == "clip_past" else 0):
            return False
        return True

    def seed(place):
        """What the run says of where the camera comes from at a seek to this time of the recording."""
        if fault == "tracker_silent":
            return []
        lines = []
        versions = []
        for path in root.glob(game + "_telemetry-*.db"):
            version = path.stem.rsplit("-", 1)[-1]
            if version.isdigit():
                versions.append((int(version), path))
        for _, path in sorted(versions, reverse=True):
            recording = json.loads(path.read_text())
            begins = recording["first_ns"]
            ends = begins + recording["samples"] * int(period)
            if begins <= place < ends:
                lines.append("HSTREAM_SEEK_TRACKER source=recording database=%s origin=recorded elapsed_ms=1" % path)
                return lines
            before = "seek precedes recording" if application else "it began after the position"
            if fault == "tracker_wrong_reason":
                before = "it began after the position" if application else "seek precedes recording"
            lines.append("HSTREAM_SEEK_TRACKER skipped=%s reason=%s" % (
                path, before if place < begins else "it holds no sample at the position"))
        lines.append("HSTREAM_SEEK_TRACKER source=last-position")
        return lines

    def refuse(status, generation, reason):
        if fault == "refusal_word":
            reason = "busy"
        say("HSTREAM_SEEK status=%s generation=%d reason=%s" % (status, generation, reason))

    def carry_out(generation, target, reached):
        """The run goes to the first pair at or after `target`, and answers with `reached`."""
        index = first_at(start_ns + target)
        if fault == "lands_early":
            index = max(0, index - 1)
        if fault == "position_off":
            reached += int(period)
        answer = ["HSTREAM_SEEK status=ok generation=%d position_ns=%d" % (generation, reached)]
        if fault == "two_answers":
            answer *= 2
        if fault == "no_answer":
            answer = []
        lines = seed(start_ns + (reached if not application else target))
        if state["late_answer"]:
            # The answer of a seek that was still under way comes before the next one's.
            for line in state["late_answer"]:
                say(line)
            state["late_answer"] = None
        state.update(next=index, sought=state["sought"] + 1, fresh=True, answer_in=1)
        if fault != "count_goes_on":
            state["sequence"] = 0
        if application:
            if fault != "phases_missing":
                say("HSTREAM_SEEK_PHASE phase=sources-stop")
            for line in lines:
                say(line)
            if fault != "phases_missing":
                say("HSTREAM_SEEK_PHASE phase=sources-create")
                say("HSTREAM_SEEK_PHASE phase=sources-ready elapsed_ms=2")
                say("HSTREAM_SEEK_RECREATION status=published generation=%d" % generation)
            # The answer follows the new place's first pairs, with the seek's time before it: nothing
            # orders it against their frame records, and it is several pairs behind the first.
            state["late_answer"] = ["HSTREAM_SEEK_TIMING generation=%d elapsed_ms=3 source_pts_ns=0" % generation] * (
                fault != "phases_missing") + answer
            state["busy"] = 1
            state["answer_in"] = told.get("answer_after", 8)
            # The new place's first pair is a reader's opening away: the input is read meanwhile.
            state["opening"] = time.monotonic() + told.get("opening", 0.15)
            if not more_to_deliver():
                for line in state["late_answer"]:
                    say(line)
                state["late_answer"] = None
                state["busy"] = 0
        else:
            for line in lines:
                say(line)
            if fault == "answer_late":
                state["late_answer"] = answer
            else:
                for line in answer:
                    say(line)
            # The run looks at where the seek put it before it reads its next command.
            state["look_first"] = fault != "stopped_seek_reads_on"

    def seek(position, relative, generation):
        if application:
            if archive or (state["paused"] and fault != "paused_seek_taken"):
                # The application's one word for a run a seek does not move. Its sources say why where the
                # process's pause is the reason, before the answer, on the standard error.
                if not archive:
                    for _ in range(0 if fault == "paused_no_reason" else 2 if fault == "paused_reason_twice" else 1):
                        complain(
                            "A seek is not taken while the process is paused: the cameras are held until it goes on")
                return refuse("rejected", generation, "nonlocal-output-active")
            if state["busy"] and fault != "second_taken":
                return refuse("rejected", generation, "seek-in-progress")
            if recordings:
                refuse("rejected", generation, "telemetry-capture-active")
                if fault != "refused_moves":
                    return None
            if fault == "stale_refused" and generation <= state["generation"]:
                return refuse("failed", generation, "stale-generation")
            state["generation"] = generation
            if state["last"] is None and relative and fault != "jump_at_launch_taken":
                # Read before the first pair: the run has no position yet for a jump to count from. A seek
                # to a place is carried out, and the run's first pair is the new place's.
                return refuse("failed", generation, "position-unavailable")
            target = stands() + position if relative else position
            if limit_ns is not None:
                target = min(target, limit_ns)
            margin = max(10**9, 2 * int(period))
            target = max(0, min(target, max(0, horizon - margin)))
            return carry_out(generation, target, target)
        if (generation <= state["generation"] and fault != "stale_carried") or (
                state["paused"] and fault != "paused_seek_taken"):
            if state["paused"] and fault == "paused_reason_said":
                complain("A seek is not taken while the process is paused: the cameras are held until it goes on")
            return refuse("failed", generation, "playback-paused" if state["paused"] else "stale-generation")
        state["generation"] = generation
        refused = ("local-render-required" if archive else "recording-telemetry" if recordings
                   else "position-out-of-range" if not relative and position > horizon else None)
        if refused:
            refuse("failed", generation, refused)
            if fault != "refused_moves":
                return None
            position = 0
        # The pairs under way come out before the flush.
        if state["last"] is not None and more_to_deliver():
            deliver()
        target = max(0, min(stands() + position, horizon)) if relative else position
        index = first_at(start_ns + target)
        reached = pair_at(index) - start_ns if index < length and target < horizon else horizon
        return carry_out(generation, target, reached)

    def serve(command):
        words = command.split()
        if not words:
            return
        if words[0] in ("@seek", "@seek-relative") and len(words) == 3:
            seek(int(words[1]), words[0] == "@seek-relative", int(words[2]))
        elif words[0] == "@process-pause" and len(words) == 2:
            # The application refuses a pause while a seek is pending; the launcher has answered its seek by
            # the time it reads the pause, and takes it.
            pending = state["busy"] and fault != "pause_behind_taken" if application else (
                fault == "pause_behind_refused" and state["sought"])
            if pending:
                complain("runtime process pause failed: seek still pending")
            else:
                state["paused"] = True
                say("HSTREAM_PROCESS_PAUSE status=prepared generation=%s" % words[1])
        elif words[0] == "@process-resume" and len(words) == 2:
            state["paused"] = False
            say("HSTREAM_PROCESS_PAUSE status=resumed generation=%s" % words[1])
        elif words[0] in ("q", "@quit"):
            state["quit"] = True

    def serve_all():
        while not state["quit"]:
            if state["look_first"]:
                return
            try:
                command = commands.get_nowait()
            except queue.Empty:
                return
            if command is not None:
                serve(command)

    if fault == "error_line":
        say("ERROR from element stand-in: Internal data stream error.")
    if fault == "miopen_error":
        say("MIOpen Error: the kernel cache could not be written")
    # A launch takes a moment, in which what was written to its input at the launch has arrived.
    time.sleep(0.1)
    reads_first = 0 if stitched or not application else told.get("plays_first", 2)
    if fault == "at_launch_late" and not application:
        reads_first = 3
    paused_since = None
    while not state["quit"]:
        # The run looks for its next pair before it reads its input: where there is none, it ends.
        if not more_to_deliver():
            if fault == "pause_taken_at_end":
                state["look_first"] = False
                serve_all()
            break
        if state["total"] >= reads_first and not state["look_first"] and fault != "out_of_step":
            serve_all()
            if state["look_first"]:
                # A seek moved the run: it looks at the new place, and shows a pair of it, before it reads
                # its next command.
                continue
        if state["quit"]:
            break
        if state.get("opening"):
            if time.monotonic() < state["opening"]:
                serve_all()
                time.sleep(pace)
                continue
            state["opening"] = None
        if state["paused"]:
            # A paused run that is told nothing for two seconds ends: a case that has stopped does not hang.
            paused_since = paused_since or time.monotonic()
            if time.monotonic() - paused_since > 2:
                break
            state["look_first"] = False
            time.sleep(pace)
            continue
        paused_since = None
        looked = state["look_first"]
        state["look_first"] = False
        time.sleep(pace)
        deliver()
        if looked and fault == "stopped_seek_two_pairs" and more_to_deliver():
            # One pair more of the new place than the launcher shows before it reads on.
            deliver()
        if time.monotonic() - said_progress[0] >= told.get("interval", 0.05):
            said_progress[0] = time.monotonic()
            say("HSTREAM_PROGRESS processed_ns=%d total_ns=%d remaining_ns=0 eta_ns=0 speed_x=1 fps=1 fps_avg=1 "
                "fraction=0 stage=0 instance=0 instances=1 generation=0" % (
                    stands(), int(phase + length * period) - start_ns))
    if state["quit"] and application and state["late_answer"] is not None:
        # A stop behind a seek that was not answered yet: the application says that its pipeline was
        # stopped, and its new source, which ends no stream before its first pair, hands that pair on, and
        # as many more as come out before the sources are stopped.
        for line in state["late_answer"]:
            if line.startswith("HSTREAM_SEEK_TIMING") or fault == "stopped_seek_answered":
                say(line)
        if fault != "stopped_seek_answered":
            say("HSTREAM_SEEK status=failed generation=%d reason=pipeline-stopped" % state["generation"])
        state["late_answer"] = None
        for shown in range(0 if fault == "stopped_seek_no_pair" else told.get("stop_pairs", 1)):
            if not more_to_deliver():
                break
            if shown == 1 and fault == "stopped_seek_gap":
                # The count of the new place's pairs leaves a number out.
                state["sequence"] += 1
            if shown == 1 and fault == "stopped_seek_skips":
                # A pair of the new place is left out: the next one comes in its count.
                state["next"] += 1
            if shown == 1 and fault == "stopped_seek_disorder":
                # The pair before the new place's first comes behind it.
                state["next"] -= 2
            deliver()
        if fault == "stopped_seek_waits":
            # The stream's end never left the new source: the application gave it its time and went on.
            time.sleep(0.5)
            say("Display-only pipeline did not post EOS before shutdown; stopping without output finalization")
    if state["late_answer"]:
        for line in state["late_answer"]:
            say(line)
    if clip is not None and fault != "no_clip_result":
        say("HSTREAM_CLIP_RESULT reason=end-boundary")
    total = state["total"]
    if state["quit"] and not total and not application and not stitched and fault != "cancel_clean":
        # The launcher's shared graph cancels a Program launch that is stopped before its first pair.
        say("hstream-cli: CANCELLED: Program stopped before its first completed frame")
        ended(130)
    if state["quit"] and not total:
        # Stopped before its first pair. The launcher plays none. The application's source ends no stream
        # before its first pair: it plays one. Either run ends in order.
        if fault in ("quit_no_record", "quit_waits"):
            # A source whose end never left it: the application gave the end its time and went on without.
            time.sleep(0.5)
            say("Display-only pipeline did not post EOS before shutdown; stopping without output finalization")
        if fault == "quit_no_record":
            say("App run successful")
            ended(0)
        if application == (fault != "quit_other_pairs"):
            # The application's pairs until its sources are stopped: its first, or as many as it is told.
            for shown in range(told.get("first_pairs", 1) if application else 1):
                if shown == 2 and fault == "quit_counts_again":
                    # The count of a stopped start's pairs starts again from nought.
                    state["sequence"] = 0
                if more_to_deliver():
                    deliver()
            total = state["total"]
        if not application and fault != "quit_other_word":
            say("HSTREAM_CALIBRATION stage=playback-restart status=failed message=Playback did not start")
    if application and fault != "quit_other_word":
        say("App run successful")
    say("HSTREAM_AMD_COMPLETE frames=%d track-observations=0" % (total - (1 if fault == "wrong_last_record" else 0)))
    if recordings:
        Path(recordings).mkdir(parents=True, exist_ok=True)
        Path(recordings, recorded_as + "_telemetry-1.db").write_text(json.dumps(dict(
            complete=0 if fault == "recording_incomplete" else 1, outcome="end-of-stream",
            samples=total - (1 if fault == "recording_short" else 0), first_ns=pair_at(first))))
    if archive:
        Path(archive).write_text(json.dumps(dict(frames=total - (1 if fault == "archive_short" else 0))))
    ended(3 if fault == "status" else 0)


if __name__ == "__main__":
    main()
