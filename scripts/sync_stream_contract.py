"""Generate browser startup controls from reviewed native configuration families.

Run with --check in compatibility CI. Review a regenerated diff before deploying
the web service and matching HStream distribution together.
"""

import argparse
import bisect
import hashlib
import json
import math
import re
import subprocess
from datetime import time
from pathlib import Path

import yaml

# The keys are the native canonical mapping used by HStreamWindow when saving.
# Presentation, bounds and unit conversion are read from the same Qt specs.
CAMERA_KEYS = {
    "Zoom_In_Aggressiveness": "rink.camera.zoom_in_aggressiveness",
    "Stop_Direction_Change_Delay_Frames": "rink.camera.stop_on_dir_change_delay",
    "Cancel_Stop_On_Opposite_Direction": "rink.camera.cancel_stop_on_opposite_dir",
    "Stop_Cancel_Hysteresis_Frames": "rink.camera.stop_cancel_hysteresis_frames",
    "Stop_Delay_Cooldown_Frames": "rink.camera.stop_delay_cooldown_frames",
    "Time_To_Dest_Speed_Limit_Frames": "rink.camera.time_to_dest_speed_limit_frames",
    "Overshoot_Stop_Delay_Frames": "rink.camera.breakaway_detection.overshoot_stop_delay_count",
    "Post_Nonstop_Stop_Delay_Frames": "rink.camera.breakaway_detection.post_nonstop_stop_delay_count",
    "Overshoot_Speed_Ratio_x100": "rink.camera.breakaway_detection.overshoot_scale_speed_ratio",
    "Breakaway_Skater_Speed_x10": "rink.camera.breakaway_detection.min_considered_group_velocity",
    "Breakaway_Group_Share_x100": "rink.camera.breakaway_detection.group_ratio_threshold",
    "Breakaway_Edge_Bias_x100": "rink.camera.breakaway_detection.edge_bias",
    "Breakaway_Catch_Up_Gain_x100": "rink.camera.breakaway_detection.group_velocity_speed_ratio",
    "Breakaway_Speed_Limit_Scale_x10": "rink.camera.breakaway_detection.scale_speed_constraints",
    "Breakaway_Nonstop_Frames": "rink.camera.breakaway_detection.nonstop_delay_count",
    # One control for both axes; the height follows the width wherever this
    # is written, as the Qt save and the browser's frame_scale both do.
    "Follower_Box_Scale_x100": "rink.camera.follower_box_scale_width",
}

# Camera Experiments shows the player filters and the absolute motion limits
# too, so its controls resolve from these as well as from CAMERA_KEYS.
EXPERIMENT_CAMERA_KEYS = {
    **CAMERA_KEYS,
    "Max_Speed_X_x10": "rink.camera.motion_overrides.max_speed_x",
    "Max_Speed_Y_x10": "rink.camera.motion_overrides.max_speed_y",
    "Max_Accel_X_x10": "rink.camera.motion_overrides.max_accel_x",
    "Max_Accel_Y_x10": "rink.camera.motion_overrides.max_accel_y",
    "Ignore_Largest_Count": "rink.tracking.cam_ignore_largest_count",
    "Ignore_Oversized_Players": "rink.tracking.cam_ignore_oversized",
    "Ignore_Referees": "rink.tracking.cam_ignore_referees",
    "Ignore_Goalies": "rink.tracking.cam_ignore_goalies",
    "Oversized_Player_Percent": "rink.tracking.cam_oversized_percent",
}


# The scaled controls ReadPlaytrackerControlValues ends in std::llround. The
# four motion overrides are not among them: they come from
# RuntimeControlPresentationValue, which scales without rounding.
ROUNDED_EXPERIMENT_CONTROLS = frozenset(
    {
        "Overshoot_Speed_Ratio_x100",
        "Breakaway_Skater_Speed_x10",
        "Breakaway_Group_Share_x100",
        "Breakaway_Edge_Bias_x100",
        "Breakaway_Catch_Up_Gain_x100",
        "Breakaway_Speed_Limit_Scale_x10",
        "Follower_Box_Scale_x100",
    }
)


def experiment_control_ids(specs):
    """All Program play-tracking overrides, mirroring ExperimentControlIds()."""
    return {identifier for identifier, spec in specs.items() if spec["runtime_key"]}


def valid_experiment_control(spec, value):
    """Mirror of the native ValidPlaytrackerControlValue."""
    if isinstance(value, bool) or not isinstance(value, (int, float)):
        return False
    if not math.isfinite(value) or value < spec["minimum"]:
        return False
    # The desktop percentage field is a QDoubleSpinBox over the full finite
    # double range, unlike the integer sliders beside it.
    if spec["id"] == "Oversized_Player_Percent":
        return True
    return value <= spec["maximum"] and math.floor(value) == value


def camera_experiment_defaults(specs, value):
    """Resolve the value each experiment parameter override starts at.

    Every control resolves from the canonical key it maps to, scaled into the
    units its slider shows, which is what the Qt dialog's
    ReadCameraExperimentControlDefaults does. Camera Experiments has no
    defaults of its own; an out-of-range canonical value raises, as the
    native reader rejects it, so a baseline that would stop the Qt dialog
    opening cannot generate a contract the browser accepts.
    """
    shown = experiment_control_ids(specs)
    resolved = {}
    # Specification order, which is the order the dialog lays the controls out.
    for identifier in (key for key in specs if key in shown):
        canonical = value(EXPERIMENT_CAMERA_KEYS[identifier])
        if identifier == "Ignore_Largest_Count" and not value(
            "rink.tracking.cam_ignore_largest"
        ):
            canonical = 0
        if isinstance(canonical, bool):
            canonical = int(canonical)
        divisor = specs[identifier]["divisor"]
        if divisor == 1:
            resolved[identifier] = canonical
        elif identifier in ROUNDED_EXPERIMENT_CONTROLS:
            # Half up, which is std::llround's half-away-from-zero for every
            # value that reaches here: no slider's minimum is negative, and
            # the native reader rejects a negative scaled value before it
            # rounds one.
            resolved[identifier] = math.floor(canonical * divisor + 0.5)
        else:
            # The motion overrides take RuntimeControlPresentationValue's
            # un-rounded value * divisor, and ValidPlaytrackerControlValue
            # then requires it to be whole. Rounding here would accept a
            # max_speed_x of 1.25, which stops the Qt dialog opening.
            resolved[identifier] = canonical * divisor
    for identifier, resolved_value in resolved.items():
        if not valid_experiment_control(specs[identifier], resolved_value):
            raise ValueError(
                f"Invalid camera experiment control default {identifier}: "
                f"{resolved_value!r}"
            )
    return resolved


STRING_LITERAL = re.compile(r'"((?:[^"\\]|\\.)*)"')
ESCAPES = {"n": "\n", "t": "\t", '"': '"', "\\": "\\", "'": "'"}


def cpp_string(text):
    """One C++ string, including the adjacent literals a long one is split into."""
    return "".join(
        re.sub(r"\\(.)", lambda match: ESCAPES.get(match[1], match[0]), part)
        for part in STRING_LITERAL.findall(text)
    )


def qt_text(text):
    """The words Qt draws for a text in which '&' marks a mnemonic.

    A tab, a button and a check box underline the letter after one '&' and
    draw '&&' as one ampersand, so "Color && Precision" reads
    "Color & Precision".
    """
    return re.sub(r"&(.)", r"\1", text)


LITERAL = r'"(?:[^"\\]|\\.)*"'
LITERALS = rf"(?:{LITERAL}\s*)+"
# A widget as its source writes it: a local, a member, a field, an element.
TARGET = r"(?P<target>[A-Za-z_]\w*(?:(?:->|\.)[A-Za-z_]\w*|\[[^\]\n]+\])*)"


class QtSource:
    """What one Qt source file gives its named widgets: label and hover help.

    Read statement by statement, the way the reviewed controls are written:
    `x = new QCheckBox("Text")`, `x->setObjectName("name")`,
    `label->setBuddy(x)`, `form->addRow("Text", x)`, `x->setToolTip("…")`,
    `set_control_help(x, "…")` and, for help set by object name,
    `help("name", "…")`. A local name belongs to the function it is in and
    a member to the file.

    It refuses what it can see is not one text: a name given to several
    widgets, several texts where a control is built, a member's help set in
    several statements, a control with a line in the help table that is
    given help anywhere else, and a table line whose control it never sees
    built. It reads statements, not the program. A statement that gives a
    member help is counted wherever it stands and whatever text it holds;
    help given to a member through another name (a local or loop variable,
    a lookup, an array element), the condition a statement stands under and
    a label changed later with setText are not seen. A control that a
    function builds and names from its arguments is never seen built: its
    line of the help table is taken as it stands, whatever that function
    gives it, if NAMED_BY_FUNCTION lists it, and refused otherwise. The
    comparison of what Qt shows with what the browser shows is what finds
    the rest.
    """

    RULES = {
        "name": rf"{TARGET}->setObjectName\(\s*(?P<text>{LITERAL})\s*\)\s*;",
        "new": rf"{TARGET}\s*=\s*new\s+(?P<cls>Q\w+)\((?P<args>[^;]*?)\)\s*;",
        "tip": rf"{TARGET}->setToolTip\(\s*(?P<text>{LITERALS})\)\s*;",
        "help": rf"set_control_help\(\s*{TARGET}\s*,\s*(?P<text>{LITERALS})\)\s*;",
        "set": rf"(?:{TARGET}->setToolTip|set_control_help)\(\s*(?P<helped>[\w.\->\[\]]+)?",
        "buddy": rf"{TARGET}->setBuddy\(\s*(?P<widget>[\w.\->\[\]]+)\s*\)\s*;",
        "row": rf"->addRow\(\s*(?P<text>{LITERAL})\s*,\s*{TARGET}\s*\)\s*;",
        "accessible": rf"{TARGET}->setAccessibleName\(\s*(?P<text>{LITERAL})\s*\)\s*;",
        "placeholder": rf"{TARGET}->setPlaceholderText\(\s*(?P<text>{LITERAL})\s*\)\s*;",
        "placed": rf"(?P<layout>\w+)->addWidget\(\s*(?:new QLabel\(\s*(?P<text>{LITERAL})\s*\)|{TARGET})\s*[,)]",
    }
    TEXT_CLASSES = ("QCheckBox", "QPushButton", "QRadioButton", "QLabel", "QGroupBox")
    # The controls of the help table that a function builds and names from
    # its arguments, where no statement of the file names them: their table
    # line is taken unchecked, whatever else that function gives them. A new
    # control of this kind is added here; any other name the file never
    # gives a widget is refused.
    NAMED_BY_FUNCTION = re.compile(
        r"outputToggle_[\w-]+|(?:program|stitched)ControlsToggle|(?:program|stitched|camera[123])FocusButton"
    )

    def __init__(self, path):
        self.path = path
        # What the NVIDIA application compiles, without comments.
        source = re.sub(
            r"^#ifdef HSTREAM_USE_HIP\n.*?^(?:#else|#endif)[^\n]*\n",
            "",
            path.read_text(),
            flags=re.DOTALL | re.MULTILINE,
        )
        source = re.sub(
            rf"""R"(\w*)\(.*?\)\1"|{LITERAL}|'(?:[^'\\\n]|\\.)+'|//[^\n]*|/\*.*?\*/""",
            lambda match: "" if match[0].startswith("/") else match[0],
            source,
            flags=re.DOTALL,
        )
        ends = [match.start() for match in re.finditer(r"^}", source, re.MULTILINE)]
        events = sorted(
            (match.start(), kind, match)
            for kind, rule in self.RULES.items()
            for match in re.finditer(rule, source)
        )

        def function(position):
            return bisect.bisect_left(ends, position)

        def scope(position, target):
            member = target.endswith("_") or "." in target or "->" in target
            return -1 if member else function(position)

        widgets, pending, first = {}, {}, {}
        # How often help is set on a member, whatever expression reaches it:
        # `s.rink` where a dialog is built and `rink` inside its methods.
        self.member_sets = {}
        self.member_help = {}

        def widget(position, target):
            return widgets.setdefault(
                (scope(position, target), target),
                {"help": [], "set": 0, "member": re.split(r"->|\.", target)[-1]},
            )

        for position, kind, match in events:
            target = match.group("target")
            if kind == "new":
                key = (scope(position, target), target)
                if key[0] != -1:
                    widgets.pop(key, None)  # a local name used for another widget
                found = widget(position, target)
                found["class"] = match["cls"]
                texts = re.findall(LITERAL, match["args"])
                if match["cls"] in self.TEXT_CLASSES and texts:
                    found["text"] = qt_text(cpp_string(texts[-1]))
            elif kind == "name":
                found = widget(position, target)
                found["name"] = cpp_string(match["text"])
                found["function"] = function(position)
                found["local"] = scope(position, target) != -1
            elif kind in ("tip", "help"):
                found = widget(position, target)
                found["help"].append((function(position), cpp_string(match["text"])))
                self.member_help.setdefault(found["member"], []).append(
                    cpp_string(match["text"])
                )
            elif kind == "set":
                found = widget(position, target or match["helped"])
                found["set"] += 1
                self.member_sets[found["member"]] = (
                    self.member_sets.get(found["member"], 0) + 1
                )
            elif kind == "buddy":
                label = widgets.get((scope(position, target), target), {})
                if "text" in label:
                    widget(position, match["widget"])["label"] = label["text"]
            elif kind == "row":
                # A form row's label names its field, or the first widget of
                # the layout that is its field.
                field = first.get((function(position), target), target)
                widget(position, field)["label"] = cpp_string(match["text"])
            elif kind == "placed":
                # A label placed in a layout names the widget placed after it.
                layout = (function(position), match["layout"])
                if match["text"]:
                    pending[layout] = cpp_string(match["text"])
                else:
                    first.setdefault(layout, target)
                    if layout in pending:
                        widget(position, target).setdefault(
                            "label", pending.pop(layout)
                        )
            else:
                widget(position, target)[kind] = cpp_string(match["text"])
        self.widgets = {}
        for found in widgets.values():
            if "name" in found:
                self.widgets.setdefault(found["name"], []).append(found)
        self.table = {
            cpp_string(name): cpp_string(text)
            for name, text in re.findall(
                rf"\bhelp\(\s*({LITERAL})\s*,\s*({LITERALS})\)\s*;", source
            )
        }

    def widget(self, name):
        found = self.widgets.get(name, [])
        if len(found) != 1:
            raise ValueError(
                f"Qt control {name} is named {len(found)} times in "
                f"{self.path.name}; review the shared control"
            )
        return found[0]

    def label(self, name):
        """The words on the control, or beside it, exactly: a colon Qt shows is kept."""
        found = self.widget(name)
        text = found.get("text") if found.get("class") != "QLabel" else None
        text = text or found.get("label") or found.get("accessible")
        if not text:
            raise ValueError(
                f"Qt control {name} has no label in {self.path.name}; "
                "review the shared control"
            )
        return text

    def given(self, widget):
        """How many statements of the file give this widget help."""
        if widget["local"]:
            return widget["set"]
        return self.member_sets.get(widget["member"], 0)

    def help(self, name, *, built=False):
        """The one text the control shows on hover.

        Help set by object name, in the help table, is set last when the
        window is built. A control of the table that a statement of the
        file gives help anywhere else, a text that a later state sets
        included, is refused; one that NAMED_BY_FUNCTION lists is taken
        from the table as it stands, and any other that the file never
        names is refused. A control outside the table must be given
        exactly one text: where it is built, or, for a member, in the one
        statement of the file that sets its help at all. A control whose
        help changes with its state has no single text to share. `built`
        asks for the text such a control is built with, the first of its
        states.
        """
        if name in self.table:
            # Set by object name when the window is built, after everything
            # else: the one text Qt shows, as long as nothing else gives the
            # control help.
            found = self.widgets.get(name, [])
            if len(found) != (0 if self.NAMED_BY_FUNCTION.fullmatch(name) else 1):
                raise ValueError(
                    f"Qt control {name} has a line in the help table and is named "
                    f"{len(found)} times in {self.path.name}; review the shared control"
                )
            for widget in found:
                given = self.given(widget)
                if given:
                    raise ValueError(
                        f"Qt control {name} has a line in the help table and is given "
                        f"help {given} more times in {self.path.name}; review the shared control"
                    )
            return self.table[name]
        found = self.widget(name)
        texts = [text for where, text in found["help"] if where == found["function"]]
        given = self.given(found)
        if not texts and given == 1 and not found["local"]:
            # Set once, with one literal, in the method that also enables it.
            texts = [text for text in self.member_help.get(found["member"], [])]
        if len(texts) != 1 or (given != 1 and not built):
            raise ValueError(
                f"Qt control {name} is given {given} hover texts in "
                f"{self.path.name}, {len(texts)} of them fixed where it is built; "
                "review the shared control"
            )
        return texts[0]


UI = "src/apps/hstream-ui/"
_READ = {}


def qt_source(path):
    """One reading of a Qt source file for every section that asks about it.

    Reading the main window's source takes seconds, and three sections ask
    about it. A file that changed since it was read is read again.
    """
    stat = path.stat()
    stamp = (stat.st_mtime_ns, stat.st_size)
    if _READ.get(path, (None, None))[0] != stamp:
        _READ[path] = (stamp, QtSource(path))
    return _READ[path][1]


def qt_literals(source, pattern, what):
    """The texts a reviewed Qt statement holds, one for each group of `pattern`."""
    match = re.search(pattern, source, re.DOTALL)
    if match is None:
        raise ValueError(f"Qt {what} changed; review the shared control")
    return [cpp_string(group) for group in match.groups()]


def qt_literal(source, pattern, what):
    return qt_literals(source, pattern, what)[0]


def slider_row_help(root, specs):
    """Hover help of the main window's slider rows, as it builds each one.

    Play-tracking help is the shared description; tone, precision and
    rotation have the window's own. Each row adds the sentence that says
    when its value applies, and the four Color controls mirrored in
    Stitched > Color & Precision add another there. Returns id -> the
    Program row's help, and id -> the mirror's.
    """
    qt = (root / (UI + "HStreamWindow.cpp")).read_text()
    body = qt.split("void HStreamWindow::configureControlHelp() {", 1)[1]
    body = body.split("\n}\n", 1)[0]
    own = re.search(r"camera_help\.insert\(\{(.*?)\n  \}\);", body, re.DOTALL)
    mirrored = re.search(r"\n    if \((id == [^)]*)\) \{", body)
    if own is None or mirrored is None:
        raise ValueError("Qt slider row help changed; review the shared control")
    described = {identifier: spec["description"] for identifier, spec in specs.items()}
    described.update(
        (identifier, cpp_string(text))
        for identifier, text in re.findall(
            rf'\{{\s*"(\w+)"\s*,\s*({LITERALS})\}}', own[1]
        )
    )
    applies = qt_literal(
        body, rf"const QString full = description \+ ({LITERAL});", "slider row help"
    )
    mirrors = qt_literal(
        body,
        rf"stitched_object_name,\s*description \+ ({LITERALS})\);",
        "mirrored Color help",
    )
    return (
        {identifier: text + applies for identifier, text in described.items()},
        {
            identifier: described[identifier] + mirrors
            for identifier in re.findall(r'id == "(\w+)"', mirrored[1])
        },
    )


def lens_controls(root):
    """The five numbers of the camera lens correction: object name, label, help."""
    source = (root / (UI + "InputLensWidget.cpp")).read_text()
    arrays = [
        re.search(rf"const char\* {name}\[\] = \{{(.*?)\}};", source, re.DOTALL)
        for name in ("names", "labels")
    ]
    tips = re.search(
        rf"spin->setToolTip\(\s*i < 3\s*\?\s*({LITERALS}):\s*({LITERALS})\);", source
    )
    if None in arrays or tips is None:
        raise ValueError("Qt lens correction controls changed; review the shared control")
    names, labels = (re.findall(r'"([^"\n]+)"', found[1]) for found in arrays)
    if len(names) != 5 or len(labels) != 5:
        raise ValueError("Expected three distortion and two center controls")
    return [
        {
            "qt_control_id": name,
            "label": label,
            "help": cpp_string(tips[1 if index < 3 else 2]),
        }
        for index, (name, label) in enumerate(zip(names, labels))
    ]


def control_help(root, specs):
    """The hover help hstream-ui gives the controls it shares with the browser.

    By Qt object name, and exactly the words of the Qt source: the browser
    shows them as the control's title and description. Only help that does
    not change with the control's state is here; `state_help` has the rest.
    The five preview focus buttons are the one exception: the line here is
    what a button says while its preview is not focused, and
    `window_controls` has what a focused one is called and says.
    """
    window = qt_source(root / (UI + "HStreamWindow.cpp"))
    lens = qt_source(root / (UI + "InputLensWidget.cpp"))
    players = qt_source(root / (UI + "PlayerAnalyticsControls.cpp"))
    pipeline = qt_source(root / (UI + "PipelineInspectorWidget.cpp"))
    stitching = qt_source(root / (UI + "StitchingExperimentDialog.cpp"))
    camera = qt_source(root / (UI + "CameraExperimentDialog.cpp"))
    scoreboard_camera = qt_source(root / (UI + "ScoreboardCameraDialog.cpp"))
    result = {}
    for source, names in (
        (
            window,
            """
            runModeCombo renderVideoCheck realtimePlaybackCheck
            showPlayerTrackingCheck showPlayTrackingCheck showRinkMaskCheck
            drivegptCsvCheck cameraExperimentsButton stitchingExperimentsButton
            startPipelineButton pausePipelineButton restartStageButton
            resetCameraButton resetDefaultsButton stopPipelineButton
            playbackStartTimeEdit applyCameraButton clearLogButton
            programControlsToggle stitchedControlsToggle
            programFocusButton stitchedFocusButton
            camera1FocusButton camera2FocusButton camera3FocusButton
            browseVideoButton addVideoButton removeVideoButton
            videoRole_auto videoRole_left videoRole_center videoRole_right
            outputLabelEdit outputToggle_archive-file
            outputToggle_archive-program-4k outputToggle_archive-program-mobile
            outputToggle_archive-stitched outputToggle_youtube-primary
            outputToggle_rtsp-local outputToggle_spare-rtmp
            redirectYoutubeButton addRtspButton
            scoreboardCameraButton scoreboardPositionCombo scoreboardScaleSpin
            scoreboardReadingRateSpin gpuMemoryProfileCombo tiledDetectionCheck
            gyroSyncCheck controlPointsSpin calibrationFrameCountSpin
            stitchFrameTimeEdit controlPointMatcherCombo
            controlPointSelectionCombo mappingBackendCombo canvasRendererCombo
            runAutooptimizerCheck epipolarRansacCheck homographyConsistencyCheck
            cleanStitchingButton stitchCameraConfigurationCombo
            cameraAutoFovCheck cameraHorizontalFovSpin cameraVerticalFovSpin
            stitchProjectionCombo projectionAutoFovCheck
            projectionAutoCanvasCheck projectionAutoCropCheck
            stitchMaxOutputWidthSpin showCropDialogCheck showLevelingDialogCheck
            paintRinkMaskCheck showRinkMiniMapCheck
            rinkMiniMapSizeCombo rinkMiniMapPositionCombo outputRinkMapCheck
            blendModeCombo blendFeatherFractionSpin
            """,
        ),
        (
            lens,
            "inputLensAutoCheck inputLensProjectionCombo inputLensOptimizationCombo",
        ),
        (players, "playerPoseRate"),
        (
            pipeline,
            """
            pipelineInspectorZoomOutButton pipelineInspectorZoomInButton
            pipelineInspectorFitButton pipelineInspectorActualSizeButton
            pipelineInspectorFocusSelectionButton
            """,
        ),
        (
            stitching,
            """
            stitchExperimentControlPoints stitchExperimentFrameCounts
            stitchExperimentStartFrames stitchExperimentControlPointMatcher
            stitchExperimentControlPointSelection
            stitchExperimentCameraConfiguration stitchExperimentCameraAutoFov
            stitchExperimentEpipolarRansac stitchExperimentHomographyConsistency
            stitchExperimentPreferPlayerFrames stitchExperimentBlendFeather
            startStitchExperimentBatchButton
            """,
        ),
        (
            camera,
            """
            experimentTrajectoryMode experimentRealtimePlayback
            experimentDrawPlayers experimentDrawPlayTracking
            """,
        ),
        (scoreboard_camera, "scoreboardCameraOffset"),
        (
            qt_source(root / (UI + "ScoreboardTeamsDialog.cpp")),
            """
            scoreboardCatalogTeam scoreboardAddTeamButton
            scoreboardEditTeamButton scoreboardDeleteTeamButton
            """,
        ),
    ):
        for name in names.split():
            result[name] = source.help(name)
    # Its other text is the reason the blend settings could not be read.
    result["stitchExperimentBlendMode"] = stitching.help(
        "stitchExperimentBlendMode", built=True
    )
    # Its other text is what it says while no archive output is enabled,
    # which `state_help` has.
    result["scoreboardTimelineCheck"] = window.help(
        "scoreboardTimelineCheck", built=True
    )
    source = (root / (UI + "CameraExperimentDialog.cpp")).read_text()
    layers = re.search(r"kPlotLayers\[kPlotLayerCount\] = \{(.*?)\n\};", source, re.DOTALL)
    times = re.findall(r'time_control\(\s*"(\w+)"', source)
    boxes = re.findall(r'std::pair\{s\.(\w+), "(\w+)"\}', source)
    if layers is None or len(times) != 4 or len(boxes) != 2:
        raise ValueError("Qt camera experiment controls changed; review the shared control")
    for identifier, text in re.findall(
        rf'\{{\s*"(\w+)",\s*{LITERAL},\s*{LITERAL},\s*({LITERALS})\}}', layers[1]
    ):
        result["experimentPlotLayer_" + identifier] = cpp_string(text)
    # The time fields share one text; Playback start is then given its own.
    for name in times:
        result[name] = qt_literal(
            source, rf"value->setToolTip\(({LITERALS})\);", "experiment time help"
        )
    result["experimentPlaybackStart"] = qt_literal(
        source, rf"s\.playback_start->setToolTip\(({LITERALS})\);", "experiment start help"
    )
    # The two box choices explain themselves with the shared description.
    for member, identifier in boxes:
        result[camera_member_name(source, member)] = specs[identifier]["description"]
    result.update(
        (control["qt_control_id"], control["help"]) for control in lens_controls(root)
    )
    qt = (root / (UI + "HStreamWindow.cpp")).read_text()
    # Built through a function that names them: the flips, and the two selectors.
    flip = qt_literal(
        qt, rf"control\.check->setToolTip\(({LITERALS})\);", "scoreboard flip help"
    )
    flips = re.findall(r'add_flip\(scoreboard_flips_\[\d\], "[^"\n]+", "(\w+)"\);', qt)
    choices = re.findall(
        rf'= add_choice\(\s*"[^"\n]+",\s*"(\w+)",\s*({LITERALS})\);', qt
    )
    if len(flips) != 2 or len(choices) != 2:
        raise ValueError("Qt scoreboard row changed; review the shared control")
    result.update((name, flip) for name in flips)
    result.update((name, cpp_string(text)) for name, text in choices)
    # The native backend's words; the HockeyMON backend has its own.
    result["selectScoreboardButton"] = qt_literal(
        qt,
        rf"scoreboard_select_button_->setToolTip\(\s*backend_\.isHockeyMon\(\)\s*\?\s*{LITERALS}:\s*({LITERALS})\);",
        "scoreboard selection help",
    )
    seek = qt_literal(qt, rf"\n    seek->setToolTip\(\s*({LITERALS})\);", "camera seek help")
    count = re.search(r"for \(int camera_index = 0; camera_index < (\d+);", qt)
    if count is None:
        raise ValueError("Qt camera tabs changed; review the shared control")
    for camera in range(1, int(count[1]) + 1):
        result[f"camera{camera}SeekSlider"] = seek
    source = (root / (UI + "PlayerAnalyticsControls.cpp")).read_text()
    for function, pattern in (
        ("addFlag", r'addFlag\(\s*[^;]*?"(player\w+)",\s*"[^"\n]+",'),
        ("addModel", r'addModel\(\s*[^;]*?"(player\w+)",\s*"[^"\n]+",'),
    ):
        text = qt_literal(
            source,
            rf"void PlayerAnalyticsControls::{function}\(.*?editor->setToolTip\(({LITERALS})\);",
            "player analytics help",
        )
        names = re.findall(pattern, source.split("void PlayerAnalyticsControls::addFlag(")[0])
        if not names:
            raise ValueError("Qt player analytics controls changed; review the shared control")
        result.update((name, text) for name in names)
    # A check box whose help is set after it is added.
    for name, text in re.findall(
        rf'"(player\w+)",\s*"[^"\n]+",\s*\w+(?:,\s*\w+)?\);\s*fields_\.back\(\)\.editor->setToolTip\(\s*({LITERALS})\);',
        source,
    ):
        result[name] = cpp_string(text)
    return result


def control_labels(root):
    """The words Qt shows on or beside shared controls that are not fields.

    By Qt object name, read where each control is built. The browser's form
    for the same control, and its dialogs, take their label from here.
    """
    result = {}
    for file, names in (
        (
            "HStreamWindow.cpp",
            """
            renderVideoCheck realtimePlaybackCheck showPlayerTrackingCheck
            showPlayTrackingCheck showRinkMaskCheck drivegptCsvCheck
            playbackStartTimeEdit outputLabelEdit detectorModelCombo
            detectorPrecisionCombo blendModeCombo stitchFrameTimeEdit
            showCropDialogCheck showLevelingDialogCheck paintRinkMaskCheck
            cameraAutoFovCheck showRinkMiniMapCheck rinkMiniMapSizeCombo
            rinkMiniMapPositionCombo
            """,
        ),
        (
            "TelemetryReplayControls.cpp",
            "telemetryReplayMode telemetryReplayRecordingVersion telemetryReplayDatabase telemetryReplayRun",
        ),
        ("InputLensWidget.cpp", "inputLensAutoCheck"),
        (
            "CameraOpticsWidget.cpp",
            """
            cameraProfileCombo sourceCameraAutoFovCheck
            sourceCameraHorizontalFovSpin sourceCameraVerticalFovSpin
            """,
        ),
        (
            "StitchingExperimentDialog.cpp",
            """
            stitchExperimentControlPoints stitchExperimentFrameCounts
            stitchExperimentStartFrames stitchExperimentControlPointMatcher
            stitchExperimentControlPointSelection
            stitchExperimentControlPointResolution stitchExperimentEpipolarRansac
            stitchExperimentHomographyConsistency stitchExperimentRotations
            stitchExperimentPreferPlayerFrames stitchExperimentCameraConfiguration
            stitchExperimentCameraAutoFov stitchExperimentCameraHorizontalFov
            stitchExperimentCameraVerticalFov stitchExperimentBlendMode
            stitchExperimentBlendFeather clearStitchExperimentBatchButton
            """,
        ),
        (
            "CameraExperimentDialog.cpp",
            """
            experimentRunId experimentRecordingVersion experimentTrajectoryMode
            experimentSourceMode experimentComparison experimentLoop
            experimentRealtimePlayback experimentDrawPlayers
            experimentDrawPlayTracking experimentDrawRinkMask experimentFastBox
            experimentFollowerBox
            """,
        ),
    ):
        source = qt_source(root / (UI + file))
        for name in names.split():
            result[name] = source.label(name)
    return result


def camera_member_name(source, member):
    """The object name the Camera Experiments dialog gives one of its members."""
    name = re.search(rf's\.{member}->setObjectName\("(\w+)"\);', source)
    if name is None:
        raise ValueError("Qt camera experiment controls changed; review the shared control")
    return name[1]


def state_help(root):
    """Help a control shows only in one of its states, by `<control>.<state>`.

    Each interface reaches these states by its own conditions and shows the
    same words in them; `{}` stands for what Qt inserts. The other states of
    these controls keep each interface's own words.
    """
    qt = (root / (UI + "HStreamWindow.cpp")).read_text()
    choice = rf"\s*\?\s*({LITERALS}):\s*({LITERALS})\);"
    result = {
        "playbackSeek.stopped": qt_literal(
            qt, rf"QString reason;\s*if \(!running\) \{{\s*reason = ({LITERAL});", "seek help"
        ),
        # Keep timeline while the next playback writes no archive.
        "scoreboardTimelineCheck.no_archive": qt_literal(
            qt,
            rf"kScoreboardTimelineNeedsArchive\[\] =\s*({LITERALS});",
            "Keep timeline help",
        ),
    }
    for name, states, pattern in (
        (
            "highlightsButton",
            ("available", "unpublished"),
            r"highlights_button_->setToolTip\(\s*have_published_archives_" + choice,
        ),
        (
            "sourceCameraPlay",
            ("available", "unavailable"),
            r"source_camera_play_\[camera\]->setToolTip\(enabled" + choice,
        ),
        (
            "controlsToggle",
            ("expanded", "collapsed"),
            r"set_control_help\(\s*toggle,\s*expanded" + choice,
        ),
        (
            "submitProgramButton",
            ("watch", "status", "submit"),
            rf"submit_program_button_->setToolTip\(\s*watch\s*\?\s*({LITERAL})\s*: monitoring\s*\?\s*({LITERAL})\s*:\s*({LITERAL})\);",
        ),
        (
            "controlPointResolutionCombo",
            ("selectable", "fixed"),
            rf"control_point_resolution_combo_->setToolTip\(\s*({LITERALS})\);\s*\}} else \{{.*?"
            rf'control_point_resolution_combo_->setToolTip\(({LITERAL} \+ size \+ {LITERAL})\);',
        ),
    ):
        texts = qt_literals(qt, pattern, name + " help")
        result.update((f"{name}.{state}", text) for state, text in zip(states, texts))
    # With a projection selected: "… %1 supports up to %2 degrees …".
    limited = qt_literal(
        qt,
        rf"const QString description =\s*QString\(\s*({LITERALS})\)\s*"
        r"\.arg\(projection_display_name, maximum_text\);\s*"
        r"set_control_help\(projection_fov_spin_, description\);",
        "panorama field of view help",
    )
    if re.findall(r"%(\d)", limited) != ["1", "2"]:
        raise ValueError("Qt panorama field of view help changed; review the shared control")
    result["projectionHorizontalFovSpin.limited"] = re.sub(r"%\d", "{}", limited)
    stitching = (root / (UI + "StitchingExperimentDialog.cpp")).read_text()
    texts = qt_literals(
        stitching,
        rf"control_point_resolution->setToolTip\(\s*({LITERALS})\);\s*\}} else \{{.*?"
        rf'control_point_resolution->setToolTip\(({LITERAL} \+ fixed \+ {LITERAL})\);',
        "experiment image size help",
    )
    result.update(
        zip(
            (
                "stitchExperimentControlPointResolution.selectable",
                "stitchExperimentControlPointResolution.fixed",
            ),
            texts,
        )
    )
    # "… size: " + size + "." in the source: the two literals around the size.
    for name in ("controlPointResolutionCombo", "stitchExperimentControlPointResolution"):
        before, after = re.fullmatch(r"(.*: )(\.)", result[name + ".fixed"]).groups()
        result[name + ".fixed"] = before + "{}" + after
    # The editors of a completed calibration's images: the help each has
    # while its game can be edited, and the one sentence it shows while the
    # game has no completed calibration. Level rink has no help of the first
    # kind; Check map again, in the rink framing controls, has the second.
    crop, rink_map = qt_literals(
        qt,
        rf"constexpr const char\* kProjectionCropHelp =\s*({LITERALS});\s*"
        rf"constexpr const char\* kRinkMapHelp =\s*({LITERALS});",
        "calibration editor help",
    )
    # With the rule that chooses between the two: the ordinary help while no
    # game can be edited at all or while this one can, the sentence otherwise.
    geometry, mapping = qt_literals(
        qt,
        r"const QString description = !available \|\| editable \? help : missing;\s*"
        r"if \(button->toolTip\(\) != description\)\s*set_control_help\(button, description\);\s*\};\s*"
        rf"const QString geometry = QStringLiteral\(({LITERAL})\);\s*"
        r"update\(projection_crop_button_, kProjectionCropHelp, geometry\);\s*"
        r"update\(rink_leveling_button_, QString\(\), geometry\);\s*"
        rf"update\(\s*rink_map_button_,\s*kRinkMapHelp,\s*QStringLiteral\(({LITERAL})\)\);",
        "calibration editor help",
    )
    result.update(
        {
            "projectionCropButton.available": crop,
            "projectionCropButton.uncalibrated": geometry,
            "selectRinkLevelingButton.uncalibrated": geometry,
            "selectRinkMapButton.available": rink_map,
            "selectRinkMapButton.uncalibrated": mapping,
            "rinkFramingCheckMap.uncalibrated": qt_literal(
                (root / (UI + "RinkFramingControls.cpp")).read_text(),
                rf"calibrated \? QString\(\) : QStringLiteral\(({LITERAL})\);",
                "rink map check help",
            ),
        }
    )
    camera = root / (UI + "CameraExperimentDialog.cpp")
    result["experimentDrawRinkMask.unprepared"] = qt_source(camera).help(
        "experimentDrawRinkMask", built=True
    )
    result["experimentDrawRinkMask.available"] = qt_literal(
        camera.read_text(),
        rf"draw_rink->setToolTip\(\s*rink_mask \? ({LITERAL})",
        "experiment rink mask help",
    )
    # Enable rink-aware framing while it cannot be had: no game, and a game
    # whose reviewed rink map was never saved.
    framing = (root / (UI + "RinkFramingControls.cpp")).read_text()
    result["rinkFramingEnable.no_game"] = qt_literal(
        framing,
        rf"map_error_ = directory_\.isEmpty\(\) \? ({LITERAL}) :",
        "rink framing help without a game",
    )
    result["rinkFramingEnable.no_map"] = qt_literal(
        framing,
        r'QFileInfo::exists\(QDir\(directory\)\.filePath\("_hockeymon/rink-map\.yaml"\)\)\) \{.*?'
        rf"absl::FailedPreconditionError\(({LITERALS})\);",
        "rink framing help without a map",
    )
    # Manage scoreboard layouts… on a game that was never calibrated: the
    # library's answer, which the button shows.
    result["scoreboardManageLayouts.uncalibrated"] = qt_literal(
        (root / "src/libs/scoreboard/LayoutFrameEligibility.cpp").read_text(),
        r'is_regular_file\(game_storage::StateDirectory\(game\) / "config\.yaml", error\)\)\s*'
        rf"return absl::FailedPreconditionError\(({LITERALS})\);",
        "scoreboard layout help without a calibration",
    )
    return result


def camera_experiment_text(root):
    """Words the Camera Experiments dialog and the browser's dialog both show.

    The names of the two views every experiment starts with, which the
    native session gives the browser, and the Rink framing status line of a
    reviewed map that matches the recording; then the dialog's own texts
    that have no control to belong to: its title, the status line before
    anything is prepared, the paragraph above the trial controls as the
    main window opens the dialog, and the paragraph that ends the Rink
    framing tab.
    """
    source = (root / (UI + "CameraExperimentSource.h")).read_text()
    result = {
        key: qt_literal(
            source,
            rf"kCameraExperiment{constant}\[\] =\s*({LITERALS});",
            "camera experiment words",
        )
        for key, constant in (
            ("recorded_view", "RecordedView"),
            ("baseline_view", "BaselineView"),
            ("rink_map_matches", "RinkMapMatches"),
        )
    }
    dialog = (root / (UI + "CameraExperimentDialog.cpp")).read_text()
    for key, pattern in (
        ("title", rf"auto\* title = new QLabel\(({LITERAL})\);"),
        ("unprepared_status", rf"s\.status = new QLabel\(\s*({LITERALS})\);"),
        ("rink_framing_help", rf"auto\* rink_help = new QLabel\(\s*({LITERALS})\);"),
    ):
        result[key] = qt_literal(dialog, pattern, "camera experiment " + key)
    # With the main window's controls, which is how a recording page opens it.
    result["controls_help"] = "".join(
        qt_literals(
            dialog,
            rf"auto\* help = new QLabel\(\s*QString\(\s*camera_controls\.empty\(\)\s*\?\s*{LITERALS}"
            rf":\s*({LITERALS})\)\s*\+\s*({LITERALS})\);",
            "camera experiment controls help",
        )
    )
    # The row that confirms the video source, and what its box says for each kind of source.
    result["source_confirmation_label"] = qt_literal(
        dialog,
        rf"source_layout->addRow\(({LITERAL}), s\.uncropped\);",
        "camera experiment source confirmation",
    )
    result["confirm_sources"], result["confirm_panorama"] = qt_literals(
        dialog,
        rf"s\.uncropped->setText\(\s*s\.original_cameras\(\) \? ({LITERAL})\s*: ({LITERAL})\);",
        "camera experiment source confirmation",
    )
    # The line under the progress bar names the dialog's work, in this order when several apply.
    activity = qt_literals(
        dialog,
        rf"activity->setText\(\s*closing_result\s*\? ({LITERAL})\s*: saving\s*\? ({LITERAL})\s*"
        rf": live_update \? ({LITERAL})\s*: calculating \? ({LITERAL})\s*: loading\s*\? ({LITERAL})\s*"
        rf': playing\s*\? ({LITERAL})\s*: ""\);',
        "camera experiment activity",
    )
    result.update(
        zip(
            (
                "activity_closing",
                "activity_saving",
                "activity_tuning",
                "activity_preparing",
                "activity_loading",
                "activity_playing",
            ),
            activity,
        )
    )
    return result


def accessible_names(root):
    """The name a control has for assistive technology where no label stands beside it."""
    return {
        "runModeCombo": qt_literal(
            (root / (UI + "HStreamWindow.cpp")).read_text(),
            r'run_mode_selector_->setObjectName\("runModeCombo"\);\s*(?://[^\n]*\s*)*'
            rf"run_mode_selector_->setAccessibleName\(({LITERAL})\);",
            "run mode selector name",
        ),
        "projectionCropMode": qt_literal(
            (root / (UI + "ProjectionCropDialog.cpp")).read_text(),
            r'mode_->setObjectName\("projectionCropMode"\);\s*(?://[^\n]*\s*)*'
            rf"mode_->setAccessibleName\(({LITERAL})\);",
            "crop mode selector name",
        ),
    }


def control_placeholders(root):
    """The hint a text field shows while it is empty, by Qt object name.

    The browser shows the same hint in a text field; where its control is a
    selector the hint is its help.
    """
    camera = (root / (UI + "CameraExperimentDialog.cpp")).read_text()
    # The one field that is named inside `file_row`: its hint is the one
    # statement that gives `s.media_path` one, wherever it stands.
    given = re.findall(rf"s\.media_path->setPlaceholderText\(({LITERALS})\);", camera)
    if (
        not re.search(r'file_row\("experimentMedia",[^;]*&s\.media_path', camera)
        or len(given) != 1
    ):
        raise ValueError("Qt experimentMedia changed; review the shared control")
    result = {"experimentMedia": cpp_string(given[0])}
    # Every other field is given its hint right after its object name. A
    # shared field that gains a hint joins this list.
    for relative, name, widget in (
        ("TelemetryReplayControls.cpp", "telemetryReplayRun", "run_"),
        ("CameraExperimentDialog.cpp", "experimentLegacyArena", r"s\.legacy_arena"),
        ("CameraExperimentDialog.cpp", "experimentLegacyConfig", r"s\.legacy_config"),
        ("ScoreboardCameraDialog.cpp", "scoreboardCameraUri", "uri_"),
        ("StitchingExperimentDialog.cpp", "stitchExperimentControlPoints", r"s\.control_points"),
        ("StitchingExperimentDialog.cpp", "stitchExperimentFrameCounts", r"s\.frame_counts"),
        ("StitchingExperimentDialog.cpp", "stitchExperimentStartFrames", r"s\.start_frames"),
        ("StitchingExperimentDialog.cpp", "stitchExperimentRotations", r"s\.rotations"),
        ("WorkflowSetupDialog.cpp", "workflowSetupServer", r"s\.server"),
    ):
        result[name] = qt_literal(
            (root / (UI + relative)).read_text(),
            rf'{widget}->setObjectName\("{name}"\);\s*{widget}->setPlaceholderText\(({LITERALS})\);',
            name + " hint",
        )
    return result


def window_controls(root):
    """Words of the glyph buttons that size a dialog, a preview and the workflow monitor."""
    header = (root / (UI + "PreviewDialogWindow.h")).read_text()
    restore_window, maximize_window = qt_literals(
        header,
        rf"setText\(maximized \? ({LITERAL}) : ({LITERAL})\);\s*setToolTip\(text\(\)\);\s*"
        r"setAccessibleName\(text\(\)\);",
        "dialog size button",
    )
    # The help is the name where the preview takes no double click, and the
    # name with this clause where it takes one.
    restore_preview, maximize_preview, double_click = qt_literals(
        header,
        rf"const QString label = focused \? ({LITERAL}) : ({LITERAL});\s*"
        rf"setToolTip\(double_click_ \? label \+ ({LITERAL}) : label\);\s*setAccessibleName\(label\);",
        "preview focus button",
    )
    # The main window's previews have a button of their own. It is named for
    # what it does next; while the window is focused its help says how to get
    # the controls back, and otherwise it keeps the help the window's table
    # gives each preview's button (`control_help`).
    window = (root / (UI + "HStreamWindow.cpp")).read_text()
    restore_controls, focus, restore_controls_help = qt_literals(
        window,
        rf"focus_button_->setAccessibleName\(focused \? ({LITERAL}) : ({LITERAL})\);\s*"
        r"if \(focused\) \{\s*if \(!focused_\)\s*unfocused_help_ = focus_button_->toolTip\(\);\s*"
        rf"set_control_help\(focus_button_, ({LITERAL})\);\s*"
        r"\} else if \(focused_\) \{\s*set_control_help\(focus_button_, unfocused_help_\);\s*\}",
        "main preview focus button",
    )
    if focus != qt_literal(
        window,
        rf"focus_button_->setAccessibleName\(({LITERAL})\);\s*focus_button_->setIcon\(action_icon\(ActionIcon::Expand\)\);",
        "main preview focus button",
    ):
        raise ValueError("Qt main preview focus button changed; review the shared control")
    workflow = (root / (UI + "StitchingWorkflow.cpp")).read_text()
    expand_help, expand = qt_literals(
        workflow,
        r's\.expand_monitor->setObjectName\("expandStitchWorkflowButton"\);\s*'
        rf"s\.expand_monitor->setToolTip\(({LITERAL})\);\s*s\.expand_monitor->setAccessibleName\(({LITERAL})\);",
        "workflow monitor button",
    )
    restore_help, restore = qt_literals(
        workflow,
        r"expand_monitor->setIcon\(action_icon\(ActionIcon::Restore\)\);\s*"
        rf"expand_monitor->setToolTip\(({LITERAL})\);\s*expand_monitor->setAccessibleName\(({LITERAL})\);",
        "workflow monitor button",
    )
    if expand_help != expand:
        raise ValueError("Qt workflow monitor button changed; review the shared control")
    return {
        "maximize_window": maximize_window,
        "restore_window": restore_window,
        "maximize_preview": maximize_preview,
        "restore_preview": restore_preview,
        # Appended to the two above as hover help where the preview takes a double click too.
        "preview_double_click": double_click,
        "focus_video": focus,
        "restore_controls": restore_controls,
        "restore_controls_help": restore_controls_help,
        "expand_workflow": expand,
        "restore_workflow": restore,
        # Hover help of the restoring button; the three other pairs show their name.
        "restore_workflow_help": restore_help,
    }


def stitching_experiment_text(root):
    """Stitching experiments: the pitch/roll variants' field, and one refusal.

    The field takes comma-separated pitch/roll pairs; `{}` stands for the
    item it could not read. `selection_belongs_elsewhere` is what Use
    selected answers for a candidate that no longer belongs to the game; the
    web service's experiment session says it for the same refusal.
    """
    dialog = (root / (UI + "StitchingExperimentDialog.cpp")).read_text()
    invalid, required = qt_literals(
        dialog,
        r"parse_rotations\(const QString& text, QString\* error\) \{.*?"
        rf"\*error = QString\(({LITERAL})\)\.arg\(item\.trimmed\(\)\);.*?\*error = ({LITERAL});",
        "rotation variants",
    )
    if invalid.count("%1") != 1:
        raise ValueError("Qt rotation variants changed; review the shared control")
    return {
        "rotations_default": qt_literal(
            dialog,
            rf's\.rotations = new QLineEdit\(({LITERAL})\);\s*s\.rotations->setObjectName\("stitchExperimentRotations"\);',
            "rotation variants",
        ),
        "rotation_invalid": invalid.replace("%1", "{}"),
        "rotations_required": required,
        "selection_belongs_elsewhere": qt_literal(
            (root / (UI + "StitchingExperimentBackend.h")).read_text(),
            rf"inline constexpr char kStitchingExperimentBelongsElsewhere\[\] =\s*({LITERAL});",
            "selection refusal",
        ),
    }


def workflow_setup_text(root):
    """Cluster setup: why an action waits, and what Resume and Stop test do, by `<action>.<state>`.

    The sentences both interfaces show. Where the browser's form differs (it
    chooses a server and adds computers it found, and its folders are the
    website's) it keeps sentences of its own, which are not here.
    """
    dialog = (root / (UI + "WorkflowSetupDialog.cpp")).read_text()

    def reasons(action, states, total):
        found = re.findall(rf"\benable\(\s*{action},(.*?)\);\n", dialog, re.DOTALL)
        if len(found) != 1:
            raise ValueError(f"Qt cluster setup action {action} changed; review the shared control")
        # The sentences are the statement's literals; a key read from the saved progress is none.
        texts = [
            cpp_string(match.group(0))
            for match in re.finditer(LITERAL, found[0])
            if not found[0][: match.start()].endswith(".value(")
        ]
        if len(texts) != total:
            raise ValueError(f"Qt cluster setup action {action} changed; review the shared control")
        return {f"{action}.{state}": text for state, text in zip(states, texts) if state}

    result = {}
    for action, states, total in (
        ("discover", ("no_server",), 1),
        ("add", ("full",), 1),
        # The second sentence follows the desktop's form.
        ("build", ("untested", ""), 2),
        # The last names the storage check's folder, which only the desktop asks for.
        ("test", ("unbuilt", "unknown", "running", "passed", ""), 5),
        ("apply", ("applied", "unbuilt", "unknown", "unfinished", "controller"), 5),
        ("start", ("unapplied",), 1),
        ("stop_service", ("unsaved", "unknown"), 2),
    ):
        result.update(reasons(action, states, total))
    polling, available, unavailable = qt_literals(
        dialog,
        rf"resume->setToolTip\(\s*polling \|\| flow == Flow::Tests \? ({LITERAL})\s*: resumable\s*\? ({LITERAL})\s*"
        rf": ({LITERAL})\);",
        "cluster setup Resume",
    )
    stopping, stop, idle, unsaved = qt_literals(
        dialog,
        rf"stop->setToolTip\(\s*cancel_pending\s*\? ({LITERAL})\s*: stoppable\s*\? ({LITERAL})\s*"
        rf": saved_server \? ({LITERAL})\s*: ({LITERAL})\);",
        "cluster setup Stop test",
    )
    result.update(
        {
            "resume.polling": polling,
            "resume.available": available,
            "resume.unavailable": unavailable,
            "stop.stopping": stopping,
            "stop.available": stop,
            "stop.idle": idle,
            "stop.unsaved": unsaved,
        }
    )
    return result


_CPP_PIECE = re.compile(
    r'R"(?P<delimiter>[^()\\\s]{0,16})\(.*?\)(?P=delimiter)"'
    r'|"(?:[^"\\\n]|\\.)*"'
    r"|'(?:[^'\\\n]|\\.)*'"
    r"|(?P<line>//[^\n]*)"
    r"|(?P<block>/\*.*?\*/)",
    re.S,
)
_CPP_CONDITION = re.compile(r"\s*#\s*(if|ifdef|ifndef|else|elif|endif)\b(.*)")
_CPP_TOKEN = re.compile(r'<[a-z_]+>|[A-Za-z_]\w*|\d\w*|"(?:[^"\\]|\\.)*"|\S')


def code_of(source):
    """C++ source as it is compiled: no comment, nothing under `#if 0`.

    A statement left in a comment, or compiled out, is not one Qt runs and
    is not read as one. A literal keeps its text, also where it holds what
    looks like a comment.
    """
    source = _CPP_PIECE.sub(
        lambda match: " " if match["line"] or match["block"] else match[0], source
    )
    kept, depth, out = [], 0, None
    for line in source.split("\n"):
        directive = _CPP_CONDITION.match(line)
        if directive:
            name, rest = directive.groups()
            if name in {"if", "ifdef", "ifndef"}:
                depth += 1
                if out is None and name == "if" and rest.strip() == "0":
                    out = depth
            elif out == depth:
                # `#else` compiles the other branch and `#endif` ends this one.
                out = None
                depth -= name == "endif"
                continue
            elif name == "endif":
                depth -= 1
        if out is None:
            kept.append(line)
    return "\n".join(kept)


def statement(code, form, what, **groups):
    """What Qt's code says at the one place that holds `form`.

    `form` is the code as Qt writes it. Its line breaks and spaces are the
    formatter's: two tokens may stand apart or together. `<text>` stands for
    the sentence, which may be written as adjacent literals, and another
    name in angle brackets for the pattern given under it. The code has to
    hold the form exactly once: a condition that changes stops the
    generator, as a statement that moves does.
    """
    groups = {"text": rf"({LITERALS})", **groups}
    pattern = r"\s*".join(
        (
            groups[token[1:-1]]
            if token[0] == "<" and token[1:-1] in groups
            else re.escape(token)
        )
        for token in _CPP_TOKEN.findall(form)
    )
    found = list(re.finditer(pattern, code))
    if len(found) != 1:
        raise ValueError(f"Qt {what} changed; review the shared control")
    return found[0].groups()


def function_of(code, signature, what):
    """The one function `signature` opens, to its closing brace in the first column."""
    opening = list(
        re.finditer(r"\s*".join(map(re.escape, _CPP_TOKEN.findall(signature))), code)
    )
    end = code.find("\n}", opening[0].end()) if len(opening) == 1 else -1
    if end < 0:
        raise ValueError(f"Qt {what} changed; review the shared control")
    return code[opening[0].start() : end + 2]


def calibration_editor_text(root):
    """Words a calibration prompt or editor shows when it cannot go on.

    Frame the rink with no picture: the heading on its canvas, the status
    line, where `{}` stands for the reason, and the reason while the solve's
    snapshot cannot be read. Level the rink in a solve whose snapshot cannot
    be read: what its status line says. For both, the refusal of an answer
    when that snapshot has changed since the prompt opened. For each prompt
    of a solve, the line the window logs when it cannot open the prompt the
    runner announced, and when the answer cannot be written; the run is
    stopped for either. Rink map and goals: the title of the message that
    refuses to open it, and the refusal for a calibration that was never
    leveled.

    The browser says each sentence under the rule Qt says it under. So each
    is read from the whole statement that holds its rule, which Qt's code
    has to hold exactly once: a condition that changes stops the generator,
    as a statement that moves does. The code is read as it is compiled,
    without its comments and without what `#if 0` leaves out, and token by
    token, so that a statement the formatter wraps another way is the same
    statement. One limit stays: the statement is what is held, not what is
    added before or after it.
    """
    crop = code_of((root / (UI + "ProjectionCropDialog.cpp")).read_text())
    leveling = code_of((root / (UI + "RinkLevelingDialog.cpp")).read_text())
    window = code_of((root / (UI + "HStreamWindow.cpp")).read_text())
    heading, status = statement(
        crop,
        """
        void ProjectionCropDialog::previewFailed(const QString& message) {
          canvas_->setPlaceholderMessage( <text> + message );
          setStatus( message + <text> );
        """,
        "crop preview failure",
    )
    # The files a solve's prompt opens on and binds its answer to. The browser
    # reads and binds the same four (interactive.SNAPSHOT_FILES).
    statement(
        leveling,
        """
        const QStringList kInProgressSnapshotFiles = {
            "autooptimiser_out.pto", ".autooptimiser_out.aligned.pto", "left.png", "right.png"};
        """,
        "in-progress snapshot",
    )

    def stopped(code, condition, what):
        # The line is logged, and the pipeline stopped, under this test alone.
        return cpp_string(
            *statement(
                code,
                condition + " { appendLog( <text> ); stopPipeline(); return; }",
                what,
            )
        )

    def not_opened(function, what):
        # A prompt of the solve's staging directory: the path the runner
        # announced, the directory it names, the projection the prompt
        # previews with. Level the rink and Frame the rink hold the same
        # three tests, each in its own function with its own lines.
        body = function_of(
            window, f"void HStreamWindow::{function}(const QString& line) {{", what
        )
        return {
            "path_invalid": stopped(
                body,
                """
                const QByteArray encoded = ready.captured(1).toLatin1();
                if (encoded.size() % 2 != 0)
                """,
                f"{what} path",
            ),
            "directory_invalid": stopped(
                body,
                r"""
                const QByteArray decoded = QByteArray::fromHex(encoded);
                const QString requested_directory = QString::fromUtf8(decoded);
                const QString canonical_directory = QDir(requested_directory).canonicalPath();
                const QString canonical_game = QDir(gameDirectory(active_run_game_id_)).canonicalPath();
                const QFileInfo staging_info(canonical_directory);
                static const QRegularExpression staging_name_pattern(R"(^hstream-stitch-[A-Za-z0-9]{6}$)");
                const QString marker_path = QDir(canonical_directory).filePath("journal_version");
                const QFileInfo marker_info(marker_path);
                QFile marker(marker_path);
                const bool marker_valid = !marker_info.isSymLink() && marker_info.isFile() && marker_info.size() == 2 &&
                    marker.open(QIODevice::ReadOnly) && marker.readAll() == "2\n";
                if (canonical_directory.isEmpty() || canonical_game.isEmpty() || !staging_info.isDir() ||
                    staging_info.dir().canonicalPath() != QDir(canonical_game + "/_hockeymon").canonicalPath() ||
                    !staging_name_pattern.match(staging_info.fileName()).hasMatch() || !marker_valid)
                """,
                f"{what} directory",
            ),
            "projection_invalid": stopped(
                body,
                """
                const auto parsed_projection = hm::stitching::ParseStitchProjection(active_projection_.toStdString());
                if (!parsed_projection.ok())
                """,
                f"{what} projection",
            ),
        }

    def not_returned(response, file, directory, what):
        # The line is logged, and the pipeline stopped, under the test of the
        # answer's own write: its file opened, its bytes written whole, committed.
        written, whole, line = statement(
            window,
            f"""
            QSaveFile {file}(QDir({directory}).filePath("{response}"));
            if (!{file}.open(QIODevice::WriteOnly) || {file}.write(<bytes>) != <bytes>.size() || !{file}.commit()) {{
              appendLog( <text> );
              stopPipeline();
            """,
            what,
            bytes=r"(\w+)",
        )
        if written != whole:
            raise ValueError(f"Qt {what} changed; review the shared control")
        return cpp_string(line)

    mask = function_of(
        window,
        "void HStreamWindow::handleRinkMaskPaintOutput(const QString& line) {",
        "ice mask prompt",
    )
    return {
        "crop_preview_unavailable": cpp_string(heading).strip(),
        "crop_preview_unavailable_status": "{}" + cpp_string(status),
        # Only a solve's prompt reads the solve's snapshot.
        "crop_snapshot_unavailable": cpp_string(
            *statement(
                crop,
                """
                if (in_progress_calibration_) {
                  source_revision_ = RinkLevelingDialog::inProgressSourceRevision(game_directory_);
                  if (!temporary_.isValid() || source_revision_.isEmpty()) {
                    previewFailed( <text> );
                    return;
                  }
                """,
                "crop snapshot failure",
            )
        ),
        # A prompt that opened without a snapshot bound nothing and refuses
        # nothing, and this is a solve's only refusal.
        "crop_calibration_changed": cpp_string(
            *statement(
                crop,
                """
                if (in_progress_calibration_) {
                  if (!source_revision_.isEmpty() &&
                      RinkLevelingDialog::inProgressSourceRevision(game_directory_) != source_revision_) {
                    refuse( <text> );
                    return;
                  }
                } else if (snapshot_ready_) {
                """,
                "crop refusal",
            )
        ),
        # A solve's prompt opens on a copy of the snapshot. Without one it
        # says this and offers nothing but to skip or to cancel; the test
        # before it is the window's to pass.
        "leveling_snapshot_unavailable": cpp_string(
            statement(
                leveling,
                """
                if (in_progress_calibration_) {
                  if (!preview_projection_.has_value()) {
                    load_error_ = <other>;
                    return;
                  }
                  if (!copy_snapshot(kInProgressSnapshotFiles, inProgressSourceRevision(game_directory_))) {
                    load_error_ = <text>;
                    return;
                  }
                """,
                "leveling snapshot failure",
                other=rf"({LITERALS})",
            )[1]
        ),
        # Use angles is refused, and stays disabled, once the snapshot is no
        # longer the one the prompt opened on.
        "leveling_calibration_changed": cpp_string(
            *statement(
                leveling,
                """
                if (in_progress_calibration_) {
                  if (inProgressSourceRevision(game_directory_) != source_revision_) {
                    fail( <text> );
                    accept_button_->setEnabled(false);
                    return;
                  }
                  accept();
                  return;
                }
                """,
                "leveling refusal",
            )
        ),
        **{
            f"{prompt}_{key}": line
            for prompt, function, what in (
                ("leveling", "handleRinkLevelingOutput", "leveling prompt"),
                ("crop", "handleProjectionCropOutput", "crop prompt"),
            )
            for key, line in not_opened(function, what).items()
        },
        # Paint the ice opens on the runner's picture of its own directory.
        "rink_mask_session_invalid": stopped(
            mask,
            r"""
            const QString path = QString::fromUtf8(QByteArray::fromHex(match.captured(1).toLatin1()));
            const QFileInfo dir(path);
            const QFileInfo preview(QDir(path).filePath("paint-preview.png"));
            static const QRegularExpression name(R"(^hstream-field-mask-input-[a-zA-Z0-9]{6}$)");
            if (dir.isSymLink() || !dir.isDir() || !name.match(dir.fileName()).hasMatch() ||
                dir.dir().canonicalPath() != QDir(gameDirectory(active_run_game_id_) + "/_hockeymon").canonicalPath() ||
                preview.isSymLink() || !preview.isFile())
            """,
            "ice mask prompt directory",
        ),
        "rink_mask_preview_dimensions_invalid": stopped(
            mask,
            """
            QImageReader reader(preview.filePath(), "png");
            const QSize size = reader.size();
            if (!size.isValid() || size.width() > 1600 || size.height() > 900)
            """,
            "ice mask prompt picture",
        ),
        # The unpainted picture is optional; one that is there has to be a
        # picture of the same size.
        "rink_mask_source_invalid": cpp_string(
            *statement(
                mask,
                """
                const QFileInfo original(QDir(path).filePath("paint-source.png"));
                if (original.exists() || original.isSymLink()) {
                  QImageReader sourceReader(original.filePath(), "png");
                  if (original.isSymLink() || !original.isFile() || sourceReader.size() != size ||
                      (source = sourceReader.read()).isNull()) {
                    appendLog( <text> );
                    stopPipeline();
                    return;
                  }
                }
                """,
                "ice mask prompt source picture",
            )
        ),
        "leveling_answer_not_returned": not_returned(
            ".rink-leveling-response",
            "response_file",
            "canonical_directory",
            "leveling answer failure",
        ),
        "crop_answer_not_returned": not_returned(
            ".projection-crop-response",
            "response_file",
            "canonical_directory",
            "crop answer failure",
        ),
        "rink_mask_answer_not_returned": not_returned(
            ".rink-mask-paint-response",
            "response",
            "path",
            "ice mask answer failure",
        ),
        # The message that shows what CheckRinkMapSetup answered, not another of the window's.
        "rink_map_title": cpp_string(
            *statement(
                window,
                """
                const auto eligible = CheckRinkMapSetup(directory);
                if (!eligible.ok()) {
                  QMessageBox::information( this, <text>, QString::fromStdString(std::string(eligible.message())) );
                """,
                "rink map refusal title",
            )
        ),
        # The backend that mapped the cameras is asked for first and answered
        # in another sentence. Then: no leveling published with the canvas,
        # and no three angles of the game's own.
        "rink_map_needs_leveling": cpp_string(
            statement(
                code_of((root / (UI + "RinkMapBackend.cpp")).read_text()),
                """
                const auto stitching = config["stitching"];
                const auto framing = stitching && stitching.IsMap() ? stitching["projection_framing"] : YAML::Node();
                const auto rotation = framing && framing.IsMap() ? framing["rotation_degrees"] : YAML::Node();
                const auto provenance = rink::HuginProject::ReadCanvasProvenanceLocked(directory.toStdString());
                if (!provenance.ok() || !provenance->has_value() || (**provenance).mapping_backend != rink::MappingBackend::kNona)
                  return absl::FailedPreconditionError( <other> );
                const bool published_leveling =
                    (**provenance).projection_framing && (**provenance).projection_framing->has_leveling_rotation();
                if (!published_leveling && (!rotation || !rotation.IsSequence() || rotation.size() != 3))
                  return absl::FailedPreconditionError( <text> );
                """,
                "rink map leveling refusal",
                other=rf"({LITERALS})",
            )[1]
        ),
    }


def camera_presentation(root):
    """How each shared camera control is shown: widget, units and help.

    Qt's main window, its Camera Experiments dialog and both browser pages
    build the same widget over the same domain for an id, so this travels
    with the ranges rather than being restated per surface.
    """
    source = (root / "src/libs/tracking/CameraControlSpecs.h").read_text()
    pattern = re.compile(
        r'\{\s*"(?P<id>[^"\n]+)"\s*,'
        r"\s*CameraControlWidget::k(?P<widget>\w+)\s*,"
        r"\s*(?P<display_divisor>\d+)\s*,"
        r'\s*(?P<unit>"(?:[^"\\]|\\.)*")\s*,'
        r'\s*(?P<description>"(?:[^"\\]|\\.)*"(?:\s*"(?:[^"\\]|\\.)*")*)\s*\}'
    )
    result = {}
    for match in pattern.finditer(source):
        entry = match.groupdict()
        result[entry["id"]] = {
            "widget": entry["widget"].lower(),
            "display_divisor": int(entry["display_divisor"]),
            "unit": cpp_string(entry["unit"]),
            "description": cpp_string(entry["description"]),
        }
    if not result:
        raise ValueError(
            "No camera control presentation in CameraControlSpecs.h. A native "
            "tree from before that table cannot generate this contract; check "
            "the checkout's revision before reviewing the browser widgets."
        )
    return result


def camera_specs(root):
    source = (root / "src/libs/tracking/CameraControlSpecs.h").read_text()
    pattern = re.compile(
        r'\{\s*"(?P<id>[^"\n]+)"\s*,\s*"(?P<label>[^"\n]+)"\s*,'
        r"\s*(?P<minimum>-?\d+)\s*,\s*(?P<maximum>-?\d+)\s*,"
        r'\s*default_value\("(?P=id)"\)'
        r'(?:\s*,\s*"(?P<runtime_key>[^"\n]+)"\s*,\s*(?P<divisor>\d+))?\s*\}'
    )
    presentation = camera_presentation(root)
    result = {}
    for match in pattern.finditer(source):
        spec = match.groupdict()
        spec["minimum"] = int(spec["minimum"])
        spec["maximum"] = int(spec["maximum"])
        spec["divisor"] = int(spec["divisor"] or 1)
        if spec["id"] not in presentation:
            raise ValueError(
                f"Camera control {spec['id']} has no shared presentation; "
                "the browser cannot build the widget Qt builds."
            )
        spec.update(presentation[spec["id"]])
        result[spec["id"]] = spec
    if not CAMERA_KEYS.keys() <= result.keys():
        raise ValueError(
            "Qt camera specifications changed; review the canonical mappings."
        )
    if set(presentation) != set(result):
        raise ValueError(
            "Camera control presentation names an unknown control: "
            + ", ".join(sorted(set(presentation) - set(result)))
        )
    return result


def calibration_stages(root):
    source = (root / "src/apps/hstream-ui/HStreamWindow.cpp").read_text()
    table = re.search(r"kCalibrationStages\[\]\s*=\s*\{(.*?)\n\};", source, re.DOTALL)
    if table is None:
        raise ValueError("Qt calibration stages changed; review the progress dialog")
    stages = [
        {"id": stage, "label": label, "activity": activity}
        for stage, label, activity in re.findall(
            r'\{"([^"\n]+)",\s*"([^"\n]+)",\s*"([^"\n]+)"\}', table.group(1)
        )
    ]
    if len(stages) != 8 or len({stage["id"] for stage in stages}) != len(stages):
        raise ValueError("Review the native calibration stage mapping")
    # A calibration-only run omits the ice-surface stage. Qt relabels that row
    # and explains it on hover; the browser shows the same two texts.
    skipped = re.search(
        r'\} else if \(status == "skipped"\) \{.{0,400}?'
        r'label->setText\("([^"\n]+)"\);\s*label->setToolTip\("([^"\n]+)"\);',
        source,
        re.DOTALL,
    )
    rows = [
        stage
        for stage in stages
        if skipped is not None and skipped.group(1).startswith(stage["label"])
    ]
    if len(rows) != 1:
        raise ValueError("Qt's skipped calibration stage changed; review its row")
    rows[0].update(skipped_label=skipped.group(1), skipped_help=skipped.group(2))
    return stages


def tone_specs(root):
    source = (root / "src/libs/program/ToneControls.h").read_text()
    pattern = re.compile(
        r'\{\s*"([^"\n]+)"\s*,\s*"([^"\n]+)"\s*,\s*(\d+)\s*,\s*(\d+)\s*,'
        r'\s*"([^"\n]+)"\s*,\s*(\d+)\s*\}'
    )
    controls = [
        {
            "id": identifier,
            "label": label,
            "minimum": int(lower),
            "maximum": int(upper),
            "property": prop,
            "divisor": int(divisor),
            "step": 1,
        }
        for identifier, label, lower, upper, prop, divisor in pattern.findall(source)
    ]
    if len(controls) != 3 or len({item["id"] for item in controls}) != 3:
        raise ValueError(
            "Native tone specifications changed; review the browser mapping"
        )
    return controls


def rotation_specs(root):
    source = (root / "src/libs/program/RotationControls.h").read_text()
    qt = (root / "src/apps/hstream-ui/HStreamWindow.cpp").read_text()
    table = qt.split("const std::vector<CameraSliderSpec> stitch_controls = {", 1)[
        1
    ].split("\n  };", 1)[0]
    labels = dict(re.findall(r'\{\s*"([^"\n]+)"\s*,\s*"([^"\n]+)"', table))
    controls = [
        {
            "id": identifier,
            "label": labels[identifier],
            "minimum": int(lower),
            "maximum": int(upper),
            "step": 1,
        }
        for identifier, lower, upper in re.findall(
            r'\{\s*"([^"\n]+)"\s*,\s*(-?\d+)\s*,\s*(-?\d+)\s*\}', source
        )
    ]
    if len(controls) != 4 or len({item["id"] for item in controls}) != 4:
        raise ValueError(
            "Native rotation specifications changed; review the browser mapping"
        )
    # Qt owns two independent docks: its post-stitch angle affects the panorama,
    # while the linked edge angles affect the Program crop. Keep this grouping
    # in the generated contract instead of treating one runtime command as one
    # visual control group.
    if (
        "crop_controls(stitch_controls.begin() + 1, stitch_controls.end())" not in qt
        or "rotation_controls = {stitch_controls.front()}" not in qt
        or 'tab_icon("Crop Rotation"), "Crop Rotation"' not in qt
    ):
        raise ValueError("Qt rotation groups changed; review the browser placement")
    for control in controls:
        post_stitch = control["id"] == "Stitch_Rotate_Degrees"
        control["qt_stage"] = "stitched" if post_stitch else "program"
        control["qt_tab"] = "Rotation" if post_stitch else "Crop Rotation"
    return controls


def precision_spec(root):
    source = (root / "src/apps/hstream-ui/HStreamWindow.cpp").read_text()
    match = re.search(
        r'add_mirrored_checkbox\("Use_10_Bit_Grading", "([^"]+)"\)', source
    )
    if not match or "checkbox->setTristate(true)" not in source:
        raise ValueError("Qt precision control changed; review the three-state mapping")
    labels = re.search(r"\(([^/]+) / ([^/]+) / ([^,]+), next run\)", match[1])
    if not labels:
        raise ValueError("Qt precision state labels changed")
    return {
        "label": match[1],
        "choices": dict(zip(("auto", "1", "0"), labels.groups(), strict=True)),
    }


def source_set_contract(root):
    source = (root / "src/apps/hstream-ui/HStreamWindow.cpp").read_text()
    block = source.split("bool is_auto_chapter_file(", 1)[1].split("\n}", 1)[0]
    patterns = {
        name: json.loads(literal)
        for name, literal in re.findall(
            r'static const QRegularExpression (\w+)\(("(?:[^"\\]|\\.)*")\);',
            block,
        )
    }
    if set(patterns) != {"gopro", "insta360", "left_right"}:
        raise ValueError("Native Auto source recognizers changed; review grouping.")
    family = source.split("QString auto_file_family(", 1)[1].split("\n}", 1)[0]
    family_patterns = {
        name: json.loads(literal)
        for name, literal in re.findall(
            r'static const QRegularExpression (\w+)\(("(?:[^"\\]|\\.)*")\);',
            family,
        )
    }
    if family_patterns != patterns:
        raise ValueError("Native Auto grouping differs from its filename admission.")
    slices = {
        name: [int(start), int(length)]
        for name, start, length in re.findall(
            r'return "(gopro|insta360)-" \+ file_name.mid\((\d+), (\d+)\);', family
        )
    }
    if (
        set(slices) != {"gopro", "insta360"}
        or "lr_match.captured(1).toLower()" not in family
    ):
        raise ValueError("Native Auto family identities changed; review grouping.")
    video = source.split("bool is_video_file(", 1)[1].split("\n}", 1)[0]
    extensions = re.findall(r'suffix == "([a-z0-9]+)"', video)
    if not extensions:
        raise ValueError("Native source formats are unavailable.")
    discovery = (root / "src/libs/stitching/VideoDiscovery.h").read_text()
    standalone = re.search(
        r'kStandaloneCameraFilePattern\s*=\s*R"\((.*?)\)";', discovery
    )
    if not standalone or any(
        "hm::stitching::IsStandaloneCameraFile(file_name.toStdString())" not in owner
        for owner in (block, family)
    ):
        raise ValueError("Native standalone camera admission changed; review grouping.")
    return {
        "auto_patterns": patterns,
        "standalone_pattern": standalone[1],
        "family_slices": slices,
        "extensions": extensions,
    }


def detector_catalog(root, baseline):
    source = (root / "src/apps/hstream-ui/DetectorOptions.cpp").read_text()
    match = re.search(r"kPrecisions\{([^}]+)\}", source)
    if not match:
        raise ValueError("Native detector precision catalog changed")
    precisions = re.findall(r'"([^"\n]+)"', match[1])
    choices = {
        "": "Use saved detector configuration",
        **{mode: mode.upper() for mode in precisions},
    }
    models, paths = [], []
    for row in baseline["hstream_ui"]["detector_models"]:
        model = {
            "id": row["id"],
            "label": row["label"],
            "recipes": {},
            "preparation_model": {
                "config_infer_yolov8_hockey": "yolov8m",
                "config_infer_yolov8s_hockey": "yolov8s",
            }.get(row["config_prefix"]),
        }
        for precision in precisions:
            filename = (
                row["config_prefix"]
                + ("" if precision == "fp32" else "_" + precision)
                + ".yaml"
            )
            path = "configs/" + filename
            inference = yaml.safe_load((root / path).read_text())
            model["recipes"][precision] = {
                "config": filename,
                "engine": inference["property"]["model-engine-file"],
            }
            paths.append(path)
        models.append(model)
    configured = baseline["pipeline"]["primary-gie"]["config-file"]
    selected = next(
        (
            {"model": model["id"], "precision": mode}
            for model in models
            for mode, recipe in model["recipes"].items()
            if recipe["config"] == configured
        ),
        None,
    )
    if (
        selected is None
        or not models
        or len({row["id"] for row in models}) != len(models)
    ):
        raise ValueError("Native baseline detector selection is not in its catalog")
    return {"models": models, "precisions": choices, "baseline": selected}, paths


def model_catalog(root):
    source = (root / "src/libs/player_analytics/ModelCatalog.cpp").read_text()
    contracts = [
        json.loads(document)
        for document in re.findall(
            r'R"MODEL\((.*?)\)MODEL"',
            (root / "src/libs/player_analytics/ModelCatalogData.inc").read_text(),
            re.DOTALL,
        )
    ]
    topology = {item["model_id"]: item.get("topology_id") for item in contracts}
    result = {}
    for feature, identifier, label in re.findall(
        r'\{\s*"(pose|jersey|action|team|reid)"\s*,\s*"([^"\n]+)"\s*,\s*"([^"\n]+)"',
        source,
    ):
        result.setdefault(feature, []).append(
            {"id": identifier, "label": label, "topology": topology.get(identifier)}
        )
    if set(result) != {"pose", "jersey", "action", "team", "reid"}:
        raise ValueError("Native model catalog changed; review the model selections.")
    return result


def player_controls(root):
    source = (root / "src/apps/hstream-ui/PlayerAnalyticsControls.cpp").read_text()
    key = r'(?:(kAnalytics) \+ )?"([^"\n]+)"'
    pattern = (
        r"addFlag\(\s*"
        + key
        + r'\s*,\s*(?:kAnalytics \+ "[^"\n]+"|"[^"\n]*"|\{\})\s*,\s*"([^"\n]+)"\s*,\s*"([^"\n]+)"'
    )
    result = {}
    for prefix, suffix, identifier, label in re.findall(pattern, source):
        result[("pipeline.player-analytics." if prefix else "") + suffix] = {
            "qt_control_id": identifier,
            "label": label,
        }
    pattern = r"addModel\(\s*" + key + r'\s*,\s*"([^"\n]+)"\s*,\s*"([^"\n]+)"'
    for prefix, suffix, identifier, label in re.findall(pattern, source):
        result[("pipeline.player-analytics." if prefix else "") + suffix] = {
            "qt_control_id": identifier,
            "label": label,
        }
    for key, identifier, label in (
        ("game.home_is_dark", "playerHomeSide", "Home sweater"),
        (
            "pipeline.player-analytics.pose.rate-hz",
            "playerPoseRate",
            "Pose updates per second / fps",
        ),
        (
            "pipeline.player-analytics.jersey.roi-mode",
            "playerJerseyRoiMode",
            "Jersey crop",
        ),
    ):
        if f'setObjectName("{identifier}")' not in source:
            raise ValueError(
                f"Qt player control {identifier} changed; review its web mapping"
            )
        result[key] = {"qt_control_id": identifier, "label": label}
    return result


def qt_dependencies(root):
    source = (root / "src/apps/hstream-ui/HStreamWindow.cpp").read_text()
    return {
        identifier: {"control": control, "operator": operator, "value": int(value)}
        for identifier, control, operator, value in re.findall(
            r'enable_row\("([^"\n]+)", cameraControlValue\("([^"\n]+)"\) (==|!=|>) (\d+)\);',
            source,
        )
    }


def qt_layout(root):
    source = (root / "src/apps/hstream-ui/HStreamWindow.cpp").read_text()
    main = re.findall(r'preview_tabs_->addTab\([^\n]*, "([^"\n]+)"\);', source)
    camera_count = re.search(
        r"for \(int camera_index = 0; camera_index < (\d+);", source
    )
    camera_title = re.search(
        r'preview_tabs_->addTab\(camera, (?:tab_icon\([^\n]*?\), )?QString\("([^"\n]+)"\)',
        source,
    )
    rotation = source.index("control_tabs->addTab(add_slider_tab(rotation_controls")
    # A tab's text marks mnemonics; the contract has the words the tab shows.
    program = [
        qt_text(label)
        for label in re.findall(
            r'control_tabs->addTab\([^\n]*, "([^"\n]+)"\);', source[:rotation]
        )
    ]
    stitched = [
        qt_text(label)
        for label in re.findall(
            r'control_tabs->addTab\([^\n]*, "([^"\n]+)"\);', source[rotation:]
        )
    ]
    stitched.extend(re.findall(r'add_stitching_tab\("[^"\n]+", "([^"\n]+)"\)', source))
    if (
        len(main) != 3
        or not camera_count
        or not camera_title
        or not program
        or not stitched
    ):
        raise ValueError(
            "Qt workspace tab construction changed; review the browser layout contract."
        )
    main[2:2] = [
        camera_title[1].replace("%1", str(i + 1)) for i in range(int(camera_count[1]))
    ]
    icon_source = (root / "src/apps/hstream-ui/ActionIcons.h").read_text()
    tab_icons = {
        label: icon.lower()
        for label, icon in re.findall(
            r'TabIconSpec\{"([^"\n]+)", ActionIcon::(\w+)\}', icon_source
        )
    }
    if not set(main + program + stitched) <= tab_icons.keys():
        raise ValueError("Every native workspace tab must name its shared action icon.")
    return {
        "main_tabs": main,
        # Hover help of a tab itself, by its label.
        "tab_help": {
            "Pipeline": qt_literal(
                source,
                rf"setTabToolTip\(\s*pipeline_inspector_tab_index_,\s*({LITERALS})\);",
                "Pipeline tab help",
            )
        },
        "camera_experiment_previews": re.findall(
            r's\.preview_tabs->addTab\(tab_icon\("[^"\n]+"\), "([^"\n]+)"\);',
            (root / "src/apps/hstream-ui/CameraExperimentDialog.cpp").read_text(),
        ),
        "stage_tabs": {"program": program, "stitched": stitched},
        "camera_tabs": {
            "controls": ["Optics", "Input"],
            "input_controls": ["Source start", "Flip horizontally", "Flip vertically"],
            "visibility": "selected-sources",
            "order": ["left", "right"],
            "panorama_label": "Panorama",
            "playback": {
                "controls": ["Play camera", "Pause camera", "Stop", "Seek"],
                "timeline": "original-camera-chapters",
                "exclusive": True,
                "leave_tab": "pause",
                "other_work": "destroy-decoder",
                "positions": "per-camera-session",
                "keyboard_seek_seconds": 10,
            },
        },
        "tab_icons": tab_icons,
    }


def projection_parameter_specs(root):
    source = (root / "src/libs/stitching/StitchingAlgorithms.cpp").read_text()
    result = {}
    for projection, table in (
        ("albers-equal-area-conic", "Albers"),
        ("biplane", "Biplane"),
        ("triplane", "Triplane"),
        ("general-panini", "GeneralPanini"),
    ):
        block = re.search(rf"k{table}Parameters = \{{(.*?)\n\}};", source, re.DOTALL)
        if block is None:
            raise ValueError("Native projection parameter table changed")
        definitions = []
        for name, label, minimum, maximum, default, description in re.findall(
            r'\{\s*"([^"\n]+)",\s*"([^"\n]+)",\s*(-?[\d.]+),'
            r'\s*(-?[\d.]+),\s*(-?[\d.]+),\s*((?:"[^"\n]*"\s*)+)\}',
            block.group(1),
        ):
            definitions.append(
                {
                    "name": name,
                    "label": label,
                    "minimum": float(minimum),
                    "maximum": float(maximum),
                    "type": "boolean" if name == "corners" else "number",
                    "description": "".join(
                        json.loads(value)
                        for value in re.findall(r'"[^"\n]*"', description)
                    ),
                }
            )
        if not definitions:
            raise ValueError("Native projection parameters are unavailable")
        result[projection] = definitions
    return result


def stitching_control_policies(root):
    source = (root / "src/libs/stitching/StitchingAlgorithms.cpp").read_text()
    qt = (root / "src/apps/hstream-ui/HStreamWindow.cpp").read_text()
    projections = {
        enum: (name, label)
        for enum, name, label in re.findall(
            r'\{StitchProjection::(\w+),\s*"([^"]+)",\s*"([^"]+)",', source
        )
    }
    body = source.split(
        "absl::StatusOr<double> MaximumStitchProjectionHorizontalFov(", 1
    )[1].split("absl::Status ValidateStitchProjectionHorizontalFov", 1)[0]
    body = re.sub(r"//[^\n]*", "", body)
    fixed = {}
    for cases, maximum in re.findall(
        r"((?:\s*case StitchProjection::\w+:)+)\s*return ([\d.]+);", body
    ):
        for enum in re.findall(r"StitchProjection::(\w+)", cases):
            fixed[projections[enum][0]] = float(maximum)
    linear = {}
    for enum, ceiling, multiplier, offset in re.findall(
        r"case StitchProjection::(kBiplane|kTriplane):\s*return std::min\(([\d.]+),\s*(?:([\d.]+) \* )?parameters\[0\] \+ ([\d.]+)\);",
        body,
    ):
        linear[projections[enum][0]] = {
            "ceiling": float(ceiling),
            "multiplier": float(multiplier or 1),
            "offset": float(offset),
        }

    def numbers(pattern):
        match = re.search(pattern, body)
        if not match:
            raise ValueError("Native dynamic projection limit changed")
        return [float(item) for item in match.groups()]

    panini = {
        "angle": numbers(r"kMaximumProjectionAngle = ([\d.]+) \* kPi / 180.0;")[0],
        "scale": numbers(
            r"compression_scale = \(([\d.]+) - parameters\[0\]\) / ([\d.]+);"
        ),
        "compression": numbers(
            r"compression = ([\d.]+) / \(compression_scale \+ ([\d.]+)\) - ([\d.]+) / ([\d.]+);"
        ),
    }
    fresh = re.search(
        r"projection_fov_controls_projection_\.isEmpty\(\) \? default_projection_framing_\.horizontal_fov : ([\d.]+)",
        qt,
    )
    if not fresh or len(fixed) != 19 or len(linear) != 2:
        raise ValueError("Native projection FOV policy catalog changed")

    def choices(widget):
        found = re.findall(rf'{widget}->addItem\("([^"]+)", "([^"]+)"\);', qt)
        if not found:
            raise ValueError("Native stitching choices changed")
        return {value: label for label, value in found}

    return {
        "projection_labels": {name: label for name, label in projections.values()},
        "fov": {
            "fixed": fixed,
            "linear": linear,
            "general_panini": panini,
            "new_projection": float(fresh[1]),
        },
        "matcher_labels": choices("control_point_matcher_combo_"),
        "backend_labels": choices("mapping_backend_combo_"),
        # The row label as Qt shows it; the field carries its choices and help.
        "renderer_label": canvas_renderer_control(root)["label"],
        "selection_labels": choices("control_point_selection_combo_"),
        "resolution_labels": choices("control_point_resolution_combo_"),
        "fixed_resolutions": dict(
            zip(
                ["akaze-hamming", "loftr", "dedode-lightglue"],
                re.search(
                    r'const QString size = matcher == "akaze-hamming" \? "([^"]+)"\s*: matcher == "loftr"\s*\? "([^"]+)"\s*: "([^"]+)";',
                    qt,
                ).groups(),
                strict=True,
            )
        ),
    }


def canvas_renderer_control(root):
    """The Stitched controls' Map renderer as Qt builds it.

    Its label, its two choices and its hover text are read from the Qt source,
    so the browser shows the same control without restating any of them.
    """
    qt = (root / "src/apps/hstream-ui/HStreamWindow.cpp").read_text()
    choices = {
        value: label
        for label, value in re.findall(
            r'canvas_renderer_combo_->addItem\("([^"\n]+)", "([^"\n]+)"\);', qt
        )
    }
    label = re.search(r'renderer_label = new QLabel\("([^"\n]+)"\);', qt)
    description = re.search(
        r"set_control_help\(\s*canvas_renderer_combo_,\s*"
        r'((?:"(?:[^"\\]|\\.)*"\s*)+)\);',
        qt,
    )
    if list(choices) != ["native", "hugin"] or label is None or description is None:
        raise ValueError("Qt map renderer control changed; review the shared control")
    return {
        "label": label.group(1),
        "choices": choices,
        "description": cpp_string(description.group(1)),
    }


def rink_leveling_controls(root, baseline):
    """The Stitched controls' Rink angles, their reset and Ice mask frame as Qt builds them.

    Labels, ranges, choices and the time field's hover text are read from the
    Qt source and each venue's angles from the baseline, so the browser
    restates none of them.
    """
    qt = (root / "src/apps/hstream-ui/HStreamWindow.cpp").read_text()
    spin = re.search(
        r'spin->setObjectName\(index == 0 \? "([^"\n]+)" : "([^"\n]+)"\);\s*'
        r"spin->setRange\((-?[\d.]+), (-?[\d.]+)\);\s*"
        r"spin->setDecimals\((\d+)\);\s*"
        r"spin->setSingleStep\(([\d.]+)\);\s*"
        r'spin->setSuffix\(QString::fromUtf8\("([^"\n]+)"\)\);',
        qt,
    )
    labels = dict(
        re.findall(r'auto\* (pitch|roll)_label = new QLabel\("([^"\n]+)"\);', qt)
    )
    reset = re.search(
        r"rink_default_button_ = new QPushButton\(action_icon\(ActionIcon::(\w+)\), "
        r'"([^"\n]+)"\);\s*rink_default_button_->setObjectName\("([^"\n]+)"\);',
        qt,
    )
    source = re.search(
        r'loaded_projection_framing_\.rotation_inherited \? "([^"\n]+)" : "([^"\n]+)"\);',
        qt,
    )
    modes = {
        value: label
        for label, value in re.findall(
            r'rink_mask_time_mode_->addItem\("([^"\n]+)", "([^"\n]+)"\);', qt
        )
    }
    identifiers = [
        re.search(rf'{widget}->setObjectName\("([^"\n]+)"\);', qt)
        for widget in ("rink_mask_time_mode_", "rink_mask_time_edit_")
    ]
    mask_label = re.search(r'mask_time_label = new QLabel\("([^"\n]+)"\);', qt)
    placeholder = re.search(
        r'rink_mask_time_edit_->setPlaceholderText\("([^"\n]+)"\);', qt
    )
    description = re.search(
        r"set_control_help\(\s*rink_mask_time_edit_,\s*"
        r'((?:"(?:[^"\\]|\\.)*"\s*)+)\);',
        qt,
    )
    if (
        not all((spin, reset, source, mask_label, placeholder, description))
        or not all(identifiers)
        or set(labels) != {"pitch", "roll"}
        or list(modes) != ["inherit", "auto", "custom"]
    ):
        raise ValueError("Qt rink leveling controls changed; review the shared controls")
    return {
        "angles": {
            "pitch": {"id": spin[1], "label": labels["pitch"]},
            "roll": {"id": spin[2], "label": labels["roll"]},
            "minimum": float(spin[3]),
            "maximum": float(spin[4]),
            "decimals": int(spin[5]),
            "step": float(spin[6]),
            "suffix": spin[7],
        },
        "reset": {"id": reset[3], "icon": reset[1].lower(), "label": reset[2]},
        "source": {"inherited": source[1], "override": source[2]},
        # [yaw, pitch, roll] each venue gives a game that sets no angles of its own.
        "rinks": {
            key: rink["rotation_degrees"]
            for key, rink in baseline["stitching"]["rink_configs"].items()
        },
        "mask_time": {
            "mode_id": identifiers[0][1],
            "time_id": identifiers[1][1],
            "label": mask_label[1],
            "choices": modes,
            "placeholder": placeholder[1],
            "description": cpp_string(description[1]),
        },
    }


def scoreboard_team_editor(root, qt):
    """Read the desktop editor's shared presentation and catalog bounds."""
    team_header = (root / "src/libs/scoreboard/ScoreboardTeams.h").read_text()
    team_dialog = (root / "src/apps/hstream-ui/ScoreboardTeamsDialog.cpp").read_text()
    maximum = re.search(r"kMaximumTeamNameLength = (\d+);", team_header)
    punctuation = re.search(r'std::string_view\("([^"\n]+)"\)\.find\(c\)', team_header)
    limit = re.search(r"kMaximumTeams = (\d+);", team_dialog)
    icon_side = re.search(r"kMaximumTeamIconSide = (\d+);", team_header)
    icon_base64 = re.search(r"kMaximumTeamIconBase64Length = (\d+);", team_header)
    refusals = dict(
        re.findall(
            r'if \(!scoreboard::ValidTeam(Name|Color|Icon)\([^;]+?\n\s*return (?:QString\(\s*)?"([^"]+)"',
            team_dialog,
        )
    )
    button = re.search(
        r'scoreboard_teams_button_\s*=\s*new QPushButton\(action_icon\(ActionIcon::(\w+)\), "([^"]+)"\);\s*'
        r'scoreboard_teams_button_->setObjectName\("([^"]+)"\);\s*'
        r'scoreboard_teams_button_->setToolTip\(\s*"([^"]+)"\);',
        qt,
    )
    if not all((button, maximum, punctuation, limit, icon_side, icon_base64)) or set(refusals) != {
        "Name",
        "Color",
        "Icon",
    }:
        raise ValueError("Review the native scoreboard Teams dialog")
    refusals["Name"] = refusals["Name"].replace("%1", maximum[1])
    patterns = {
        "name": rf"[A-Za-z0-9][A-Za-z0-9{re.escape(punctuation[1])}]{{0,{int(maximum[1]) - 1}}}(?<! )",
        "color": r"#[0-9A-Fa-f]{6}",
        "icon": rf"[A-Za-z0-9_-]{{0,{int(icon_base64[1])}}}",
    }
    return (
        {
            "id": button[3],
            "icon": button[1].lower(),
            "label": button[2],
            "description": button[4],
            "limit": int(limit[1]),
            "icon_side": int(icon_side[1]),
            "icon_base64_limit": int(icon_base64[1]),
        },
        patterns,
        refusals,
    )


def scoreboard_reading_rate_control(root):
    """The Program scoreboard row's readings per second as Qt builds it.

    Its label and hover text are read from the Qt source and its largest value
    from the reader's header, so the browser restates none of them.
    """
    qt = (root / "src/apps/hstream-ui/HStreamWindow.cpp").read_text()
    label = re.search(r'reading_rate_label = new QLabel\("([^"\n]+)"\);', qt)
    description = re.search(
        r"scoreboard_reading_rate_spin_->setToolTip\(\s*"
        r'((?:"(?:[^"\\]|\\.)*"\s*)+)\);',
        qt,
    )
    maximum = re.search(
        r"kMaximumReadingsPerSecond = (\d+);",
        (root / "src/libs/scoreboard/ScoreboardPlacement.h").read_text(),
    )
    if label is None or description is None or maximum is None:
        raise ValueError("Qt readings per second control changed; review the shared control")
    return {
        "label": label.group(1),
        "description": cpp_string(description.group(1)),
        "maximum": int(maximum.group(1)),
    }


def scoreboard_timeline_control(root):
    """The Program scoreboard row's Keep timeline checkbox as Qt builds it."""
    qt = (root / "src/apps/hstream-ui/HStreamWindow.cpp").read_text()
    label = re.search(
        r'scoreboard_timeline_check_ = new QCheckBox\("([^"\n]+)"\);', qt
    )
    description = re.search(
        r"scoreboard_timeline_check_->setToolTip\(\s*"
        r'((?:"(?:[^"\\]|\\.)*"\s*)+)\);',
        qt,
    )
    if label is None or description is None:
        raise ValueError("Qt Keep timeline control changed; review the shared control")
    return {
        "label": label.group(1),
        "description": cpp_string(description.group(1)),
    }


def qt_location(key):
    if key.startswith("stitching."):
        if (
            key == "stitching.max_output_width"
            or "projection" in key
            or key.startswith(("stitching.camera_", "stitching.input_lens."))
        ):
            return "stitched", "Projection"
        if "rink_config" in key or "rink_mask" in key:
            return "stitched", "Rink"
        if "blend" in key:
            return "stitched", "Color & Precision"
        return "stitched", "Alignment"
    if key.startswith("camera.color."):
        return "stitched", "Color & Precision"
    if key.startswith(("pipeline.player-analytics.", "pipeline.tracker.reid")):
        return "program", "Players"
    if key.startswith(("team.", "plot.")) or key == "game.home_is_dark":
        return "program", "Players"
    if key.startswith("runtime."):
        return "program", "Runtime"
    if ".color." in key:
        return "program", "Color"
    if "breakaway_detection" in key or any(
        part in key for part in ("max_speed", "max_accel")
    ):
        return "program", "Motion"
    return "program", "Tracking"


def playback_start_seconds(value):
    if (
        type(value) not in (int, float)
        or not math.isfinite(value)
        or not 0 <= value < 86400
    ):
        raise ValueError("playback.start_seconds must be within one day")
    return value


def generate(root, *, native_revision=None, include_revision=True):
    # Release builders use git archives without .git; the caller supplies the
    # revision recorded by the immutable snapshot, never a nearby checkout.
    if not include_revision:
        native_revision = None
    elif native_revision is None:
        native_revision = subprocess.check_output(
            ["git", "-C", str(root), "rev-parse", "HEAD"], text=True
        ).strip()
    if include_revision and not re.fullmatch(r"[0-9a-f]{40}", native_revision):
        raise ValueError("Native revision must be a full Git commit SHA")
    baseline = yaml.safe_load((root / "configs/baseline.yaml").read_text())
    implicit_policies = re.findall(
        r'return auto_(?:fov|lens)\.value_or\(configuration == "([^"]+)"\);',
        (root / "src/libs/stitching/GameConfig.h").read_text(),
    )
    if len(implicit_policies) != 2 or len(set(implicit_policies)) != 1:
        raise ValueError(
            "Native implicit optics policies changed; review legacy inheritance"
        )
    control_source = (root / "src/libs/common/RuntimeControlConfig.h").read_text()
    runtime_controls = {
        identifier: {
            "path": path,
            "divisor": int(divisor),
            "boolean": boolean == "true",
        }
        for identifier, path, divisor, boolean in re.findall(
            r'\{\s*"([^"\n]+)",\s*"([^"\n]+)",\s*(\d+),\s*(true|false)\s*\}',
            control_source,
        )
    }
    if len(runtime_controls) != 9:
        raise ValueError("Review canonical runtime control mapping")
    fields = []
    specs = camera_specs(root)
    tones = tone_specs(root)
    rotations = rotation_specs(root)
    precision = precision_spec(root)
    models = model_catalog(root)
    players = player_controls(root)
    dependencies = qt_dependencies(root)
    by_key = {key: specs[identifier] for identifier, key in CAMERA_KEYS.items()}

    def value(key):
        node = baseline
        for part in key.split("."):
            node = node[part]
        return node

    experiment_controls = camera_experiment_defaults(specs, value)

    def boolean_value(key):
        try:
            selected = value(key)
        except KeyError as error:
            raise ValueError(f"Missing required baseline value {key}.") from error
        if not isinstance(selected, bool):
            raise TypeError(f"{key} must be a boolean baseline value.")
        return selected

    def add(key, group, default=None, choices=None, minimum=0, maximum=100, label=None):
        if default is None:
            default = value(key)
        kind = (
            "choice"
            if choices
            else (
                "boolean"
                if type(default) is bool
                else "integer" if type(default) is int else "number"
            )
        )
        item = {
            "key": key,
            "group": group,
            "label": label
            or key.split(".")[-1].replace("_", " ").replace("-", " ").capitalize(),
            "type": kind,
            "default": default,
        }
        if choices:
            item["choices"] = choices
        elif kind != "boolean":
            item.update(minimum=minimum, maximum=maximum)
        stage, tab = qt_location(key)
        item.update(qt_stage=stage, qt_tab=tab)
        if key in by_key:
            spec = by_key[key]
            item.update(
                label=spec["label"],
                qt_control_id=spec["id"],
                runtime_key=spec["runtime_key"],
                divisor=spec["divisor"],
                qt_order=list(specs).index(spec["id"]) + 5,
                # The widget Qt builds, so the browser builds the same one.
                # An unbounded count or percentage is typed, not dragged.
                qt_slider=spec["widget"] == "slider",
                widget=spec["widget"],
                display_divisor=spec["display_divisor"],
                unit=spec["unit"],
                description=spec["description"],
            )
            if kind != "boolean":
                item.update(
                    minimum=spec["minimum"] / spec["divisor"],
                    maximum=spec["maximum"] / spec["divisor"],
                    step=1 / spec["divisor"],
                )
        fields.append(item)

    framing = (root / "src/apps/hstream-ui/RinkFramingControls.cpp").read_text()

    def framing_array(name):
        match = re.search(rf"{name}\[\]\s*\{{(.*?)\}};", framing, re.DOTALL)
        if not match:
            raise ValueError("Native rink framing control catalog changed")
        return re.findall(r'"([^"\n]+)"', match.group(1))

    keys, labels, names = (framing_array(name) for name in ("keys", "labels", "names"))
    if len(keys) != 4 or len(labels) != 4 or len(names) != 4:
        raise ValueError("Expected the four native rink framing choices")
    for order, (key, label, identifier) in enumerate(zip(keys, labels, names)):
        full_key = "pipeline.ds-playtracker.private-properties." + key
        default = value(full_key)
        if type(default) is not int or default not in (0, 1):
            raise ValueError("Expected canonical 0/1 rink framing baseline")
        add(full_key, "Rink framing", default=bool(default), label=label)
        fields[-1].update(
            qt_stage="program",
            qt_tab="Rink framing",
            qt_control_id=identifier,
            qt_order=order,
            rink_framing_control=True,
        )

    mini_map_source = (root / "src/apps/hstream-ui/HStreamWindow.cpp").read_text()
    size_section = mini_map_source.split(
        'rink_map_size_combo_->setObjectName("rinkMiniMapSizeCombo");', 1
    )[1].split("rink_map_position_combo_ =", 1)[0]
    sizes = {
        value: label
        for label, value in re.findall(
            r'(?:pair)?\{"([^"]+)", "([^"]+)"\}', size_section
        )
    }
    positions = {
        value: label
        for label, value in re.findall(
            r'rink_map_position_combo_->addItem\("([^"]+)", "([^"]+)"\)',
            mini_map_source,
        )
    }
    if set(sizes) != {"icon", "compact", "standard", "large"} or set(positions) != {
        "upper-right",
        "upper-left",
        "lower-left",
    }:
        raise ValueError("Native mini-map choices changed; review the shared controls")
    preview_rink_map = dict(value("hstream_ui.preview_rink_map"))
    if (
        set(preview_rink_map) != {"enable", "size", "position"}
        or type(preview_rink_map["enable"]) is not bool
        or preview_rink_map["size"] not in sizes
        or preview_rink_map["position"] not in positions
    ):
        raise ValueError("Invalid required preview mini-map baseline")
    for key, label, identifier, choices in (
        (
            "enable",
            "Include rink mini-map in encoded outputs",
            "outputRinkMapCheck",
            None,
        ),
        ("size", "Output map size", "outputRinkMapSizeCombo", sizes),
        ("position", "Output map position", "outputRinkMapPositionCombo", positions),
    ):
        add(
            "output.rink-map." + key,
            "Rink mini-map",
            choices=list(choices) if choices else None,
            label=label,
        )
        fields[-1].update(
            qt_stage="stitched",
            qt_tab="Rink",
            qt_control_id=identifier,
            qt_order=1100 + len(fields),
        )
        if choices:
            fields[-1]["choice_labels"] = choices

    add(
        "rink.scoreboard.position",
        "Program scoreboard",
        choices=["upper-left", "upper-center", "upper-right"],
        label="Scoreboard position",
    )
    fields[-1].update(
        qt_control_id="scoreboardPositionCombo",
        qt_stage="program",
        qt_tab="Runtime",
        choice_labels={
            "upper-left": "Upper left",
            "upper-center": "Upper center",
            "upper-right": "Upper right",
        },
    )

    add(
        "rink.scoreboard.scoreboard_scale",
        "Program scoreboard",
        minimum=0.1,
        maximum=4.0,
        label="Scale (next play)",
    )
    fields[-1].update(
        qt_control_id="scoreboardScaleSpin", qt_stage="program", qt_tab="Runtime"
    )

    for key, member, identifier, label in (
        (
            "rink.scoreboard.display",
            "scoreboard_display_combo_",
            "scoreboardDisplayCombo",
            "Scoreboard (next play)",
        ),
        (
            "rink.scoreboard.readings.layout",
            "scoreboard_layout_combo_",
            "scoreboardLayoutCombo",
            "Arena layout",
        ),
    ):
        choices = {
            value: text
            for text, value in re.findall(
                rf'{member}->addItem\("([^"]+)", "([^"]*)"\)', mini_map_source
            )
        }
        if not choices:
            raise ValueError(f"Missing native choices for {identifier}")
        add(key, "Program scoreboard", choices=list(choices), label=label)
        fields[-1].update(
            qt_control_id=identifier,
            qt_stage="program",
            qt_tab="Runtime",
            choice_labels=choices,
        )
        if key.endswith(".layout"):
            fields[-1]["type"] = "scoreboard_layout"

    team_editor, patterns, refusals = scoreboard_team_editor(root, mini_map_source)
    for side in ("home", "away"):
        for part, pattern in patterns.items():
            key = f"rink.scoreboard.teams.{side}.{part}"
            default = value(key)
            if not isinstance(default, str) or not re.fullmatch(pattern, default):
                raise ValueError(f"Invalid native scoreboard baseline: {key}")
            fields.append(
                {
                    "key": key,
                    "group": "Program scoreboard",
                    "label": f"{side.title()} team {part}",
                    "type": "scoreboard_team",
                    "default": default,
                    "pattern": pattern,
                    "refusal": refusals[part.title()],
                    "qt_stage": "program",
                    "qt_tab": "Runtime",
                    "dialog_button": team_editor["id"],
                }
            )

    reading_rate = scoreboard_reading_rate_control(root)
    add(
        "rink.scoreboard.readings.per_second",
        "Program scoreboard",
        minimum=1,
        maximum=reading_rate["maximum"],
        label=reading_rate["label"],
    )
    fields[-1].update(
        qt_control_id="scoreboardReadingRateSpin",
        qt_stage="program",
        qt_tab="Runtime",
        description=reading_rate["description"],
        # The maximum above is the reader's own bound. Qt lowers it to the frame
        # rate Program plays the selected recording at, rounded up, once it has
        # read that rate; a saved value above it stays. The browser does the same.
        maximum_follows="recording_frame_rate",
    )

    timeline = scoreboard_timeline_control(root)
    add(
        "rink.scoreboard.readings.record",
        "Program scoreboard",
        label=timeline["label"],
    )
    fields[-1].update(
        qt_control_id="scoreboardTimelineCheck",
        qt_stage="program",
        qt_tab="Runtime",
        description=timeline["description"],
        # Qt disables the box while the next playback writes no archive, with
        # the sentence `state_help` has as `scoreboardTimelineCheck.no_archive`
        # for its help, and asks such a playback for no timeline. The browser
        # does the same.
        requires_archive_output=True,
    )

    for key, label, identifier in (
        ("flip_horizontal", "Flip horizontally", "scoreboardFlipHorizontal"),
        ("flip_vertical", "Flip vertically", "scoreboardFlipVertical"),
    ):
        add("rink.scoreboard." + key, "Program scoreboard", label=label)
        fields[-1].update(
            qt_control_id=identifier, qt_stage="program", qt_tab="Runtime"
        )

    # The matcher, the selection and the backend list their choices in the
    # order of the Qt selectors, so both interfaces read the same from the top.
    policies = stitching_control_policies(root)
    if (
        set(policies["matcher_labels"])
        != {"akaze-hamming", "superpoint-lightglue", "dedode-lightglue", "loftr"}
        or list(policies["selection_labels"]) != ["quality-coverage", "legacy"]
        or list(policies["backend_labels"])
        != ["nona", "opencv-magsac", "opencv-affine-ransac"]
    ):
        raise ValueError("Qt stitching choices changed; review the browser validation")
    for key, choices in {
        "control_point_matcher": list(policies["matcher_labels"]),
        "control_point_selection": list(policies["selection_labels"]),
        "control_point_resolution": ["auto", "native", "1k", "2k"],
        "mapping_backend": list(policies["backend_labels"]),
        "projection": re.findall(
            r'\{StitchProjection::\w+,\s*"([^"]+)"',
            (root / "src/libs/stitching/StitchingAlgorithms.cpp").read_text(),
        ),
        "camera_config": list(baseline["stitching"]["camera_configs"]),
    }.items():
        add("stitching." + key, "Stitching and cameras", choices=choices)
    # A render-time choice beside the mapping backend: it is no calibration
    # input, so the browser keeps it out of every key list that recalibrates.
    renderer = canvas_renderer_control(root)
    if value("stitching.canvas_renderer") not in renderer["choices"]:
        raise ValueError("Baseline stitching.canvas_renderer is not a Qt choice")
    add(
        "stitching.canvas_renderer",
        "Stitching and cameras",
        choices=list(renderer["choices"]),
        label=renderer["label"],
    )
    fields[-1].update(
        qt_control_id="canvasRendererCombo",
        choice_labels=renderer["choices"],
        description=renderer["description"],
    )
    rink_config = value("stitching.rink_config")
    add(
        "stitching.rink_config",
        "Stitching and cameras",
        "" if rink_config is None else rink_config,
        ["", *baseline["stitching"]["rink_configs"]],
    )
    # Qt lists each venue by its display name, after the entry for none.
    fields[-1]["choice_labels"] = {
        "": qt_literal(
            (root / (UI + "HStreamWindow.cpp")).read_text(),
            rf"rink_configuration_combo_->addItem\(({LITERAL}), QString\(\)\);",
            "rink selector",
        ),
        **{
            key: rink["display_name"]
            for key, rink in baseline["stitching"]["rink_configs"].items()
        },
    }
    # Qt's Ice mask frame: null inherits the selected rink's time, then the
    # default; "auto" or a signed time is this game's own choice.
    rink_leveling = rink_leveling_controls(root, baseline)
    fields.append(
        {
            "key": "stitching.rink_mask_frame_time",
            "group": "Stitching and cameras",
            "label": rink_leveling["mask_time"]["label"],
            "type": "mask_time",
            "default": value("stitching.rink_mask_frame_time"),
            "composite_control": True,
            "qt_stage": "stitched",
            "qt_tab": "Rink",
            "qt_control_id": rink_leveling["mask_time"]["mode_id"],
        }
    )
    add(
        "stitching.control_point_limit",
        "Stitching and cameras",
        label="Control points",
        minimum=10,
        maximum=5000,
    )
    add(
        "stitching.calibration_frame_count",
        "Stitching and cameras",
        minimum=1,
        maximum=16,
    )
    add("stitching.run_autooptimizer", "Stitching and cameras")
    for key, label in (
        ("epipolar_ransac", "Epipolar RANSAC"),
        ("homography_consistency", "Homography consistency"),
    ):
        add(
            "stitching.control_point_filtering." + key,
            "Stitching and cameras",
            label=label,
        )
    optics = baseline["stitching"]["camera_configs"]["manual"]
    for axis, maximum in (("horizontal", 359.999), ("vertical", 180)):
        add(
            f"stitching.camera_fov.{axis}_fov",
            "Manual camera optics",
            float(optics[f"{axis}_fov"]),
            minimum=0.001,
            maximum=maximum,
            label=f"Camera {axis} field of view (degrees)",
        )
    for key, choices in (
        ("projection", ["rectilinear", "full-frame-fisheye"]),
        ("optimization", ["auto", "refine", "fixed"]),
    ):
        add(
            f"stitching.input_lens.{key}",
            "Manual camera optics",
            optics["input_lens"][key],
            choices,
        )
    for key, limit, label in (
        ("distortion", 1, "Lens distortion (a, b, c)"),
        ("center_offset", 0.5, "Optical center offsets (fractions of width, height)"),
    ):
        values = optics["input_lens"][key]
        fields.append(
            {
                "key": f"stitching.input_lens.{key}",
                "group": "Manual camera optics",
                "label": label,
                "type": "vector",
                "default": values,
                "minimum": [-limit] * len(values),
                "maximum": [limit] * len(values),
            }
        )
    add(
        "stitching.blend_feather_fraction",
        "Stitching and cameras",
        label="Feather width",
        minimum=0,
        maximum=1,
    )
    add("stitching.max_blend_levels", "Stitching and cameras", minimum=1, maximum=16)
    add("stitching.projection_framing.auto_fov", "Projection")
    add(
        "stitching.projection_framing.horizontal_fov",
        "Projection",
        minimum=0.01,
        maximum=360,
    )
    fields[-1]["type"] = "number"
    add("stitching.projection_framing.auto_canvas", "Projection")
    add("stitching.projection_framing.auto_crop", "Projection")
    width = value("stitching.max_output_width")
    add(
        "stitching.max_output_width",
        "Projection",
        0 if width is None else int(width),
        minimum=0,
        maximum=2147483647,
        label="Max stitched width",
    )
    projection_specs = projection_parameter_specs(root)
    for projection, values in baseline["stitching"]["projection_parameters"].items():
        parameters = projection_specs[projection]
        if len(parameters) != len(values):
            raise ValueError("Native projection defaults and parameters differ")
        fields.append(
            {
                "key": f"stitching.projection_parameters.{projection}",
                "group": "Projection",
                "label": projection.replace("-", " ").title() + " parameters",
                "type": "vector",
                "default": values,
                "minimum": [item["minimum"] for item in parameters],
                "maximum": [item["maximum"] for item in parameters],
                "components": parameters,
            }
        )
    add(
        "stitching.sync_method",
        "Stitching and cameras",
        choices=["auto", "audio", "imu"],
    )

    def scalars(node, prefix, group):
        for name, val in node.items():
            key = prefix + "." + name
            if key in {
                "rink.camera.zoom_in_aggressiveness",
                "rink.camera.follower_box_scale_width",
                "rink.camera.follower_box_scale_height",
                "rink.camera.fixed_edge_rotation_angle",
                "rink.camera.motion_overrides",
                "rink.camera.motion_reference",
                # The planned camera's switch is the look_ahead_camera entry
                # below; its tuning has no control in either interface.
                "rink.camera.look_ahead",
            }:
                continue
            if isinstance(val, dict):
                scalars(val, key, group)
            elif type(val) in (bool, int, float):
                low, high = (-10, 10) if "exposure" in name else (0, 200)
                add(key, group, minimum=low, maximum=high)

    for identifier in (
        "Apply_To_Fast_Box",
        "Apply_To_Follower_Box",
        "Max_Speed_X_x10",
        "Max_Speed_Y_x10",
        "Max_Accel_X_x10",
        "Max_Accel_Y_x10",
    ):
        spec = specs[identifier]
        add(
            runtime_controls[identifier]["path"],
            "Tracking and motion",
            default=(
                value(runtime_controls[identifier]["path"])
                if runtime_controls[identifier]["boolean"]
                else float(value(runtime_controls[identifier]["path"]))
            ),
            minimum=spec["minimum"] / runtime_controls[identifier]["divisor"],
            maximum=spec["maximum"] / runtime_controls[identifier]["divisor"],
            label=spec["label"],
        )
        fields[-1].update(
            divisor=runtime_controls[identifier]["divisor"],
            qt_control_id=identifier,
            qt_stage="program",
            qt_tab="Motion" if identifier.startswith("Max_") else "Tracking",
            qt_order=list(specs).index(identifier) + 5,
            # The same widget, units and help the other loop carries, so no
            # control in `fields` is missing what its neighbours have. Frame
            # scale and zoom reach the browser through `camera_controls`
            # instead and carry it there.
            qt_slider=spec["widget"] == "slider",
            widget=spec["widget"],
            display_divisor=spec["display_divisor"],
            unit=spec["unit"],
            description=spec["description"],
        )
        if spec["maximum"] == 1:
            fields[-1]["qt_toggle"] = True

    scalars(baseline["rink"]["camera"], "rink.camera", "Tracking and motion")
    scalars(baseline["rink"]["tracking"], "rink.tracking", "Tracking and motion")
    scalars(baseline["plot"], "plot", "Overlays")
    scalars(baseline["camera"]["color"], "camera.color", "Input color")
    fields.append(
        {
            "key": "rink.camera.fixed_edge_rotation_angle",
            "group": "Rotation",
            "label": "Fixed-edge rotation",
            "type": "rotation",
            "default": value("rink.camera.fixed_edge_rotation_angle"),
            "composite_control": True,
            "qt_stage": "program",
            "qt_tab": "Crop Rotation",
        }
    )
    add(
        "runtime.gpu_memory_profile",
        "GPU and analytics",
        value("runtime.gpu_memory_profile"),
        ["auto", "standard", "low"],
        label="GPU memory",
    )
    runtime_source = (root / "src/apps/hstream-ui/HStreamWindow.cpp").read_text()
    labels = {
        value: label
        for label, value in re.findall(
            r'gpu_memory_profile_combo_->addItem\("([^"\n]+)", "([^"\n]+)"\)',
            runtime_source,
        )
    }
    if set(labels) != {"standard", "low"}:
        raise ValueError("Qt GPU memory choices changed; review session semantics")
    fields[-1].update(
        session_control=True,
        qt_stage="program",
        qt_tab="Runtime",
        qt_control_id="gpuMemoryProfileCombo",
        choice_labels=labels,
    )
    add(
        "pipeline.primary-gie.tiled-inference.enable",
        "Detection",
        maximum=1,
        label="Two-tile detection (next run)",
    )
    fields[-1].update(
        qt_stage="program",
        qt_tab="Detection",
        qt_control_id="tiledDetectionCheck",
        qt_order=2,
        qt_toggle=True,
    )
    for feature in ("pose", "jersey", "action"):
        add(
            f"pipeline.player-analytics.{feature}.enable",
            "GPU and analytics",
            False,
            label={
                "pose": "Estimate pose",
                "jersey": "Read jersey numbers",
                "action": "Recognize activities",
            }[feature],
        )
    add(
        "pipeline.player-analytics.jersey.roi-mode",
        "GPU and analytics",
        "bbox",
        ["bbox", "pose"],
    )
    add(
        "pipeline.tracker.reid-enable",
        "GPU and analytics",
        False,
        label="Appearance matching",
    )
    for feature, selections in models.items():
        key = (
            "pipeline.tracker.reid-model"
            if feature == "reid"
            else f"pipeline.player-analytics.{feature}.model"
        )
        add(
            key,
            "GPU and analytics",
            selections[0]["id"],
            [model["id"] for model in selections] + ["custom"],
            label={"reid": "Appearance", "action": "Activity"}.get(
                feature, feature.capitalize()
            )
            + " model",
        )
        fields[-1]["choice_labels"] = {
            **{model["id"]: model["label"] for model in selections},
            "custom": "Custom…",
        }
    fields.append(
        {
            "key": "game.home_is_dark",
            "group": "GPU and analytics",
            "label": "Home sweater",
            "type": "nullable_boolean",
            "default": value("game.home_is_dark"),
            "choices": ["", "true", "false"],
            "choice_labels": {
                "": "Not set (badges read DARK and LIGHT)",
                "true": "Home wears dark",
                "false": "Home wears light",
            },
        }
    )
    fields.append(
        {
            "key": "pipeline.player-analytics.pose.rate-hz",
            "group": "GPU and analytics",
            "label": "Pose updates per second / fps",
            "type": "rate",
            "default": value("pipeline.player-analytics.pose.rate-hz"),
            "minimum": 0,
            "maximum": 240,
        }
    )
    add("team.enabled", "GPU and analytics", label="Label home and away")
    add(
        "pipeline.player-analytics.pose.continuous-drawing",
        "GPU and analytics",
        label="Keep pose visible between updates",
    )
    for spec in tones:
        key = runtime_controls[spec["id"]]["path"]
        add(
            key,
            "Tone controls",
            default=(float(value(key)) if spec["divisor"] > 1 else value(key)),
            minimum=spec["minimum"] / spec["divisor"],
            maximum=spec["maximum"] / spec["divisor"],
            label=spec["label"],
        )
        fields[-1].update(
            divisor=spec["divisor"],
            qt_control_id=spec["id"],
            qt_stage="program",
            qt_tab="Color",
            qt_order={
                "Bring_Up_Shadows": 0,
                "Exposure_x100": 1,
                "Lift_Shadow_Black_Point": 2,
            }[spec["id"]],
            qt_slider=spec["maximum"] != 1,
            qt_toggle=spec["maximum"] == 1,
            tone_control=True,
            qt_mirror_order={
                "Bring_Up_Shadows": 0,
                "Lift_Shadow_Black_Point": 1,
                "Exposure_x100": 2,
            }[spec["id"]],
        )
        if spec["maximum"] == 1:
            fields[-1]["enabled_when"] = {
                "control": "Bring_Up_Shadows",
                "operator": ">",
                "value": 0,
            }
    precision_key = "pipeline.hmstitcher.properties.high-bit-depth"
    precision_default = str(value(precision_key)).strip().lower()
    precision_default = {"true": "1", "false": "0"}.get(
        precision_default, precision_default
    )
    if precision_default not in precision["choices"]:
        raise ValueError("Baseline precision must be auto, true, false, 1, or 0")
    add(
        precision_key,
        "Tone controls",
        default=precision_default,
        choices=list(precision["choices"]),
        label=precision["label"],
    )
    fields[-1].update(
        qt_control_id="Use_10_Bit_Grading",
        qt_stage="program",
        qt_tab="Color",
        qt_order=3,
        qt_mirror_order=3,
        qt_tristate=True,
        choice_labels=precision["choices"],
    )
    # These five reach the form through their canonical rink.tracking keys
    # rather than the camera-control mapping, so only their order and bound
    # live here. The label is the shared one, or the browser's Program page
    # would read differently from Qt and from its own Camera Experiments.
    tracking_extras = {
        "rink.tracking.cam_ignore_referees": ("Ignore_Referees", 2, None),
        "rink.tracking.cam_ignore_goalies": ("Ignore_Goalies", 3, None),
        "rink.tracking.cam_ignore_largest_count": (
            "Ignore_Largest_Count",
            0,
            2147483647,
        ),
        "rink.tracking.cam_ignore_oversized": ("Ignore_Oversized_Players", 1, None),
        "rink.tracking.cam_oversized_percent": (
            "Oversized_Player_Percent",
            4,
            1.7976931348623157e308,
        ),
    }
    # Vector fields have the same location metadata as scalar controls.
    for field in fields:
        if field["key"] in players:
            field.update(players[field["key"]])
        if field["key"] in tracking_extras:
            identifier, order, maximum = tracking_extras[field["key"]]
            shown = specs[identifier]
            field.update(
                qt_control_id=identifier,
                label=shown["label"],
                qt_order=order,
                widget=shown["widget"],
                display_divisor=shown["display_divisor"],
                unit=shown["unit"],
                description=shown["description"],
            )
            if maximum is not None:
                field.update(minimum=0, maximum=maximum)
            if identifier == "Oversized_Player_Percent":
                field["type"] = "number"
            if identifier == "Ignore_Largest_Count" and not value(
                "rink.tracking.cam_ignore_largest"
            ):
                field["default"] = 0
        if "qt_stage" not in field:
            field["qt_stage"], field["qt_tab"] = qt_location(field["key"])
        if field.get("qt_control_id") in dependencies:
            field["enabled_when"] = dependencies[field["qt_control_id"]]
    # The Qt control that edits each of these fields. A field that names a Qt
    # control takes its label from the words Qt shows on or beside that
    # control, read where the control is built and kept exactly (a row whose
    # label ends in a colon keeps it), so that either interface's label can
    # be checked against this contract.
    window = qt_source(root / (UI + "HStreamWindow.cpp"))
    lens = qt_source(root / (UI + "InputLensWidget.cpp"))
    shown_by = {
        "rink.scoreboard.position": (window, "scoreboardPositionCombo"),
        "rink.scoreboard.scoreboard_scale": (window, "scoreboardScaleSpin"),
        "output.rink-map.enable": (window, "outputRinkMapCheck"),
        "output.rink-map.size": (window, "outputRinkMapSizeCombo"),
        "output.rink-map.position": (window, "outputRinkMapPositionCombo"),
        "stitching.control_point_matcher": (window, "controlPointMatcherCombo"),
        "stitching.control_point_selection": (window, "controlPointSelectionCombo"),
        "stitching.control_point_resolution": (window, "controlPointResolutionCombo"),
        "stitching.mapping_backend": (window, "mappingBackendCombo"),
        "stitching.projection": (window, "stitchProjectionCombo"),
        "stitching.camera_config": (window, "stitchCameraConfigurationCombo"),
        "stitching.canvas_renderer": (window, "canvasRendererCombo"),
        "stitching.rink_config": (window, "stitchRinkConfigurationCombo"),
        "stitching.control_point_limit": (window, "controlPointsSpin"),
        "stitching.calibration_frame_count": (window, "calibrationFrameCountSpin"),
        "stitching.run_autooptimizer": (window, "runAutooptimizerCheck"),
        "stitching.control_point_filtering.epipolar_ransac": (
            window,
            "epipolarRansacCheck",
        ),
        "stitching.control_point_filtering.homography_consistency": (
            window,
            "homographyConsistencyCheck",
        ),
        "stitching.camera_fov.horizontal_fov": (window, "cameraHorizontalFovSpin"),
        "stitching.camera_fov.vertical_fov": (window, "cameraVerticalFovSpin"),
        "stitching.input_lens.projection": (lens, "inputLensProjectionCombo"),
        "stitching.input_lens.optimization": (lens, "inputLensOptimizationCombo"),
        "stitching.blend_feather_fraction": (window, "blendFeatherFractionSpin"),
        "stitching.projection_framing.auto_fov": (window, "projectionAutoFovCheck"),
        "stitching.projection_framing.horizontal_fov": (
            window,
            "projectionHorizontalFovSpin",
        ),
        "stitching.projection_framing.auto_canvas": (
            window,
            "projectionAutoCanvasCheck",
        ),
        "stitching.projection_framing.auto_crop": (window, "projectionAutoCropCheck"),
        "stitching.max_output_width": (window, "stitchMaxOutputWidthSpin"),
        # One check box in Qt for a three-valued key: checked is imu or auto.
        "stitching.sync_method": (window, "gyroSyncCheck"),
        "runtime.gpu_memory_profile": (window, "gpuMemoryProfileCombo"),
        "pipeline.primary-gie.tiled-inference.enable": (window, "tiledDetectionCheck"),
    }
    by_field = {field["key"]: field for field in fields}
    for key, (source, identifier) in shown_by.items():
        by_field[key].update(qt_control_id=identifier, label=source.label(identifier))
    # The scoreboard row builds these four through a function that names them.
    qt = (root / (UI + "HStreamWindow.cpp")).read_text()
    built = dict(
        (identifier, label)
        for label, identifier in re.findall(
            r'add_(?:choice|flip)\(\s*(?:scoreboard_flips_\[\d\], )?"([^"\n]+)",\s*"(\w+)"',
            qt,
        )
    )
    for key in ("display", "readings.layout", "flip_horizontal", "flip_vertical"):
        field = by_field["rink.scoreboard." + key]
        if field["qt_control_id"] not in built:
            raise ValueError("Qt scoreboard row changed; review the shared control")
        field["label"] = built[field["qt_control_id"]]
    # The path a custom arena layout is typed into, beside its selector.
    by_field["rink.scoreboard.readings.layout"]["custom_path"] = {
        "qt_control_id": "scoreboardLayoutPath",
        "label": window.label("scoreboardLayoutPath"),
    }
    # The Qt control of each number of the two lens vectors: name, label, help.
    lens_numbers = lens_controls(root)
    by_field["stitching.input_lens.distortion"]["controls"] = lens_numbers[:3]
    by_field["stitching.input_lens.center_offset"]["controls"] = lens_numbers[3:]
    crop_source = (root / (UI + "PlayerAnalyticsControls.cpp")).read_text()
    crops = {
        selected: label
        for label, selected in re.findall(
            r'roi->addItem\("([^"\n]+)", "([^"\n]+)"\);', crop_source
        )
    }
    crop = by_field["pipeline.player-analytics.jersey.roi-mode"]
    if list(crops) != crop["choices"]:
        raise ValueError("Qt jersey crop choices changed; review the shared control")
    crop["choice_labels"] = crops
    # Hover help, exactly as Qt shows it: a slider row's with the sentence the
    # main window appends, a mirrored Color control's for each of its two
    # places, any other control's by its object name.
    row_help, mirror_help = slider_row_help(root, specs)
    shared_help = control_help(root, specs)
    for group in (specs.values(), tones, rotations):
        for control in group:
            control["help"] = row_help[control["id"]]
            if control["id"] in mirror_help:
                control["mirror_help"] = mirror_help[control["id"]]
    for field in fields:
        identifier = field.get("qt_control_id")
        if identifier in row_help:
            field["help"] = row_help[identifier]
            if identifier in mirror_help:
                field["mirror_help"] = mirror_help[identifier]
        elif identifier in shared_help:
            field["help"] = shared_help[identifier]
    experiment_help = qt_literal(
        (root / (UI + "CameraExperimentDialog.cpp")).read_text(),
        rf"const QString help = QString::fromLatin1\(presentation\.description\) \+\s*({LITERALS});",
        "camera experiment override help",
    )
    sources = [
        "configs/baseline.yaml",
        "src/libs/common/RuntimeControlConfig.h",
        "src/apps/hstream-ui/ScoreboardCameraDialog.cpp",
        "src/libs/scoreboard/CameraConfig.cpp",
        "src/libs/scoreboard/ScoreboardPlacement.h",
        "src/libs/scoreboard/ScoreboardTeams.h",
        "src/libs/stitching/VideoDiscovery.cpp",
        "src/libs/common/GameStorage.h",
        "src/libs/common/GameStorage.cpp",
        "src/apps/hstream-ui/CameraControlSpecs.h",
        "src/apps/hstream-ui/RinkFramingControls.cpp",
        "src/libs/tracking/CameraControlSpecs.h",
        "src/libs/program/ToneControls.h",
        "src/libs/program/ToneControls.cpp",
        "src/libs/program/RotationControls.h",
        "src/libs/program/RotationControls.cpp",
        "src/apps/hstream-ui/PlayerAnalyticsControls.cpp",
        "src/libs/stitching/StitchingAlgorithms.cpp",
        "src/libs/stitching/InputLens.cpp",
        "src/libs/stitching/ControlPointMatcher.cpp",
        "src/libs/stitching/GameConfig.cpp",
        "src/libs/stitching/GameConfig.h",
        "src/libs/player_analytics/ModelCatalog.cpp",
        "src/libs/player_analytics/ModelCatalogData.inc",
        "src/libs/player_analytics/Config.cpp",
        "src/libs/player_analytics/Types.h",
        "src/libs/player_analytics/PreparedModelValidation.cpp",
    ]

    def time_seconds(key):
        text = value(key)
        if not isinstance(text, str) or not re.fullmatch(
            r"(?:[01][0-9]|2[0-3]):[0-5][0-9]:[0-5][0-9](?:\.[0-9]{3})?", text
        ):
            raise ValueError(f"{key} must be HH:MM:SS or HH:MM:SS.mmm.")
        selected = time.fromisoformat(text)
        if selected.microsecond % 1000 or selected.tzinfo is not None:
            raise ValueError(f"{key} must match Qt's millisecond time editor.")
        milliseconds = (
            (selected.hour * 60 + selected.minute) * 60 + selected.second
        ) * 1000 + selected.microsecond // 1000
        return milliseconds / 1000

    detectors, detector_sources = detector_catalog(root, baseline)
    sources.extend(detector_sources)
    highlight_base_name = value("hstream_ui.highlights.base_name")
    if not isinstance(highlight_base_name, str) or not re.fullmatch(
        r"[A-Za-z0-9][A-Za-z0-9 _-]{0,63}", highlight_base_name
    ):
        raise ValueError(
            "Invalid native hstream_ui.highlights.base_name baseline value"
        )
    int8_samples = value("hstream_ui.int8_preparation.samples")
    int8_source = "src/apps/hstream-ui/Int8PreparationDialog.cpp"
    sources.extend([int8_source, "src/apps/hstream-ui/Int8PreparationDialog.h"])
    bounds = re.search(
        r"count_->setRange\((\d+), (\d+)\)", (root / int8_source).read_text()
    )
    if bounds is None:
        raise ValueError("Native INT8 preparation bounds are unavailable")
    minimum, maximum = map(int, bounds.groups())
    if type(int8_samples) is not int or not minimum <= int8_samples <= maximum:
        raise ValueError(
            "Invalid native hstream_ui.int8_preparation.samples baseline value"
        )
    replay_source = "src/apps/hstream-ui/TelemetryReplayControls.cpp"
    sources.extend([replay_source, "src/apps/hstream-ui/TelemetryReplayControls.h"])
    replay_modes = [
        {"value": value, "label": label}
        for label, value in re.findall(
            r'mode_->addItem\("([^"]+)", "([^"]+)"\)',
            (root / replay_source).read_text(),
        )
    ]
    if {item["value"] for item in replay_modes} != {"off", "detections", "tracks"}:
        raise ValueError("Native telemetry reuse choices are unavailable")
    # The look-ahead camera's checkbox sits with the observation source: a camera
    # is planned only over a recording's tracks. Its texts are Qt's.
    replay_text = (root / replay_source).read_text()
    look_ahead_text = re.search(
        r'look_ahead_ = new QCheckBox\("([^"\n]+)", this\);', replay_text
    )
    look_ahead_row = re.search(
        r'form->addRow\("([^"\n]+)", look_ahead_\);', replay_text
    )
    look_ahead_help = re.search(
        r"look_ahead_->setToolTip\(\s*" r'((?:"(?:[^"\\]|\\.)*"\s*)+)\);',
        replay_text,
    )
    # What Qt's status text gains while a camera is planned, and what refuses
    # a planned camera beside rink-aware framing.
    look_ahead_sentences = {
        name: re.search(
            r"constexpr char " + name + r"\[\] =\s*"
            r'((?:"(?:[^"\\]|\\.)*"\s*)+);',
            replay_text,
        )
        for name in ("kPlannedCameraStatus", "kCameraConflict")
    }
    look_ahead_default = value("rink.camera.look_ahead.enabled")
    if (
        look_ahead_text is None
        or look_ahead_row is None
        or look_ahead_help is None
        or None in look_ahead_sentences.values()
        or type(look_ahead_default) is not bool
    ):
        raise ValueError("Native look-ahead camera control is unavailable")
    return {
        "telemetry_reuse_modes": replay_modes,
        "look_ahead_camera": {
            "key": "rink.camera.look_ahead.enabled",
            "default": look_ahead_default,
            "label": look_ahead_row.group(1),
            "text": look_ahead_text.group(1),
            "description": cpp_string(look_ahead_help.group(1)),
            "planned_status": cpp_string(
                look_ahead_sentences["kPlannedCameraStatus"].group(1)
            ),
            "rink_framing_conflict": cpp_string(
                look_ahead_sentences["kCameraConflict"].group(1)
            ),
            "requires_telemetry_reuse_mode": "tracks",
            "qt_control_id": "lookAheadCameraCheck",
        },
        "int8_preparation": {
            "samples": int8_samples,
            "minimum": minimum,
            "maximum": maximum,
            "play_when_ready": boolean_value(
                "hstream_ui.int8_preparation.play_when_ready"
            ),
        },
        "version": 1,
        "native_revision": native_revision,
        "sources": {
            name: hashlib.sha256((root / name).read_bytes()).hexdigest()
            for name in sources
        },
        "fields": fields,
        "basic_defaults": {
            "output_label": value("output.label"),
            "network_routes": value("hstream_ui.network_routes"),
            "archive_routes": value("hstream_ui.archive_routes"),
            "export_archive_routes": value("hstream_ui.export_archive_routes"),
            "start_seconds": playback_start_seconds(value("playback.start_seconds")),
            "calibration_seconds": time_seconds("stitching.stitch_frame_time"),
            "crop": boolean_value("hstream_ui.show_crop_dialog"),
            "paint_rink_mask": boolean_value("hstream_ui.paint_rink_mask"),
            "leveling": boolean_value("hstream_ui.show_leveling_dialog"),
            "scoreboard": boolean_value("hstream_ui.show_scoreboard_dialog"),
            "playback_realtime": value("playback.realtime"),
            "blend": value("stitching.blend_mode"),
            "rotation": value("stitching.post_stitch_rotate_degrees"),
            "zoom": value("rink.camera.zoom_in_aggressiveness"),
            "frame_scale": value("rink.camera.follower_box_scale_width"),
            "telemetry": value("telemetry.enabled"),
            "telemetry_reuse_mode": value("telemetry.reuse.mode"),
            "telemetry_reuse_artifact": value("telemetry.reuse.database"),
            "telemetry_reuse_run": value("telemetry.reuse.run_id"),
        },
        "runtime_control_keys": runtime_controls,
        "camera_controls": list(specs.values()),
        "tone_controls": tones,
        "rotation_controls": rotations,
        "calibration_stages": calibration_stages(root),
        "highlight_defaults": {"base_name": highlight_base_name},
        "scoreboard_team_editor": team_editor,
        "scoreboard_camera_defaults": baseline["rink"]["scoreboard"]["camera"],
        "scoreboard_rink_mask_defaults": {
            "selection": baseline["stitching"]["rink_mask_frame_time_default"],
            "limits": baseline["stitching"]["rink_mask_input"],
            "rink_selections": {key: rink["rink_mask_frame_time"] for key, rink in baseline["stitching"]["rink_configs"].items() if rink.get("rink_mask_frame_time") is not None},
        },
        "rink_leveling": rink_leveling,
        "stitching_experiments": baseline["hstream_ui"]["stitching_experiments"],
        "workflow_defaults": {
            key: baseline["workflow"][key]
            for key in (
                "max_parallel",
                "poll_interval_ms",
                "command_timeout_seconds",
                "shutdown_timeout_seconds",
                "observer_timeout_seconds",
                "metadata_resources",
                "setup",
            )
        },
        "stitching_camera_profiles": baseline["stitching"]["camera_configs"],
        "stitching_input_cameras": baseline["stitching"]["input_cameras"],
        "stitching_input_start_times": baseline["stitching"]["input_start_times"],
        "stitching_control_policies": policies,
        "stitching_camera_automation": {
            **baseline["stitching"]["camera_automation"],
            "implicit_automatic_configuration": implicit_policies[0],
        },
        "camera_experiments": {
            **baseline["camera_experiments"],
            "controls": experiment_controls,
        },
        "camera_experiment_controls": [
            {
                **item,
                # The dialog's own sentence follows the shared description.
                "help": item["description"] + experiment_help,
                "group": (
                    "Players"
                    if item["id"].startswith(("Ignore_", "Oversized_"))
                    else (
                        "Motion"
                        if item["id"].startswith(
                            ("Max_", "Overshoot_", "Post_Nonstop_", "Breakaway_")
                        )
                        else "Tracking"
                    )
                ),
                "default": experiment_controls[item["id"]],
                "maximum": (
                    float.fromhex("0x1.fffffffffffffp+1023")
                    if item["id"] == "Oversized_Player_Percent"
                    else item["maximum"]
                ),
            }
            for item in specs.values()
            if item["id"] in experiment_control_ids(specs)
        ],
        "runtime_controls": baseline["hstream_ui"]["runtime_controls"],
        "preview_overlays": baseline["preview_overlays"],
        "preview_rink_map": {
            "defaults": preview_rink_map,
            "sizes": sizes,
            "positions": positions,
        },
        "source_sets": source_set_contract(root),
        "models": models,
        "detector": detectors,
        "prepared_models": {
            "protocol": "prepared-model-validation-v1",
            "minimum_batch": int(
                re.search(
                    r"kMaximumBatch = (\d+)",
                    (root / "src/libs/player_analytics/Types.h").read_text(),
                ).group(1)
            ),
        },
        "qt_layout": qt_layout(root),
        "qt_dependencies": dependencies,
        "control_labels": control_labels(root),
        "control_help": shared_help,
        "state_help": state_help(root),
        "camera_experiment_text": camera_experiment_text(root),
        "calibration_editor_text": calibration_editor_text(root),
        "accessible_names": accessible_names(root),
        "control_placeholders": control_placeholders(root),
        "window_controls": window_controls(root),
        "stitching_experiment_text": stitching_experiment_text(root),
        "workflow_setup_text": workflow_setup_text(root),
        "qt_sources": {
            name: hashlib.sha256((root / name).read_bytes()).hexdigest()
            for name in (
                "src/apps/hstream-ui/HStreamWindow.cpp",
                "src/apps/hstream-ui/ScoreboardTeamsDialog.cpp",
                "src/apps/hstream-ui/ScoreboardLayoutDialog.cpp",
                "src/apps/hstream-ui/ScoreboardBoxCanvas.cpp",
                "src/apps/hstream-ui/ScoreboardSelectionDialog.cpp",
                "src/apps/hstream-ui/ProjectionCropDialog.cpp",
                "src/apps/hstream-ui/RinkLevelingDialog.cpp",
                "src/apps/hstream-ui/RinkMapBackend.cpp",
                "src/apps/hstream-ui/PreviewDialogWindow.h",
                "src/apps/hstream-ui/StitchingExperimentBackend.h",
                "src/apps/hstream-ui/ScoreboardCameraDialog.cpp",
                "src/apps/hstream-ui/TelemetryReplayControls.cpp",
                "src/libs/scoreboard/LayoutFrameEligibility.cpp",
                "src/apps/hstream-ui/ProgramJobDialog.cpp",
                "src/apps/hstream-ui/ClusterPreferences.cpp",
                "src/libs/stitching/CalibrationFailure.h",
                "src/libs/stitching/CalibrationFailure.cpp",
                "src/libs/stitching/CalibrationFailureProtocol.h",
                "src/libs/stitching/CalibrationFailureProtocol.cpp",
                "src/apps/hstream-ui/CameraChapterWarning.cpp",
                "src/apps/hstream-ui/CameraChapterWarning.h",
                "src/libs/stitching/VideoDiscovery.cpp",
                "src/libs/stitching/VideoDiscovery.h",
                "src/apps/hstream-ui/SourceCameraPlayer.cpp",
                "src/apps/hstream-ui/SourceCameraPlayer.h",
                "src/apps/hstream-ui/SourceCameraTrack.cpp",
                "src/apps/hstream-ui/SourceCameraTrack.h",
                "src/apps/hstream-ui/CameraOpticsWidget.cpp",
                "src/apps/hstream-ui/CameraOpticsWidget.h",
                "src/apps/hstream-ui/InputLensWidget.cpp",
                "src/apps/hstream-ui/ValueControlWheel.cpp",
                "src/apps/hstream-ui/ValueControlWheel.h",
                "src/apps/hstream-ui/main.cpp",
                "src/apps/hstream-ui/DetectorOptions.cpp",
                "src/apps/hstream-ui/DetectorOptions.h",
                "src/apps/hstream-ui/RuntimeOptions.cpp",
                "src/apps/hstream-ui/RuntimeOptions.h",
                "src/apps/hstream-ui/CameraControlSpecs.h",
                "src/apps/hstream-ui/RinkFramingControls.cpp",
                "src/libs/tracking/CameraControlSpecs.h",
                "src/libs/program/ToneControls.h",
                "src/libs/program/ToneControls.cpp",
                "src/libs/program/RotationControls.h",
                "src/libs/program/RotationControls.cpp",
                "src/apps/hstream-ui/PlayerAnalyticsControls.cpp",
                "src/apps/hstream-ui/RinkFramingControls.cpp",
                "src/apps/hstream-ui/PipelineInspectorWidget.cpp",
                "src/apps/hstream-ui/GameOwnershipDialog.cpp",
                "src/apps/hstream-ui/GameOwnershipDialog.h",
                "src/apps/hstream-ui/HighlightsDialog.cpp",
                "src/apps/hstream-ui/HighlightItemEditor.cpp",
                "src/apps/hstream-ui/StitchingExperimentDialog.cpp",
                "src/apps/hstream-ui/CameraExperimentDialog.cpp",
                "src/apps/hstream-ui/CameraExperimentSource.h",
                "src/apps/hstream-ui/StitchingWorkflow.cpp",
                "src/apps/hstream-ui/WorkflowSetupDialog.cpp",
                "src/apps/hstream-ui/LogTextEdit.h",
                "src/apps/hstream-ui/ElapsedText.h",
                "src/apps/hstream-ui/Int8PreparationDialog.cpp",
                "src/apps/hstream-ui/BackendOptions.cpp",
                "src/apps/hstream-ui/ActionIcons.cpp",
                "src/apps/hstream-ui/ActionIcons.h",
            )
        },
    }


def sync_scoreboard_kernel(root, destination, *, check):
    sources = [root / "scripts" / name for name in (
        "scoreboard_digits.py", "scoreboard_layout_catalog.py", "scoreboard_layout_preview.py", "scoreboard_registration.py",
    )]
    layouts = root / "configs/scoreboard-layouts"
    if not layouts.is_dir():
        raise ValueError(f"Missing scoreboard layout directory: {layouts}")
    sources.extend(sorted(layouts.glob("*.json")))
    sync_kernel_files(sources, destination, check=check)
    names = {source.name for source in sources}
    for obsolete in sorted(destination.glob("*.json")):
        if obsolete.name not in names:
            if check:
                raise SystemExit(f"Retired native scoreboard layout: {obsolete}")
            obsolete.unlink()


def sync_workflow_kernel(root, destination, *, check):
    sources = [root / "scripts/hstream_workflow" / name for name in ("schema.py", "graph.py")]
    sync_kernel_files(sources, destination, check=check)


def sync_kernel_files(sources, destination, *, check):
    for source in sources:
        expected = source.read_bytes()
        target = destination / source.name
        if check:
            if not target.is_file() or target.read_bytes() != expected:
                raise SystemExit("Native source changed. Regenerate and review " + str(target))
        else:
            destination.mkdir(parents=True, exist_ok=True)
            target.write_bytes(expected)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--hstream-root", type=Path, required=True)
    parser.add_argument("--check", action="store_true")
    parser.add_argument(
        "--output", type=Path, help="Destination JSON (required by native builds)"
    )
    parser.add_argument(
        "--native-revision", help="Full source revision for an archive without .git"
    )
    parser.add_argument(
        "--config-checksums",
        type=Path,
        help="Write sha256sum checks for the installed configs",
    )
    args = parser.parse_args()
    if args.check and args.config_checksums:
        parser.error("--config-checksums is only available when generating")
    destination = args.output or (
        Path(__file__).resolve().parents[1] / "django_app/stream/native_contract.json"
    )
    if args.output is None:
        sync_scoreboard_kernel(
            args.hstream_root, destination.parent / "scoreboard_kernel", check=args.check
        )
        sync_workflow_kernel(
            args.hstream_root, destination.parent / "workflow_kernel", check=args.check
        )
    document = generate(args.hstream_root, native_revision=args.native_revision)
    if args.check:
        previous = json.loads(destination.read_text())
        # Unrelated native commits do not invalidate the control contract.
        document["native_revision"] = previous["native_revision"]
        if previous != document:
            raise SystemExit(
                "Native startup contract changed. Regenerate and review the controls."
            )
    else:
        destination.parent.mkdir(parents=True, exist_ok=True)
        destination.write_text(json.dumps(document, indent=2) + "\n")
        if args.config_checksums:
            # Verify factory layouts in the package staging tree. Administrators
            # can change the active files independently on each processing host.
            checksums = {
                name: digest for name, digest in document["sources"].items()
                if name.startswith("configs/")
            }
            for layout in (args.hstream_root / "configs/scoreboard-layouts").glob("*.json"):
                checksums[str(layout.relative_to(args.hstream_root))] = hashlib.sha256(layout.read_bytes()).hexdigest()
            args.config_checksums.parent.mkdir(parents=True, exist_ok=True)
            args.config_checksums.write_text(
                "".join(f"{digest}  {name}\n" for name, digest in sorted(checksums.items()))
            )


if __name__ == "__main__":
    main()
