#!/usr/bin/env python3
"""The archives two launches of one command wrote, compared kind by kind.

    ArchivePairs.py --probe CLIP_PROBE --kinds KIND[,KIND...] [--no-sound] [--pictures-at-least DB]
                    [--sound-within LEVELS] [--json FILE] A B

A and B are directories, each with the archives of one launch under the names a launch gives them: the Program
archive (`program_8k_output`), the 4K copy (`program_4k_output`), the mobile copy (`program_mobile_output`) and
the stitched archive (`stitched_output`), as MP4 whatever the name ends in. The one application's archives on
AMD are compared with the AMD launcher's this way, and first the launcher's with its own of a second run
(docs/gpu-backend-one-application-plan.md, unit 26).

The caller names what its launches wrote: the archives by kind (`--kinds`, of `program`, `program-4k`,
`program-mobile` and `stitched`), and that they carry no sound where they carry none (`--no-sound`). What is
compared is what was asked for, and nothing is equal by being absent from both: a kind that was asked for and
neither directory holds, a kind a directory holds that was not asked for, an archive neither side has a picture
of, and sound that neither has where it was asked for, or that one has where it was asked without, are each no
comparison. Nor are A and B that are one directory, or a kind's two archives that are one file, by where the
names lead or by the file's identity: a file is equal to itself. The first line says which kinds were compared.

What is compared, for each kind both directories hold:

- what the container says of the two streams, read with ffprobe: the codec, its profile and level, the pixel
  format, the size, the colour tags, the rate, the time base and the tag; of the sound its codec, profile, rate
  and channels;
- what the product's own readers say, through CLIP_PROBE (//src/libs/media:clip_probe, which reads the header
  with media/Mp4VideoTrack and decodes the sound with the audio reader): the picture count, the track's start
  and length, the sound's first and last sample;
- the rules an archive answers by itself (docs/gpu-backend-parity-design.md, the archive comparison's row): the
  first picture at zero, picture n within one tick of the container of n divided by the rate, the sound as long
  as the video to within one AAC frame, and the sound starting within one AAC frame of the video;
- every picture's time, exactly;
- the pictures, decoded: how many decode to the same picture, and for the others the PSNR of each against the
  picture at the same place;
- the sound, decoded to 16 bits: its length, how many samples differ and by how much at most.

It also states, without comparing them, each file's size, the bit rate of each stream and whether the encoded
pictures and the encoded sound are the same bytes.

The comparison has no tolerance of its own: whatever differs is a line that begins `DIFFERS`, and the status is
1. A caller that has seen what two runs of one program differ by can state a floor for the pictures
(`--pictures-at-least`, the PSNR in dB every picture has to reach) and a bound for the sound (`--sound-within`,
in 16-bit levels); what stays inside them is then said and not counted. Status 0 is equal, 1 is different, 2 is
no comparison, with one line that says why: a directory or a file that cannot be read, or one of the cases above.

Where two archives of a kind differ in size, B's pictures are scaled to A's before they are measured, and the
line says so; the sizes are a difference of their own.
"""
import argparse
import json
import os
import statistics
import subprocess
import sys
from array import array
from fractions import Fraction
from pathlib import Path

# The archives by the names a launch gives them.
KINDS = (("program", "program_8k_output"), ("program-4k", "program_4k_output"),
         ("program-mobile", "program_mobile_output"), ("stitched", "stitched_output"))
SUFFIXES = (".mp4", ".mkv")
# An AAC frame, in samples.
AAC_FRAME = 1024

CONTAINER = ("format_name", "streams")
VIDEO = ("codec_name", "profile", "level", "pix_fmt", "width", "height", "color_range", "color_space",
         "color_transfer", "color_primaries", "chroma_location", "r_frame_rate", "avg_frame_rate", "time_base",
         "codec_tag_string")
SOUND = ("codec_name", "profile", "sample_fmt", "sample_rate", "channels", "channel_layout", "time_base",
         "codec_tag_string")
TRACK = ("codec", "width", "height", "fps_n", "fps_d", "frames", "video_start_ns", "video_duration_ns",
         "constant_rate", "audio_rate", "audio_channels", "audio_first_sample", "audio_end_sample", "audio_frames")


class Unreadable(Exception):
    """A directory or a file that cannot be read as the comparison asks: there is then no comparison."""


def tool(arguments, text=True, timeout=1800):
    """What a reading tool prints. A tool that fails or does not end is a file that cannot be read."""
    try:
        done = subprocess.run([str(word) for word in arguments], stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                              stderr=subprocess.PIPE, timeout=timeout)
    except (OSError, subprocess.TimeoutExpired) as error:
        raise Unreadable("%s: %s" % (arguments[0], error))
    if done.returncode != 0:
        said = done.stderr.decode(errors="replace").strip().splitlines()
        raise Unreadable("%s exits %d for %s: %s" % (arguments[0], done.returncode, arguments[-1],
                                                     said[-1] if said else "it says nothing"))
    return done.stdout.decode(errors="replace") if text else done.stdout


def archives(directory):
    """The archives a directory holds, by kind. A file with an archive's ending and no archive's name is
    refused, and so is a second file of a kind: either would make the comparison one of other files."""
    directory = Path(directory)
    if not directory.is_dir():
        raise Unreadable("%s is not a directory" % directory)
    found = {}
    for path in sorted(directory.iterdir()):
        if not path.is_file() or path.suffix.lower() not in SUFFIXES:
            continue
        kind = next((kind for kind, name in KINDS if name in path.name), None)
        if kind is None:
            raise Unreadable("%s has no archive's name (%s)" % (path, ", ".join(name for _, name in KINDS)))
        if kind in found:
            raise Unreadable("%s and %s are both the %s archive" % (found[kind], path, kind))
        found[kind] = path
    if not found:
        raise Unreadable("%s holds no archive" % directory)
    return found


def one_file(a, b):
    """Whether two names are one file or one directory: by where they lead, and by the file's identity."""
    try:
        return Path(a).resolve() == Path(b).resolve() or os.path.samefile(a, b)
    except OSError as error:
        raise Unreadable("%s and %s cannot be told apart: %s" % (a, b, error))


def asked_kinds(kinds):
    """The kinds a caller names, in the order of KINDS. A name that is no kind, a kind named twice and no name
    at all are refused."""
    order = [kind for kind, _ in KINDS]
    asked = [word.strip() for word in kinds.split(",")] if isinstance(kinds, str) else list(kinds)
    if not asked or len(set(asked)) != len(asked) or any(kind not in order for kind in asked):
        raise Unreadable("--kinds names %s: it names one or more of %s, each once"
                         % (",".join(asked) or "nothing", ", ".join(order)))
    return sorted(asked, key=order.index)


def held(kind, a, b, sound):
    """What was asked for of a kind has to be there in one of its two archives at least: a picture, and sound
    unless the caller says the archives carry none. What neither holds would be equal by being absent."""
    if not a["pictures"] and not b["pictures"]:
        raise Unreadable("neither A's nor B's %s archive holds a picture" % kind)
    if sound and not a["sound"] and not b["sound"]:
        raise Unreadable("neither A's nor B's %s archive has sound, which was asked for: --no-sound compares "
                         "archives that carry none" % kind)
    if not sound and (a["sound"] or b["sound"]):
        raise Unreadable("%s's %s archive has sound, and the comparison was asked for archives that carry none "
                         "(--no-sound)" % ("A" if a["sound"] else "B", kind))


def decoded_hashes(path):
    """One hash for each decoded picture, in the order the pictures are shown, in the stream's own format."""
    lines = tool(["ffmpeg", "-nostdin", "-v", "error", "-xerror", "-i", path, "-map", "0:v:0", "-fps_mode",
                  "passthrough", "-f", "framemd5", "-"]).splitlines()
    return [line.rsplit(",", 1)[1].strip() for line in lines if line and not line.startswith("#")]


def encoded_hash(path, stream):
    """The hash of a stream's packets as the container holds them."""
    said = tool(["ffmpeg", "-nostdin", "-v", "error", "-i", path, "-map", "0:" + stream, "-c", "copy", "-f", "md5",
                 "-"]).strip()
    if not said.startswith("MD5="):
        raise Unreadable("ffmpeg gives no hash of %s of %s: %r" % (stream, path, said[:80]))
    return said[4:]


def read(path, probe):
    """Everything the comparison reads of one archive."""
    said = json.loads(tool(["ffprobe", "-v", "error", "-show_format", "-show_streams", "-of", "json", path]))
    streams = said.get("streams", [])
    video = [stream for stream in streams if stream.get("codec_type") == "video"]
    sound = [stream for stream in streams if stream.get("codec_type") == "audio"]
    if len(video) != 1 or len(sound) > 1:
        raise Unreadable("%s holds %d video streams and %d of sound: an archive holds one and at most one"
                         % (path, len(video), len(sound)))
    frames = json.loads(tool(["ffprobe", "-v", "error", "-select_streams", "v:0", "-show_entries",
                              "stream=time_base:frame=pts", "-of", "json", path]))
    tick = Fraction(frames["streams"][0]["time_base"])
    try:
        times = [int(frame["pts"]) * tick for frame in frames.get("frames", [])]
    except (KeyError, ValueError):
        raise Unreadable("%s holds a picture without a time" % path)
    try:
        track = json.loads(tool([probe, path]))
    except ValueError:
        raise Unreadable("%s says nothing that reads of %s" % (probe, path))
    container = {"format_name": said.get("format", {}).get("format_name"),
                 "streams": " ".join(stream.get("codec_type", "?") for stream in streams)}
    result = {
        "path": str(path), "bytes": Path(path).stat().st_size, "container": container, "video": video[0],
        "sound": sound[0] if sound else None, "track": track, "tick": tick, "times": times,
        "pictures": decoded_hashes(path), "encoded_pictures": encoded_hash(path, "v:0"),
        "samples": None, "encoded_sound": None,
    }
    if sound:
        pcm = tool(["ffmpeg", "-nostdin", "-v", "error", "-xerror", "-i", path, "-map", "0:a:0", "-f", "s16le",
                    "-c:a", "pcm_s16le", "-"], text=False)
        result["samples"] = array("h", pcm[:len(pcm) - len(pcm) % 2])
        result["encoded_sound"] = encoded_hash(path, "a:0")
    return result


def seconds(value):
    return "%.6f s" % float(value)


def broken_rules(archive):
    """The rules an archive answers by itself, as the sentences of what it breaks."""
    broken = []
    track, times, tick = archive["track"], archive["times"], archive["tick"]
    period = Fraction(track["fps_d"], track["fps_n"])
    if track["video_start_ns"] != 0 or (times and times[0] != 0):
        broken.append("the first picture is at %s and the track starts at %d ns, not at zero"
                      % (seconds(times[0]) if times else "no time", track["video_start_ns"]))
    away = [place for place, time in enumerate(times) if abs(time - place * period) > tick]
    if away:
        broken.append("%d of %d pictures are more than one tick (%s) from their place at %s a picture, the first "
                      "of them picture %d at %s" % (len(away), len(times), seconds(tick), seconds(period), away[0],
                                                    seconds(times[away[0]])))
    if "audio_rate" in track:
        frame = Fraction(AAC_FRAME, track["audio_rate"])
        video = Fraction(track["video_duration_ns"], 10**9)
        length = Fraction(track["audio_end_sample"] - track["audio_first_sample"], track["audio_rate"])
        if abs(length - video) > frame:
            broken.append("the sound is %s long and the video %s: more than one AAC frame (%s) apart"
                          % (seconds(length), seconds(video), seconds(frame)))
        start = Fraction(track["audio_first_sample"], track["audio_rate"])
        if abs(start - Fraction(track["video_start_ns"], 10**9)) > frame:
            broken.append("the sound starts at %s: more than one AAC frame (%s) from the video's start"
                          % (seconds(start), seconds(frame)))
    return broken


def picture_scores(a, b):
    """The PSNR in dB of each of B's pictures against A's at the same place, and what was done to B's first."""
    done = []
    chain = ""
    if (a["video"]["width"], a["video"]["height"]) != (b["video"]["width"], b["video"]["height"]):
        chain += "scale=%d:%d:flags=area," % (a["video"]["width"], a["video"]["height"])
        done.append("scaled to A's size")
    if a["video"].get("pix_fmt") != b["video"].get("pix_fmt"):
        chain += "format=%s," % a["video"].get("pix_fmt")
        done.append("put in A's pixel format")
    # The filter pairs pictures by time: both are numbered on one time base first, so that the pair is the
    # two pictures at one place whatever their times are.
    place = "settb=1/25,setpts=N"
    said = tool(["ffmpeg", "-nostdin", "-v", "error", "-xerror", "-i", a["path"], "-i", b["path"], "-lavfi",
                 "[0:v:0]%s[a];[1:v:0]%s%s[b];[a][b]psnr=stats_file=-:shortest=1" % (place, chain, place),
                 "-f", "null", "-"])
    scores = [float(word[9:]) for line in said.splitlines() for word in line.split() if word.startswith("psnr_avg:")]
    return scores, done


def facts(names, a, b):
    """The named facts two readings differ in."""
    return ["%s A=%s B=%s" % (name, a.get(name), b.get(name)) for name in names if a.get(name) != b.get(name)]


def bit_rate(stream):
    if stream and str(stream.get("bit_rate", "")).isdigit():
        return "%d kbit/s" % round(int(stream["bit_rate"]) / 1000)
    return "no rate"


def stated(archive):
    """What is said of an archive and not compared: the encoder's own measure of it."""
    if archive["sound"]:
        return "%d bytes, pictures %s, sound %s" % (
            archive["bytes"], bit_rate(archive["video"]), bit_rate(archive["sound"]))
    return "%d bytes, pictures %s" % (archive["bytes"], bit_rate(archive["video"]))


def shape(archive):
    return archive["video"]["width"], archive["video"]["height"], archive["video"].get("pix_fmt")


def compare_kind(kind, a, b, pictures_at_least, sound_within):
    """One kind's lines, the differences among them, and what was read as numbers."""
    lines, differences = [], []
    numbers = {"a": a["path"], "b": b["path"]}

    def say(what, differs, equal="equal"):
        if differs:
            line = "DIFFERS %s %s: %s" % (kind, what, differs)
            differences.append(line)
            lines.append(line)
        else:
            lines.append("%s %s: %s" % (kind, what, equal))

    say("container", "; ".join(facts(CONTAINER, a["container"], b["container"])))
    say("video", "; ".join(facts(VIDEO, a["video"], b["video"])))
    if a["sound"] and b["sound"]:
        say("sound", "; ".join(facts(SOUND, a["sound"], b["sound"])))
    elif a["sound"] or b["sound"]:
        say("sound", "only %s has sound" % ("A" if a["sound"] else "B"))
    else:
        lines.append("%s sound: neither has any" % kind)
    say("track", "; ".join(facts(TRACK, a["track"], b["track"])))
    for name, archive in (("A", a), ("B", b)):
        broken = broken_rules(archive)
        numbers["rules_" + name.lower()] = broken
        say("rules in " + name, "; ".join(broken), "hold")

    times_a, times_b = a["times"], b["times"]
    apart = [place for place in range(min(len(times_a), len(times_b))) if times_a[place] != times_b[place]]
    numbers["pictures_a"], numbers["pictures_b"], numbers["times_apart"] = len(times_a), len(times_b), len(apart)
    if len(times_a) != len(times_b):
        say("times", "A has %d pictures and B %d; of the first %d, %d are at another time"
            % (len(times_a), len(times_b), min(len(times_a), len(times_b)), len(apart)))
    elif apart:
        say("times", "%d of %d pictures are at another time, the first of them picture %d: A %s, B %s"
            % (len(apart), len(times_a), apart[0], seconds(times_a[apart[0]]), seconds(times_b[apart[0]])))
    else:
        say("times", "", "%d pictures, each at the same time" % len(times_a))

    count = min(len(a["pictures"]), len(b["pictures"]))
    same = [shape(a) == shape(b) and a["pictures"][place] == b["pictures"][place] for place in range(count)]
    done = []
    if count and not all(same):
        scores, done = picture_scores(a, b)
        if len(scores) != count:
            raise Unreadable("ffmpeg measures %d pictures of %s against %s where each holds %d"
                             % (len(scores), b["path"], a["path"], count))
    else:
        scores = [float("inf")] * count
    numbers["pictures_the_same"] = sum(same)
    numbers["psnr"] = [None if score == float("inf") else score for score in scores]
    measured = [(score, place) for place, score in enumerate(scores) if not same[place]]
    if not measured and len(a["pictures"]) == len(b["pictures"]):
        say("pictures", "", "%d of %d decode to the same picture" % (count, count))
    else:
        found = "%d of %d decode to the same picture" % (sum(same), count)
        if len(a["pictures"]) != len(b["pictures"]):
            found = "A decodes %d pictures and B %d; of the first %d, " % (
                len(a["pictures"]), len(b["pictures"]), count) + found
        least = None
        if measured:
            least, place = min(measured)
            found += "; the others measure at least %.2f dB (picture %d), %.2f dB in the middle" % (
                least, place, statistics.median(score for score, _ in measured))
            numbers["psnr_least"] = None if least == float("inf") else least
        if done:
            found += "; B's pictures were " + " and ".join(done) + " first"
        accepted = (pictures_at_least is not None and least is not None and least >= pictures_at_least
                    and len(a["pictures"]) == len(b["pictures"]))
        if accepted:
            say("pictures", "", found + "; every picture reaches the %.2f dB asked" % pictures_at_least)
        else:
            say("pictures", found)

    if a["samples"] is not None and b["samples"] is not None:
        samples_a, samples_b = a["samples"], b["samples"]
        shared = min(len(samples_a), len(samples_b))
        if samples_a == samples_b:
            other, most = 0, 0
        else:
            levels = [abs(samples_a[place] - samples_b[place]) for place in range(shared)]
            other, most = sum(1 for level in levels if level), max(levels, default=0)
        numbers["samples_a"], numbers["samples_b"] = len(samples_a), len(samples_b)
        numbers["samples_apart"], numbers["samples_apart_most"] = other, most
        if len(samples_a) == len(samples_b) and not other:
            say("sound samples", "", "%d samples, each the same" % len(samples_a))
        else:
            found = "%d of %d samples differ, by %d of 32768 at most" % (other, shared, most)
            if len(samples_a) != len(samples_b):
                found = "A decodes %d samples and B %d; of the first %d, " % (
                    len(samples_a), len(samples_b), shared) + found
            if sound_within is not None and len(samples_a) == len(samples_b) and most <= sound_within:
                say("sound samples", "", found + "; within the %d asked" % sound_within)
            else:
                say("sound samples", found)

    encoded = "the encoded pictures are %s" % (
        "the same bytes" if a["encoded_pictures"] == b["encoded_pictures"] else "other bytes")
    if a["sound"] and b["sound"]:
        encoded += "; the encoded sound is %s" % (
            "the same bytes" if a["encoded_sound"] == b["encoded_sound"] else "other bytes")
    lines.append("%s stated: A %s; B %s; %s" % (kind, stated(a), stated(b), encoded))
    numbers["encoded_pictures_the_same"] = a["encoded_pictures"] == b["encoded_pictures"]
    numbers["encoded_sound_the_same"] = bool(a["sound"] and b["sound"]) and a["encoded_sound"] == b["encoded_sound"]
    numbers["bytes_a"], numbers["bytes_b"] = a["bytes"], b["bytes"]
    return lines, differences, numbers


def compare(directory_a, directory_b, probe, kinds, sound=True, pictures_at_least=None, sound_within=None):
    """The comparison's lines, its differences, and its numbers by kind, of the kinds the caller names."""
    asked = asked_kinds(kinds)
    found_a, found_b = archives(directory_a), archives(directory_b)
    if one_file(directory_a, directory_b):
        raise Unreadable("A and B are one directory (%s): a comparison is of two launches' archives" % directory_a)
    for directory, found in ((directory_a, found_a), (directory_b, found_b)):
        for kind in found:
            if kind not in asked:
                raise Unreadable("%s holds the %s archive, which was not asked for (--kinds %s)"
                                 % (directory, kind, ",".join(asked)))
    for kind in asked:
        if kind not in found_a and kind not in found_b:
            raise Unreadable("neither %s nor %s holds the %s archive, which was asked for"
                             % (directory_a, directory_b, kind))
    both = [kind for kind in asked if kind in found_a and kind in found_b]
    for kind in both:
        if one_file(found_a[kind], found_b[kind]):
            raise Unreadable("A's and B's %s archive are one file (%s and %s)" % (kind, found_a[kind], found_b[kind]))
    lines, differences, numbers = [], [], {}
    alone_a = [kind for kind in asked if kind in found_a and kind not in found_b]
    alone_b = [kind for kind in asked if kind in found_b and kind not in found_a]
    lines.append("kinds: %s in both" % (", ".join(both) or "none"))
    if alone_a or alone_b:
        line = "DIFFERS kinds: only A has %s; only B has %s" % (
            ", ".join(alone_a) or "none", ", ".join(alone_b) or "none")
        differences.append(line)
        lines.append(line)
    for kind in both:
        a, b = read(found_a[kind], probe), read(found_b[kind], probe)
        held(kind, a, b, sound)
        kind_lines, kind_differences, numbers[kind] = compare_kind(kind, a, b, pictures_at_least, sound_within)
        lines += kind_lines
        differences += kind_differences
    return lines, differences, numbers


def main(arguments=None):
    parser = argparse.ArgumentParser(description="Compare the archives two launches of one command wrote.")
    parser.add_argument("--probe", required=True, help="the built //src/libs/media:clip_probe")
    parser.add_argument("--kinds", required=True, metavar="KIND[,KIND...]",
                        help="the archives the launches wrote: of %s" % ", ".join(kind for kind, _ in KINDS))
    parser.add_argument("--no-sound", action="store_true", help="the archives carry no sound")
    parser.add_argument("--pictures-at-least", type=float, metavar="DB",
                        help="pictures that are not the same count as equal when each reaches this PSNR")
    parser.add_argument("--sound-within", type=int, metavar="LEVELS",
                        help="samples that are not the same count as equal when none differs by more")
    parser.add_argument("--json", metavar="FILE", help="write the numbers here as well")
    parser.add_argument("a")
    parser.add_argument("b")
    asked = parser.parse_args(arguments)
    try:
        lines, differences, numbers = compare(asked.a, asked.b, asked.probe, asked.kinds, not asked.no_sound,
                                              asked.pictures_at_least, asked.sound_within)
    except Unreadable as error:
        print("ArchivePairs: %s" % error, file=sys.stderr)
        return 2
    for line in lines:
        print(line)
    print("%d differences" % len(differences) if differences else "equal")
    if asked.json:
        Path(asked.json).write_text(json.dumps(
            {"a": str(asked.a), "b": str(asked.b), "differences": differences, "kinds": numbers,
             "kinds_asked": asked_kinds(asked.kinds), "sound_asked": not asked.no_sound,
             "pictures_at_least": asked.pictures_at_least, "sound_within": asked.sound_within, "lines": lines},
            indent=1, sort_keys=True) + "\n")
    return 1 if differences else 0


if __name__ == "__main__":
    sys.exit(main())
