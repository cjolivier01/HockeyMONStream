"""Portable calibrated field layouts and the account's named layout catalog."""

import hashlib
import json
import re
from copy import deepcopy
from dataclasses import dataclass
from itertools import pairwise

FIELD = re.compile(r"(?:game_clock|period|(?:home|away)_(?:score|shots|penalty_[1-9][0-9]?_(?:player|clock)))")


def size_pair(value):
    if not isinstance(value, list) or len(value) != 2 or any(type(n) is not int or n < 2 for n in value):
        raise ValueError("size must be [width, height] in pixels (both at least 2)")
    return tuple(value)


def rectangle(value, size, label):
    if not isinstance(value, list) or len(value) != 4 or any(type(n) is not int for n in value):
        raise ValueError(f"{label}: Cell must be [x, y, width, height] in layout pixels")
    x, y, w, h = value
    if min(x, y) < 0 or min(w, h) < 1 or max(w, h) > 512 or x + w > size[0] or y + h > size[1]:
        raise ValueError(f"{label}: Cell outside layout: {value}")
    return tuple(value)


@dataclass(frozen=True)
class Display:
    pattern: str
    digits: tuple
    dots: tuple
    dark_dots: tuple
    blank_digits: tuple
    # The dead segments of each digit, in the order of digits: a string of the letters a to g, empty
    # for a digit that is whole. Empty when no digit has any.
    dead_segments: tuple = ()


CLOCK_CELLS = {"m:ss": (3, 2), "mm:ss": (4, 2), "s.t": (2, 1), "ss.t": (3, 1)}
# The segments of a seven-segment digit: a top, b upper right, c lower right, d bottom, e lower left,
# f upper left, g middle. Then the segments each numeral lights, 0 to 9.
SEGMENTS = "abcdefg"
NUMERAL_SEGMENTS = ("abcdef", "bc", "abdeg", "abcdg", "bcfg", "acdfg", "acdefg", "abc", "abcdefg", "abcdfg")


def dead_segments(spec, digits, label):
    """The dead segments of each digit of a format: one string for each digit box, in their order.

    A numeral that lights no working segment could not be told from a dark digit, so no entry may
    hold every segment of one.
    """
    if "dead_segments" not in spec:
        return ()
    dead = spec["dead_segments"]
    if not isinstance(dead, list) or len(dead) != digits:
        raise ValueError(f"{label}: Dead segments need one entry for each digit")
    for entry in dead:
        if not isinstance(entry, str) or set(entry) - set(SEGMENTS) or len(set(entry)) != len(entry):
            raise ValueError(f"{label}: Dead segments are the letters a to g, each at most once")
        if any(set(lit) <= set(entry) for lit in NUMERAL_SEGMENTS):
            raise ValueError(f"{label}: Dead segments leave a numeral with no working segment")
    return tuple(dead) if any(dead) else ()


def parse_display(field, pattern, spec, size):
    clock = field.endswith("_clock")
    label = f"{field.replace('_', ' ').capitalize()} ({pattern})"
    allowed = {"digits", "dots", "dark_dots", "blank_digits", "implicit_decimal"} if clock else {"digits"}
    if not isinstance(spec, dict) or set(spec) - allowed - {"dead_segments"}:
        raise ValueError(f"{label}: Invalid display properties")
    if clock and pattern not in CLOCK_CELLS:
        raise ValueError(f"{label}: Unknown clock format")
    if not clock and pattern != "number":
        raise ValueError(f"{label}: Expected numeric scoreboard display")

    boxes, dots = spec.get("digits", []), spec.get("dots", [])
    dark, blank = spec.get("dark_dots", []), spec.get("blank_digits", [])
    if not all(isinstance(value, list) for value in (boxes, dots, dark, blank)):
        raise ValueError(f"{label}: Expected a list of boxes for each box type")
    implicit = spec.get("implicit_decimal", False)
    if type(implicit) is not bool or ("implicit_decimal" in spec and pattern not in ("s.t", "ss.t")):
        raise ValueError(f"{label}: An implicit decimal is only valid for a tenths display")

    if clock:
        digit_count, dot_count = CLOCK_CELLS[pattern]
        if implicit:
            dot_count = 0
        if len(boxes) != digit_count or len(dots) != dot_count:
            message = (
                f"{label} has {len(boxes)} of {digit_count} Digit boxes and {len(dots)} of {dot_count} Lit separator boxes. "
                "Use Digit for each numeral, left to right. "
            )
            if implicit:
                message += "Leave Lit separator empty for an implicit decimal."
            elif ":" in pattern:
                message += "Use Lit separator for the upper and lower colon dots."
            else:
                message += "Use Lit separator for the decimal point."
            if len(boxes) > digit_count or len(dots) > dot_count:
                message += " Remove the extra boxes."
            raise ValueError(message)
    elif not boxes:
        raise ValueError(f"{label}: Display has no digits")
    elif len(boxes) > 3:
        raise ValueError(f"{label}: Too many cells in display")

    dead = dead_segments(spec, len(boxes), label)
    digits = tuple(rectangle(c, size, label) for c in boxes)
    if any(w < 3 or h < 5 for _, _, w, h in digits):
        raise ValueError(f"{label}: Digit cells too small")
    if any(a[0] + a[2] / 2 >= b[0] + b[2] / 2 for a, b in pairwise(digits)):
        raise ValueError(f"{label}: Digits must be ordered left to right")
    if implicit and (len(dark) != 2 or not blank):
        raise ValueError(
            f"{label} has {len(dark)} of 2 Dark separator boxes and {len(blank)} Blank digit boxes. "
            "Map both unlit colon dots as Dark separator and at least one unused digit as Blank digit."
        )
    if len(dark) > 2 or len(blank) > 4:
        raise ValueError(f"{label}: Too many cells in display")
    dots = tuple(rectangle(c, size, label) for c in dots)
    dark = tuple(rectangle(c, size, label) for c in dark)
    if any(w * h > 4096 for _, _, w, h in dots + dark):
        raise ValueError(f"{label}: Separator area exceeds 4096 pixels")
    if len(set(dots + dark)) != len(dots) + len(dark):
        raise ValueError(f"{label}: Duplicate clock separator cell")
    blank = tuple(rectangle(c, size, label) for c in blank)
    if any(w < 3 or h < 5 for _, _, w, h in blank):
        raise ValueError(f"{label}: Blank digit cells too small")
    if implicit and set(blank).intersection(digits):
        raise ValueError(f"{label}: Implicit decimal requires a separate blank digit")
    return Display(pattern, digits, dots, dark, blank, dead)


@dataclass(frozen=True)
class Layout:
    name: str
    size: tuple
    fields: dict
    red_only: bool
    clock_registration_radius: int = 0

    @classmethod
    def parse(cls, data):
        if not isinstance(data, dict) or set(data) - {"illumination", "clock_registration_radius"} != {"schema", "name", "size", "fields"}:
            raise ValueError("expected layout schema, name, size and fields")
        if (
            data["schema"] != "hstream-scoreboard-layout-v1"
            or not isinstance(data["name"], str)
            or not 1 <= len(data["name"].encode()) <= 128
        ):
            raise ValueError("unsupported or unnamed scoreboard layout")
        if "illumination" in data and data["illumination"] != "red":
            raise ValueError("Unknown scoreboard illumination")
        if "\x00" in data["name"]:
            raise ValueError("Invalid scoreboard layout name")
        radius = data.get("clock_registration_radius", 0)
        if type(radius) is not int or not 0 <= radius <= 32:
            raise ValueError("Clock registration radius must be an integer from 0 to 32 pixels")
        size = size_pair(data["size"])
        if max(size) > 4096 or not isinstance(data["fields"], dict) or not 1 <= len(data["fields"]) <= 64:
            raise ValueError("layout exceeds image or field limits")
        fields = {}
        cells = set()
        for name, formats in data["fields"].items():
            if not isinstance(name, str) or not FIELD.fullmatch(name) or not isinstance(formats, dict) or not formats:
                raise ValueError(f"unexpected field or missing formats: {name}")
            fields[name] = [parse_display(name, pattern, spec, size) for pattern, spec in formats.items()]
            for fmt in fields[name]:
                # A box read with other dead segments is another cell, as the native parser counts it.
                dead = fmt.dead_segments or ("",) * len(fmt.digits)
                cells.update((False, box, frozenset(segments)) for box, segments in zip(fmt.digits, dead))
                cells.update((False, box, frozenset()) for box in fmt.blank_digits)
                cells.update((True, box, frozenset()) for box in fmt.dots + fmt.dark_dots)
        if len(cells) > 512:
            raise ValueError("layout exceeds 512 distinct cells")
        return cls(data["name"], size, fields, data.get("illumination") == "red", radius)


MAX_PROFILE_BYTES = 64 * 1024
MAX_CATALOG_BYTES = 512 * 1024
MANAGED_ID = re.compile(r"[a-z0-9]+(?:-[a-z0-9]+)*")
INSTALLED_ID = re.compile(r"[a-zA-Z0-9][a-zA-Z0-9_-]{0,80}")


class Conflict(ValueError):
    """Another editor saved a different catalog after this draft was opened."""


def empty_catalog():
    return {"version": 1, "layouts": {}, "rinks": {}}


def canonical_json(value):
    return json.dumps(value, ensure_ascii=False, sort_keys=True, separators=(",", ":"), allow_nan=False)


def catalog_revision(catalog):
    return hashlib.sha256(canonical_json(catalog).encode()).hexdigest()


def validate_profile(profile):
    if len(canonical_json(profile).encode()) > MAX_PROFILE_BYTES:
        raise ValueError("A scoreboard layout can be at most 64 KiB")
    return Layout.parse(profile)


def checked_id(value):
    if not isinstance(value, str) or len(value) > 80 or not MANAGED_ID.fullmatch(value):
        raise ValueError("Use up to 80 lowercase letters, digits and separating hyphens for the layout ID")
    return value


def validate_catalog(catalog):
    if not isinstance(catalog, dict) or set(catalog) != {"version", "layouts", "rinks"}:
        raise ValueError("Invalid scoreboard layout catalog")
    if type(catalog["version"]) is not int or catalog["version"] != 1:
        raise ValueError("Unknown scoreboard layout catalog version")
    if not isinstance(catalog["layouts"], dict) or not isinstance(catalog["rinks"], dict):
        raise ValueError("Expected named scoreboard layouts and rink assignments")
    if len(canonical_json(catalog).encode()) > MAX_CATALOG_BYTES:
        raise ValueError("Scoreboard layout catalog exceeds 512 KiB")
    for key, profile in catalog["layouts"].items():
        checked_id(key)
        validate_profile(profile)
    for rink, selector in catalog["rinks"].items():
        if not isinstance(rink, str) or not MANAGED_ID.fullmatch(rink) or not isinstance(selector, str):
            raise ValueError("Invalid scoreboard rink assignment")
        if selector.startswith("managed:"):
            if checked_id(selector[8:]) not in catalog["layouts"]:
                raise ValueError(f"The layout assigned to {rink} is missing")
        elif not INSTALLED_ID.fullmatch(selector):
            raise ValueError("A rink default must reference a named layout")
    return catalog


def save_layout(catalog, *, revision, id, profile=None, rink=None, rink_layout=None):
    validate_catalog(catalog)
    if revision != catalog_revision(catalog):
        raise Conflict("The scoreboard layout catalog changed. Reload it before saving.")
    result = deepcopy(catalog)
    if profile is not None:
        name = validate_profile(profile).name.strip().casefold()
        if not name:
            raise ValueError("Choose a layout name.")
        if any(other["name"].strip().casefold() == name for key, other in result["layouts"].items() if key != id):
            raise ValueError("This layout name is in use. Choose another name.")
        result["layouts"][checked_id(id)] = deepcopy(profile)
    if rink is not None:
        if not isinstance(rink, str) or not MANAGED_ID.fullmatch(rink):
            raise ValueError("Invalid scoreboard rink assignment")
        if rink_layout == "":
            result["rinks"].pop(rink, None)
        else:
            result["rinks"][rink] = rink_layout if rink_layout is not None else "managed:" + checked_id(id)
    elif rink_layout is not None or profile is None:
        raise ValueError("Choose a rink for its default layout")
    return validate_catalog(result)
