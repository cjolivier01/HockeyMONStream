#!/usr/bin/env python3
"""Write yaml11_frame_times.inc: frame times as a YAML 1.1 writer leaves them.

A game's file holds some times as plain scalars, as yaml-cpp writes them: the reference a calibration's
claim binds, for one. The web service reads such a file with PyYAML's safe_load and writes it again with
safe_dump. YAML 1.1 reads a plain HH:MM:SS.mmm as a number in base 60, and a plain HH:MM:SS of ten hours
and more as an integer, so the file comes back with the number in the time's place.

Everything here is made by the library itself, nothing by hand:

  YAML11_TIME(kind, written, left)   a time as native can write it, and the scalar the round trip leaves
      noise      a fraction of a second that comes back with float noise: more than three decimals
      seconds    a fraction that comes back as seconds with up to three decimals
      whole      whole seconds written with .000, which come back as N.0
      integer    whole seconds of ten hours and more, which come back as an integer
      unchanged  whole seconds below ten hours, which stay the text they were
  YAML11_RANGE(first, last, count, noisy, digest)
      every millisecond from `first` up to `last`, each written HH:MM:SS.mmm: how many there are, how many
      come back with more than three decimals, and the 64-bit FNV-1a hash of the lines "written left\\n" in
      order. Yaml11FrameTimes.h repeats the library's arithmetic and has to arrive at the same hash, so a
      test that walks the range walks the library's own results without carrying half a million rows.

usage: python3 yaml11_frame_times.py > yaml11_frame_times.inc     (needs PyYAML; about a minute)
"""
import re
import sys

import yaml

NOISE = re.compile(r"^-?[0-9]+[.][0-9]{4,}$")
SECONDS = re.compile(r"^-?[0-9]+[.][0-9]{1,3}$")
INTEGER = re.compile(r"^-?[0-9]+$")


def spell(milliseconds, negative=False, decimals=None):
    """HH:MM:SS, with .mmm when there is a fraction or when `decimals` asks for it."""
    seconds, fraction = divmod(milliseconds, 1000)
    text = "%02d:%02d:%02d" % (seconds // 3600, seconds // 60 % 60, seconds % 60)
    if fraction or decimals:
        text += ".%03d" % fraction
    return ("-" if negative else "") + text


def round_trip(times):
    """Each time as its own key of one document, read and written as the service does."""
    document = yaml.safe_load("".join("k%d: %s\n" % (index, time) for index, time in enumerate(times)))
    written = yaml.safe_dump(document, sort_keys=False)
    rows = []
    for line in written.splitlines():
        key, _, value = line.partition(": ")
        if value[:1] in "'\"":
            value = value[1:-1]
        rows.append((times[int(key[1:])], value))
    if [time for time, _ in rows] != list(times):
        sys.exit("the round trip lost or reordered a key")
    return rows


def every(first, last, step=1, negative=False, decimals=None):
    return [spell(ms, negative, decimals) for ms in range(first, last, step)]


def fraction(written):
    return not written.endswith(".000") and "." in written


groups = [
    # The kind no reader took: seconds with float noise. Every such time of ten seconds in the second minute,
    # and samples of the rest of the day, forward and from the end of a recording.
    ("noise", lambda written, left: bool(NOISE.match(left)), [
        every(60_000, 70_000),
        every(70_000, 600_000, 97),
        every(600_000, 86_400_000, 30_011),
        every(60_000, 70_000, 11, negative=True),
        every(70_000, 86_400_000, 90_001, negative=True),
    ]),
    # A fraction that comes back as plain seconds: everything in the first minute, and elsewhere where the
    # sum came out short.
    ("seconds", lambda written, left: fraction(written) and bool(SECONDS.match(left)), [
        every(1, 60_000, 499),
        every(60_000, 86_400_000, 400_009),
        every(1, 60_000, 1999, negative=True),
    ]),
    # Whole seconds written with their three zeros.
    ("whole", lambda written, left: written.endswith(".000") and bool(SECONDS.match(left)), [
        every(0, 86_400_000, 3_599_000, decimals=True),
        every(1000, 86_400_000, 7_201_000, negative=True, decimals=True),
    ]),
    # Whole seconds of ten hours and more, which YAML 1.1 reads as an integer in base 60.
    ("integer", lambda written, left: left != written and bool(INTEGER.match(left)), [
        every(36_000_000, 86_400_000, 1_733_000),
        [spell(86_399_000)],
        every(36_000_000, 86_400_000, 5_197_000, negative=True),
    ]),
    # Times the writer leaves as they are: whole seconds below ten hours.
    ("unchanged", lambda written, left: left == written, [
        every(0, 36_000_000, 3_599_000),
        every(1000, 36_000_000, 7_201_000, negative=True),
    ]),
]

print("// Made by yaml11_frame_times.py with PyYAML %s: do not edit. Each YAML11_TIME is a frame time as native" % yaml.__version__)
print("// can write it, and the scalar that yaml.safe_dump(yaml.safe_load(...)) leaves in its place.")
total = 0
for name, keep, lists in groups:
    times = [time for chunk in lists for time in chunk]
    rows = [(written, left) for written, left in round_trip(times) if keep(written, left)]
    if not rows:
        sys.exit("no row of the kind " + name)
    print("// %s: %d" % (name, len(rows)))
    for written, left in rows:
        print('YAML11_TIME("%s", "%s", "%s")' % (name, written, left))
    total += len(rows)
print("// %d times" % total)

# Every millisecond of one to ten minutes.
FIRST, LAST = 60_000, 600_000
digest, count, noisy = 0xCBF29CE484222325, 0, 0
for start in range(FIRST, LAST, 20_000):
    for written, left in round_trip(every(start, min(start + 20_000, LAST), decimals=True)):
        for byte in ("%s %s\n" % (written, left)).encode():
            digest = ((digest ^ byte) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
        count += 1
        noisy += bool(NOISE.match(left))
print("// Every millisecond from %s up to %s." % (spell(FIRST, decimals=True), spell(LAST, decimals=True)))
print("YAML11_RANGE(%d, %d, %d, %d, 0x%016xULL)" % (FIRST, LAST, count, noisy, digest))
