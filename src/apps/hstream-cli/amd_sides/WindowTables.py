"""The start-up's two tables of a launch that calibrates, read from their headers as text.

A launch the one application's start-up sees calibrate names the keys of two tables and nothing else: the
closed table of such a launch (CalibrationLaunch.h, kOpenCalibrationSettings) and, on the two lines the
desktop's main window writes, the window's table (WindowCalibration.h, kWindowCalibrationSettings), which
says of each key whether both of the window's lines name it or Program's alone. This reads the two as text,
for the tests that hold the window's list and the cases' stand-in to them. It compiles nothing, and it reads
what the tables hold, not what the start-up does with a value.
docs/gpu-backend-one-application-plan.md, unit 30i.
"""

import re

CLOSED = "inline constexpr OpenSetting kOpenCalibrationSettings[] = {"
WINDOWS = "inline constexpr WindowSetting kWindowCalibrationSettings[] = {"


def code(text):
    """C++ text without its comments."""
    return re.sub(r"//[^\n]*", "", re.sub(r"/\*.*?\*/", "", text, flags=re.S))


def table(text, opening):
    """The keys of one table of a header, in its order: the first string of each of its lines."""
    start = text.index(opening)
    body = text[start:text.index("\n};", start)]
    return re.findall(r'\{\s*"([^"]+)",', body)


def windows_lines(text):
    """The window's table as a map from each key to whether both of the window's lines name it."""
    start = text.index(WINDOWS)
    body = text[start:text.index("\n};", start)]
    found = re.findall(r'\{\s*"([^"]+)",\s*WindowSettingKind::k\w+,\s*WindowLines::k(Both|Program),', body)
    return {key: lines == "Both" for key, lines in found}


def read(windows_header, closed_header):
    """The two tables of the two headers' files: the closed table's keys, the window's keys of both of its
    lines, and the window's keys of Program's line alone."""
    windows = windows_lines(code(open(windows_header).read()))
    closed = table(code(open(closed_header).read()), CLOSED)
    return dict(closed=sorted(closed), both=sorted(key for key, both in windows.items() if both),
                program=sorted(key for key, both in windows.items() if not both))


def outside(tables, keys, program):
    """The key the start-up refuses a calibrating line of the window's for: of the keys the line names, the
    first by its text that no table holds on that line (Program's, or the panorama's). Nothing where the
    tables hold them all."""
    held = set(tables["closed"]) | set(tables["both"]) | (set(tables["program"]) if program else set())
    refused = sorted(set(keys) - held)
    return refused[0] if refused else None
