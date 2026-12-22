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


def rectangle(value, size):
    if not isinstance(value, list) or len(value) != 4 or any(type(n) is not int for n in value):
        raise ValueError("cell must be [x, y, width, height] in layout pixels")
    x, y, w, h = value
    if min(x, y) < 0 or min(w, h) < 1 or max(w, h) > 512 or x + w > size[0] or y + h > size[1]:
        raise ValueError(f"cell outside layout: {value}")
    return tuple(value)


@dataclass(frozen=True)
class Display:
    pattern: str
    digits: tuple
    dots: tuple
    dark_dots: tuple
    blank_digits: tuple


CLOCK_CELLS = {"m:ss": (3, 2), "mm:ss": (4, 2), "s.t": (2, 1), "ss.t": (3, 1)}


def parse_display(field, pattern, spec, size):
    clock = field.endswith("_clock")
    allowed = {"digits", "dots", "dark_dots", "blank_digits", "implicit_decimal"} if clock else {"digits"}
    if not isinstance(spec, dict) or "digits" not in spec or set(spec) - allowed:
        raise ValueError(f"invalid cells for {field} format {pattern}")
    boxes = spec["digits"]
    if not isinstance(boxes, list) or not 1 <= len(boxes) <= (4 if clock else 3):
        raise ValueError(f"invalid digit count for {field}")
    digits = tuple(rectangle(c, size) for c in boxes)
    if any(w < 3 or h < 5 for _, _, w, h in digits):
        raise ValueError(f"digit cells too small for {field}")
    if any(a[0] + a[2] / 2 >= b[0] + b[2] / 2 for a, b in pairwise(digits)):
        raise ValueError(f"digits must run left to right for {field}")
    dots, dark = spec.get("dots", []), spec.get("dark_dots", [])
    if not isinstance(dots, list) or not isinstance(dark, list) or len(dark) > 2:
        raise ValueError(f"invalid separator dots for {field}")
    implicit = spec.get("implicit_decimal", False)
    if type(implicit) is not bool or ("implicit_decimal" in spec and pattern not in ("s.t", "ss.t")):
        raise ValueError("An implicit decimal is only valid for a tenths display")
    if implicit and (dots or len(dark) != 2):
        raise ValueError("An implicit decimal requires two dark colon cells and no lit dots")
    expected_dots = 1 if implicit else len(dots)
    if clock and CLOCK_CELLS.get(pattern) != (len(digits), expected_dots):
        raise ValueError(f"invalid clock cells for {field} format {pattern}")
    if not clock and pattern != "number":
        raise ValueError(f"expected number format for {field}")
    dots = tuple(rectangle(c, size) for c in dots)
    dark = tuple(rectangle(c, size) for c in dark)
    if any(w * h > 4096 for _, _, w, h in dots + dark):
        raise ValueError(f"separator area exceeds 4096 pixels for {field}")
    if len(set(dots + dark)) != len(dots) + len(dark):
        raise ValueError(f"duplicate separator cells for {field}")
    blank = spec.get("blank_digits", [])
    if not isinstance(blank, list) or len(blank) > 4:
        raise ValueError(f"invalid blank cells for {field}")
    blank = tuple(rectangle(c, size) for c in blank)
    if any(w < 3 or h < 5 for _, _, w, h in blank):
        raise ValueError(f"blank digit cells too small for {field}")
    if implicit and (not blank or set(blank).intersection(digits)):
        raise ValueError("An implicit decimal requires a separate blank digit")
    return Display(pattern, digits, dots, dark, blank)


@dataclass(frozen=True)
class Layout:
    name: str
    size: tuple
    fields: dict
    red_only: bool

    @classmethod
    def parse(cls, data):
        if not isinstance(data, dict) or set(data) - {"illumination"} != {"schema", "name", "size", "fields"}:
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
                cells.update((False, box) for box in fmt.digits + fmt.blank_digits)
                cells.update((True, box) for box in fmt.dots + fmt.dark_dots)
        if len(cells) > 512:
            raise ValueError("layout exceeds 512 distinct cells")
        return cls(data["name"], size, fields, data.get("illumination") == "red")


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
