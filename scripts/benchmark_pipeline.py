#!/usr/bin/env python3
"""Draw which GPU stages a benchmark runs, as text."""
from dataclasses import dataclass

from rich import box
from rich.console import Group
from rich.panel import Panel
from rich.table import Table
from rich.text import Text

# The GPU stages of Program playback, in pipeline order. A benchmark draws the
# ones it runs and names the ones it leaves out.
STAGES = ("DEC", "STITCH", "DETECT", "TRACK", "CROP", "ENC")
# What each backend runs a stage on.
ENGINES = {"nvidia": {"DEC": "NVDEC", "STITCH": "CUDA", "DETECT": "TensorRT"},
           "amd": {"DEC": "VA-API", "STITCH": "HIP", "DETECT": "MIGraphX"}}
# The stage a benchmark measures has a colour of its own, so that a baseline
# drawn with that stage off shows at a glance what it leaves out.
STYLES = {"runs": "cyan", "measured": "bold magenta", "off": "dim"}
LEGEND = "[stage] is the one being measured; a baseline runs without it"


@dataclass(frozen=True)
class Stage:
    """A stage in a benchmark's pipeline: it runs, it is what is measured, or it is that stage switched off."""
    name: str
    engine: str = ""
    detail: str = ""
    count: int = 1
    role: str = "runs"

    @property
    def label(self):
        return f"{self.name} ×{self.count}" if self.count > 1 else self.name

    @property
    def note(self):
        return "off" if self.role == "off" else " · ".join(part for part in (self.engine, self.detail) if part)


def stage(name, backend, detail="", count=1, role="runs"):
    return Stage(name, ENGINES.get(backend, {}).get(name, ""), detail, count, role)


def not_run(stages):
    """The Program stages a benchmark has no part in."""
    drawn = {item.name for item in stages}
    return [name for name in STAGES if name not in drawn]


def marks(encoding):
    """The arrow, the separator and the multiplication sign, or their ASCII stand-ins.

    A stream that cannot encode them would show `?` in their place.
    """
    try:
        "━▶·×".encode(encoding or "ascii")
        return "━▶", " · ", "×"
    except (LookupError, UnicodeError):
        return "->", ", ", "x"


def line(stages, sink="discard", encoding="utf-8"):
    """The pipeline on one line, for a header or a log.

    `DEC ×2 (NVDEC) ━▶ STITCH (CUDA) ━▶ [DETECT (TensorRT)] ━▶ discard · not run: TRACK, CROP, ENC`.
    The measured stage is in brackets as well as in its colour. Switched off, it
    leaves the chain and is named after it: `… ━▶ discard · off: DETECT · not run: …`.
    A stream that cannot show the arrow gets `->`.
    """
    arrow, dot, times = marks(encoding)
    text = Text()
    for item in stages:
        if item.role == "off":
            continue
        words = item.label.replace("×", times) + (f" ({item.note.replace(' · ', dot)})" if item.note else "")
        text.append(f"[{words}]" if item.role == "measured" else words, style=STYLES[item.role])
        text.append(f" {arrow} ", style="dim")
    text.append(sink)
    for title, names in (("off", [item.name for item in stages if item.role == "off"]), ("not run", not_run(stages))):
        if names:
            text.append(f"{dot}{title}: {', '.join(names)}", style="dim")
    return text


def diagram(stages, sink="discard", width=None, encoding="utf-8"):
    """A box per stage with arrows between them, and the stages left out underneath.

    The measured stage's box has its own colour; switched off, it stays in its
    place, dimmed and marked off. Where the boxes would not fit in `width`
    columns, the one line is drawn instead.
    """
    arrow, dot, times = marks(encoding)
    labels = [(item.label.replace("×", times), item.note.replace(" · ", dot)) for item in stages]
    needed = sum(max(len(label), len(note)) + 4 for label, note in labels) + 4 * len(stages) + len(sink)
    if width is not None and needed > width:
        return line(stages, sink, encoding)
    grid = Table.grid(padding=(0, 1))
    cells = []
    for item, (label, note) in zip(stages, labels):
        style = STYLES[item.role]
        content = Text(label, style=style if item.role == "off" else f"bold {style}", justify="center")
        content.append("\n" + note, style="dim" if item.role == "off" else "default")
        cells += [Panel(content, box=box.HEAVY if item.role == "measured" else box.ROUNDED, border_style=style,
                        padding=(0, 1), expand=False),
                  Text(arrow, style="dim" if item.role == "off" else "bold")]
    cells.append(Text(sink))
    for _ in cells:
        grid.add_column(vertical="middle", no_wrap=True)
    grid.add_row(*cells)
    left_out = not_run(stages)
    return Group(grid, Text(f"not run: {', '.join(left_out)}", style="dim")) if left_out else grid
