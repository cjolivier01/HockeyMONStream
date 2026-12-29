#!/usr/bin/env python3
"""The archive comparer (ArchivePairs.py) on clips ffmpeg makes.

    ArchivePairsTest.py CLIP_PROBE

Each case is two directories of small clips under the names a launch gives its archives, and the comparer run
on them as a launch's are compared: its status, the line of each thing it compares, what a caller's floor and
bound accept, and what is no comparison: a directory or a file against itself, and what the caller asked for
that neither side holds. The clips are H.264 with AAC, every picture a key picture at one quantizer, so that a clip
changed in one picture or one stream differs from its original in that and in nothing else. No GPU, no game.
docs/gpu-backend-one-application-plan.md, unit 26.
"""
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

from ArchivePairs import archives, held, Unreadable

FFMPEG = os.environ.get("HSTREAM_TEST_FFMPEG", "/usr/bin/ffmpeg")
checks = 0
failures = []


def expect(condition, message):
    global checks
    checks += 1
    if not condition:
        failures.append(message)
        print("FAILED: " + message, file=sys.stderr)


def clip(path, pictures=8, size="384x192", tone=440, sound="0.32", filters=None, options=(), primaries="bt709"):
    """One clip: `pictures` pictures of a test pattern at 25 a second, and a tone of `sound` seconds."""
    path.parent.mkdir(parents=True, exist_ok=True)
    arguments = [FFMPEG, "-nostdin", "-v", "error", "-y", "-f", "lavfi", "-i", "testsrc2=s=%s:r=25:d=2" % size]
    if sound:
        arguments += ["-f", "lavfi", "-i", "sine=f=%d:r=48000:d=%s" % (tone, sound)]
    arguments += ["-map", "0:v"]
    if filters:
        arguments += ["-vf", filters]
    # The stream's colour is written into its headers after the encoder, so that every FFmpeg says the same of
    # it: 8 leaves an output's primaries and transfer unknown where 6 wrote the options' values.
    tags = "h264_metadata=colour_primaries=%d:transfer_characteristics=1:matrix_coefficients=1" % {
        "bt709": 1, "bt2020": 9}[primaries]
    arguments += ["-frames:v", str(pictures), "-c:v", "libx264", "-preset", "ultrafast", "-qp", "20", "-g", "1",
                  "-bf", "0", "-pix_fmt", "yuv420p", "-color_range", "tv", "-colorspace", "bt709",
                  "-color_primaries", primaries, "-color_trc", "bt709", "-bsf:v", tags]
    arguments += list(options)
    if sound:
        arguments += ["-map", "1:a", "-ac", "2", "-c:a", "aac", "-b:a", "96k"]
    # MP4 whatever the name ends in, as the archives are.
    subprocess.run(arguments + ["-f", "mp4", str(path)], stdin=subprocess.DEVNULL, check=True, timeout=120)
    return path


class Comparison:
    def __init__(self, tool, probe, a, b, *options):
        command = [sys.executable, "-B", str(tool), "--probe", str(probe)] + list(options) + [str(a), str(b)]
        done = subprocess.run(command, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                              text=True, timeout=600)
        self.status, self.lines, self.error = done.returncode, done.stdout.splitlines(), done.stderr.strip()

    def line(self, start):
        """The one line that begins so; nothing where there is none or more than one."""
        found = [line for line in self.lines if line.startswith(start)]
        return found[0] if len(found) == 1 else ""

    def differs(self):
        return [line for line in self.lines if line.startswith("DIFFERS ")]

    def said(self):
        return "status %d: %s | %s" % (self.status, " / ".join(self.lines), self.error)


def main():
    probe = Path(sys.argv[1]).resolve()
    tool = Path(__file__).resolve().parent / "ArchivePairs.py"
    with tempfile.TemporaryDirectory(prefix="archive-pairs-") as scratch:
        scratch = Path(scratch)
        # The kinds asked for are the 4K copy alone where a case names no others.
        compare = lambda a, b, *options, kinds="program-4k": Comparison(
            tool, probe, scratch / a, scratch / b, "--kinds", kinds, *options)
        original = clip(scratch / "clips" / "original.mp4")

        def pair(name, kind="program_4k_output", other=None, **changed):
            """Two directories: the original as A's archive, and as B's the original or a clip changed so."""
            a, b = scratch / (name + "-a"), scratch / (name + "-b")
            a.mkdir()
            b.mkdir()
            shutil.copyfile(original, a / (kind + "-with-audio.mkv"))
            if other is not None:
                shutil.copyfile(other, b / (kind + ".mp4"))
            elif changed:
                clip(b / (kind + ".mp4"), **changed)
            else:
                shutil.copyfile(original, b / (kind + ".mp4"))
            return name + "-a", name + "-b"

        # Two directories with the same archive, under two endings.
        same = compare(*pair("same"))
        expect(same.status == 0 and same.lines[-1:] == ["equal"] and not same.differs() and not same.error,
               "the same archive twice is equal: " + same.said())
        expect(same.line("kinds: ") == "kinds: program-4k in both", "the kinds are said: " + same.said())
        for what in ("container", "video", "sound", "track"):
            expect(same.line("program-4k %s: " % what) == "program-4k %s: equal" % what, what + ": " + same.said())
        expect(same.line("program-4k rules in A: ") == "program-4k rules in A: hold"
               and same.line("program-4k rules in B: ") == "program-4k rules in B: hold",
               "a clip of ffmpeg's keeps the rules: " + same.said())
        expect(same.line("program-4k times: ") == "program-4k times: 8 pictures, each at the same time",
               "the times: " + same.said())
        expect(same.line("program-4k pictures: ") == "program-4k pictures: 8 of 8 decode to the same picture",
               "the pictures: " + same.said())
        samples = re.fullmatch(r"program-4k sound samples: (\d+) samples, each the same",
                               same.line("program-4k sound samples: "))
        expect(samples is not None and abs(int(samples.group(1)) - 30720) <= 2 * 2048,
               "the sound is 0.32 s of two channels at 48 kHz to within an AAC frame at each end: " + same.said())
        stated = same.line("program-4k stated: ")
        expect(re.fullmatch(r"program-4k stated: A (\d+) bytes, pictures \d+ kbit/s, sound \d+ kbit/s; B \1 bytes, "
                            r"pictures \d+ kbit/s, sound \d+ kbit/s; the encoded pictures are the same bytes; "
                            r"the encoded sound is the same bytes", stated) is not None,
               "what is stated and not compared: " + same.said())

        # Each kind by its name, three of them at once.
        (scratch / "three-a").mkdir()
        (scratch / "three-b").mkdir()
        for name in ("program_8k_output", "program_4k_output", "program_mobile_output"):
            shutil.copyfile(original, scratch / "three-a" / (name + "-with-audio.mkv"))
            shutil.copyfile(original, scratch / "three-b" / ("game-" + name + "-with-audio-3.mp4"))
        three = compare("three-a", "three-b", kinds="program-mobile,program,program-4k")
        expect(three.status == 0 and three.line("kinds: ") == "kinds: program, program-4k, program-mobile in both"
               and len([line for line in three.lines if line.endswith(" pictures: 8 of 8 decode to the same picture")])
               == 3, "three kinds, each compared: " + three.said())
        # A kind only one directory has.
        shutil.copyfile(original, scratch / "three-b" / "stitched_output.mp4")
        os.remove(scratch / "three-b" / "game-program_mobile_output-with-audio-3.mp4")
        # A kind that was not asked for is no comparison, whichever directory holds it.
        refused_kind = compare("three-a", "three-b", kinds="program,program-4k,program-mobile")
        expect(refused_kind.status == 2 and not refused_kind.lines and refused_kind.error == "ArchivePairs: %s holds "
               "the stitched archive, which was not asked for (--kinds program,program-4k,program-mobile)"
               % (scratch / "three-b"), "a kind that was not asked for: " + refused_kind.said())
        refused_kind = compare("three-a", "three-b", kinds="program,program-4k,stitched")
        expect(refused_kind.status == 2 and not refused_kind.lines and refused_kind.error == "ArchivePairs: %s holds "
               "the program-mobile archive, which was not asked for (--kinds program,program-4k,stitched)"
               % (scratch / "three-a"), "a kind that was not asked for, in A: " + refused_kind.said())
        kinds = compare("three-a", "three-b", kinds="program,program-4k,program-mobile,stitched")
        expect(kinds.status == 1 and kinds.differs() == [
            "DIFFERS kinds: only A has program-mobile; only B has stitched"] and kinds.lines[-1] == "1 differences"
            and kinds.line("program pictures: ") and kinds.line("program-4k pictures: "),
            "a kind one directory lacks is a difference, and the others are compared: " + kinds.said())
        expect(kinds.lines[0] == "kinds: program, program-4k in both", "and the kinds compared are said first: "
               + kinds.said())
        # A kind that was asked for and neither holds: no comparison, where it was equal in the rest.
        neither = compare("same-a", "same-b", kinds="program-4k,stitched")
        expect(neither.status == 2 and not neither.lines and neither.error == "ArchivePairs: neither %s nor %s "
               "holds the stitched archive, which was asked for" % (scratch / "same-a", scratch / "same-b"),
               "a kind neither directory holds: " + neither.said())
        # The kinds as they are named: one that is no kind, one named twice, none.
        for named in ("program-4k,sound", "program-4k,program-4k", ""):
            run = compare("same-a", "same-b", kinds=named)
            expect(run.status == 2 and not run.lines and run.error == "ArchivePairs: --kinds names %s: it names one "
                   "or more of program, program-4k, program-mobile, stitched, each once" % (named or "nothing"),
                   "kinds named %r: %s" % (named, run.said()))

        # A directory against itself, by its name, by another name that leads to it, and by a name of its own
        # with the same file in it: each was equal, and is no comparison.
        itself = compare("same-a", "same-a")
        expect(itself.status == 2 and not itself.lines and itself.error == "ArchivePairs: A and B are one directory "
               "(%s): a comparison is of two launches' archives" % (scratch / "same-a"),
               "a directory against itself: " + itself.said())
        os.symlink(scratch / "same-a", scratch / "same-link")
        linked = compare("same-link", "same-a")
        expect(linked.status == 2 and not linked.lines and linked.error.startswith(
            "ArchivePairs: A and B are one directory ("), "a directory against a link to it: " + linked.said())
        for name, make in (("hard", os.link), ("soft", os.symlink)):
            (scratch / (name + "-b")).mkdir()
            make(scratch / "same-a" / "program_4k_output-with-audio.mkv",
                 scratch / (name + "-b") / "program_4k_output.mp4")
            one = compare("same-a", name + "-b")
            expect(one.status == 2 and not one.lines and one.error == "ArchivePairs: A's and B's program-4k archive "
                   "are one file (%s and %s)" % (scratch / "same-a" / "program_4k_output-with-audio.mkv",
                                                 scratch / (name + "-b") / "program_4k_output.mp4"),
                   "one file under two directories, by a %s link: %s" % (name, one.said()))

        # One picture changed: that picture alone decodes to another, and it is measured.
        marked = "drawbox=enable='eq(n,5)':x=40:y=40:w=120:h=60:color=white:t=fill"
        picture = compare(*pair("picture", filters=marked))
        found = re.fullmatch(r"DIFFERS program-4k pictures: 7 of 8 decode to the same picture; the others measure at "
                             r"least (\d+\.\d\d) dB \(picture 5\), \1 dB in the middle", "".join(picture.differs()))
        expect(picture.status == 1 and found is not None and 5 < float(found.group(1)) < 40
               and picture.line("program-4k times: ").endswith("each at the same time")
               and picture.line("program-4k sound samples: ").endswith("each the same")
               and picture.line("program-4k stated: ").endswith(
                   "the encoded pictures are other bytes; the encoded sound is the same bytes"),
               "one picture changed is one difference, with its place and its measure: " + picture.said())
        # A floor the caller states: under the measure it accepts, over it it does not.
        level = float(found.group(1)) if found else 20.0
        under = compare("picture-a", "picture-b", "--pictures-at-least", "%.2f" % (level - 1))
        expect(under.status == 0 and under.lines[-1] == "equal" and under.line("program-4k pictures: ").endswith(
            "; every picture reaches the %.2f dB asked" % (level - 1)),
            "a floor under the measure accepts the pictures and says so: " + under.said())
        over = compare("picture-a", "picture-b", "--pictures-at-least", "%.2f" % (level + 1))
        expect(over.status == 1 and len(over.differs()) == 1, "a floor over the measure does not: " + over.said())

        # A picture fewer.
        fewer = compare(*pair("fewer", pictures=7))
        expect(fewer.status == 1 and "frames A=8 B=7" in fewer.line("DIFFERS program-4k track: ")
               and fewer.line("DIFFERS program-4k times: ")
               == "DIFFERS program-4k times: A has 8 pictures and B 7; of the first 7, 0 are at another time"
               and fewer.line("DIFFERS program-4k pictures: ") == "DIFFERS program-4k pictures: A decodes 8 pictures "
               "and B 7; of the first 7, 7 of 7 decode to the same picture",
               "a picture fewer: the count, the times and the pictures say it: " + fewer.said())
        # ffmpeg ends the clip's sound with its last picture, so its rules hold; the sound's length is said.
        expect(fewer.line("program-4k rules in B: ").endswith(": hold") and re.match(
            r"DIFFERS program-4k sound samples: A decodes 30720 samples and B (\d+); of the first \1, \d+ of \1 "
            r"samples differ, by \d+ of 32768 at most", fewer.line("DIFFERS program-4k sound samples: ")) is not None,
            "its sound ends with its last picture: " + fewer.said())
        # A floor accepts no count.
        expect(compare("fewer-a", "fewer-b", "--pictures-at-least", "1").line("DIFFERS program-4k pictures: ") != "",
               "a floor accepts no picture that is missing")

        # Another size: a difference of its own, and the pictures are measured at A's size.
        size = compare(*pair("size", size="192x96"))
        expect(size.status == 1 and "width A=384 B=192; height A=192 B=96" in size.line("DIFFERS program-4k video: ")
               and re.fullmatch(r"DIFFERS program-4k pictures: 0 of 8 decode to the same picture; the others measure "
                                r"at least \d+\.\d\d dB \(picture \d\), \d+\.\d\d dB in the middle; B's pictures "
                                r"were scaled to A's size first", size.line("DIFFERS program-4k pictures: "))
               is not None, "another size: " + size.said())

        # Another tone: the samples differ, and nothing of the pictures.
        tone = compare(*pair("tone", tone=880))
        found = re.fullmatch(r"DIFFERS program-4k sound samples: (\d+) of (\d+) samples differ, by (\d+) of 32768 "
                             r"at most", "".join(tone.differs()))
        expect(tone.status == 1 and found is not None and int(found.group(1)) > int(found.group(2)) // 2
               and tone.line("program-4k pictures: ").endswith("8 of 8 decode to the same picture")
               and tone.line("program-4k stated: ").endswith(
                   "the encoded pictures are the same bytes; the encoded sound is other bytes"),
               "another tone is one difference, of the samples: " + tone.said())
        most = int(found.group(3)) if found else 0
        within = compare("tone-a", "tone-b", "--sound-within", str(most))
        expect(within.status == 0 and within.line("program-4k sound samples: ").endswith(
            "; within the %d asked" % most), "a bound at the largest difference accepts the sound: " + within.said())
        expect(compare("tone-a", "tone-b", "--sound-within", str(most - 1)).status == 1,
               "a bound one level under it does not")

        # A shorter sound: the lengths, and the rule.
        short = compare(*pair("short", sound="0.12"))
        expect(short.status == 1 and "audio_end_sample A=" in short.line("DIFFERS program-4k track: ")
               and re.match(r"DIFFERS program-4k sound samples: A decodes \d+ samples and B \d+; of the first \d+, ",
                            short.line("DIFFERS program-4k sound samples: ")) is not None
               and "more than one AAC frame" in short.line("DIFFERS program-4k rules in B: "),
               "a shorter sound: " + short.said())
        expect(compare("short-a", "short-b", "--sound-within", "40000").status == 1,
               "a bound accepts no sample that is missing")

        # A picture off its place.
        moved = compare(*pair("moved", filters="settb=1/1000,setpts='PTS+if(eq(N,3),20,0)'",
                              options=("-fps_mode", "vfr", "-enc_time_base:v", "1:1000")))
        expect(moved.status == 1 and re.fullmatch(
            r"DIFFERS program-4k times: 1 of 8 pictures are at another time, the first of them picture 3: "
            r"A 0\.120000 s, B 0\.140000 s", moved.line("DIFFERS program-4k times: ")) is not None
            and "1 of 8 pictures are more than one tick" in moved.line("DIFFERS program-4k rules in B: ")
            and "the first of them picture 3 at 0.140000 s" in moved.line("DIFFERS program-4k rules in B: ")
            and moved.line("program-4k pictures: ").endswith("8 of 8 decode to the same picture"),
            "a picture 20 ms off its place: " + moved.said())

        # A start that is not zero.
        late = compare(*pair("late", options=("-output_ts_offset", "0.2")))
        expect(late.status == 1 and "the first picture is at 0.200000 s" in late.line(
            "DIFFERS program-4k rules in B: ") and late.line("program-4k rules in A: ").endswith(": hold"),
            "a first picture that is not at zero: " + late.said())

        # A colour tag: said of the stream, where the pictures decode the same.
        tag = compare(*pair("tag", primaries="bt2020"))
        expect(tag.status == 1 and tag.differs() == [
            "DIFFERS program-4k video: color_primaries A=bt709 B=bt2020"], "a colour tag: " + tag.said())

        # Without sound: both, and one.
        silent = clip(scratch / "clips" / "silent.mp4", sound=None)
        for name in ("silent-a", "silent-b"):
            (scratch / name).mkdir()
            shutil.copyfile(silent, scratch / name / "stitched_output.mp4")
        quiet = compare("silent-a", "silent-b", "--no-sound", kinds="stitched")
        expect(quiet.status == 0 and quiet.line("stitched sound: ") == "stitched sound: neither has any"
               and not quiet.line("stitched sound samples: ") and quiet.line("stitched stated: ").endswith(
                   "the encoded pictures are the same bytes"), "two archives without sound: " + quiet.said())
        # Sound that was asked for and neither has is no comparison; nor is sound where none was asked for.
        asked = compare("silent-a", "silent-b", kinds="stitched")
        expect(asked.status == 2 and not asked.lines and asked.error == "ArchivePairs: neither A's nor B's stitched "
               "archive has sound, which was asked for: --no-sound compares archives that carry none",
               "two archives without sound where sound was asked for: " + asked.said())
        loud = compare("same-a", "same-b", "--no-sound")
        expect(loud.status == 2 and not loud.lines and loud.error == "ArchivePairs: A's program-4k archive has "
               "sound, and the comparison was asked for archives that carry none (--no-sound)",
               "two archives with sound where none was asked for: " + loud.said())
        one = compare(*pair("one", kind="stitched_output", other=silent), kinds="stitched")
        expect(one.status == 1 and one.line("DIFFERS stitched sound: ") == "DIFFERS stitched sound: only A has sound"
               and "streams A=video audio B=video" in one.line("DIFFERS stitched container: "),
               "sound in one of two: " + one.said())

        # The numbers, written beside the lines.
        numbers = scratch / "numbers.json"
        written = compare("picture-a", "picture-b", "--json", str(numbers))
        read = json.loads(numbers.read_text())
        kind = read["kinds"]["program-4k"]
        expect(read["kinds_asked"] == ["program-4k"] and read["sound_asked"] is True, "what was asked for is "
               "written with the numbers: " + json.dumps(read)[:200])
        expect(written.status == 1 and read["differences"] == written.differs() and read["lines"] == written.lines[:-1]
               and kind["pictures_the_same"] == 7 and kind["psnr"][:5] == [None] * 5 and kind["psnr"][5] is not None
               and abs(kind["psnr"][5] - level) < 0.01 and kind["psnr_least"] == kind["psnr"][5]
               and kind["samples_apart"] == 0 and kind["encoded_sound_the_same"]
               and not kind["encoded_pictures_the_same"] and kind["rules_a"] == [] and kind["times_apart"] == 0
               and kind["pictures_a"] == 8,
               "the numbers: " + json.dumps(read)[:600])

        # What cannot be compared ends with status 2 and one line, and compares nothing.
        def refused(name, words, *options, b=None):
            run = compare(name, b or "same-b", *options)
            expect(run.status == 2 and not run.lines and run.error.startswith("ArchivePairs: ")
                   and words in run.error and "\n" not in run.error, name + ": " + run.said())

        (scratch / "empty").mkdir()
        refused("empty", "holds no archive")
        refused("same-a", "holds no archive", b="empty")
        refused("missing", "is not a directory")
        refused("clips", "has no archive's name (program_8k_output, program_4k_output, program_mobile_output, "
                "stitched_output)")
        (scratch / "twice").mkdir()
        shutil.copyfile(original, scratch / "twice" / "program_4k_output.mp4")
        shutil.copyfile(original, scratch / "twice" / "program_4k_output-with-audio.mkv")
        refused("twice", "are both the program-4k archive")
        (scratch / "text").mkdir()
        (scratch / "text" / "program_4k_output.mp4").write_text("no archive\n")
        refused("text", "ffprobe exits ")
        run = Comparison(tool, scratch / "no-probe", scratch / "same-a", scratch / "same-b", "--kinds", "program-4k")
        expect(run.status == 2 and not run.lines and run.error.startswith("ArchivePairs: "),
               "a probe that is not there: " + run.said())

        # The kinds by name: a published name, an ending in capitals, and what is no archive is passed over.
        (scratch / "names").mkdir()
        for name in ("game-program_8k_output-with-audio-2.MP4", "program_mobile_output.mkv", "notes.txt",
                     "stitched_output.log"):
            (scratch / "names" / name).write_text("")
        (scratch / "names" / "program_4k_output.mp4").mkdir()
        expect({kind: path.name for kind, path in archives(scratch / "names").items()} == {
            "program": "game-program_8k_output-with-audio-2.MP4", "program-mobile": "program_mobile_output.mkv"},
            "the kinds a directory holds, by name")
        try:
            archives(scratch / "names" / "notes.txt")
            expect(False, "a file is no directory")
        except Unreadable:
            expect(True, "")

        # What was asked for of a kind and neither archive holds, on readings: a picture, and the sound.
        def absent(a, b, sound):
            try:
                held("program", a, b, sound)
                return ""
            except Unreadable as error:
                return str(error)

        empty, silent_one, whole = ({"pictures": [], "sound": None}, {"pictures": ["a"], "sound": None},
                                    {"pictures": ["a"], "sound": {"codec_name": "aac"}})
        expect(absent(empty, empty, False) == "neither A's nor B's program archive holds a picture",
               "two archives without a picture: " + absent(empty, empty, False))
        expect(absent(whole, empty, True) == "" and absent(empty, whole, True) == "" and absent(whole, whole, True) == ""
               and absent(silent_one, silent_one, False) == "" and absent(whole, silent_one, True) == "",
               "what one of the two holds is the comparison's to say")
        expect(absent(silent_one, whole, False) == "B's program archive has sound, and the comparison was asked for "
               "archives that carry none (--no-sound)", "sound in B where none was asked for")

    print("%d checks, %d failed" % (checks, len(failures)))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
