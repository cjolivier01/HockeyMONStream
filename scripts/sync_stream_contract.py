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


UNIVERSAL_NAME = re.compile(r"\\(?:u([0-9A-Fa-f]{4})|U([0-9A-Fa-f]{8})|(.))")


def cpp_string(text):
    """One C++ string, including the adjacent literals a long one is split into.

    A universal character name (a backslash, `u` and four hexadecimal digits,
    or `U` and eight) is the character it names.
    """

    def character(match):
        code = match[1] or match[2]
        return chr(int(code, 16)) if code else ESCAPES.get(match[3], match[0])

    return "".join(
        UNIVERSAL_NAME.sub(character, part) for part in STRING_LITERAL.findall(text)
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
        (
            qt_source(root / (UI + "ShiftVideosDialog.cpp")),
            """
            shiftRecordingCombo shiftArchiveCombo shiftListCombo
            shiftRefreshButton shiftPlayersTable shiftsTable
            shiftPlayerVideosList shiftChecksList shiftOpenFolderButton
            shiftCloseButton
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
    # The lens group's help, the saved image's and a match editor view's,
    # the fixed help of the Workflow tab's controls, and the help of the
    # calibration frames window's pictures and of the buttons over them, read
    # with the Stitching Experiments dialog's sentences.
    return experiment_control_words(root, "control_help", result)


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
            rinkMiniMapPositionCombo shiftVideosButton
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
        (
            "ShiftVideosDialog.cpp",
            """
            shiftRecordingCombo shiftArchiveCombo shiftListCombo
            shiftRefreshButton shiftPlayersTable shiftChecksList shiftLog
            shiftOpenFolderButton shiftCloseButton
            """,
        ),
    ):
        source = qt_source(root / (UI + file))
        for name in names.split():
            result[name] = source.label(name)
    # The titles of the Stitching Experiments camera group and of the groups
    # in it, the buttons of the dialog's questions that have an object name,
    # and the fixed labels of the other named controls of the dialog, of its
    # Workflow tab, of the calibration frames window and of the match editor,
    # read with the dialog's sentences.
    return experiment_control_words(root, "control_labels", result)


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
            "shiftVideosButton",
            ("available", "unpublished"),
            r"shift_videos_button_->setToolTip\(\s*have_published_archives_" + choice,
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
    # Stitching Experiments: Inspect calibration frames in each of its states,
    # and the frames window's edit button by what the row saved.
    return experiment_control_words(root, "state_help", result)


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


def shift_videos_text(root):
    """The Shift videos dialog's own sentences, by the key each is said under.

    The dialog and its model say every sentence of their own that belongs
    to no control through two functions, with the key and the sentence as
    literals in the call: `Sentence("state.no_list", "…")` and, for a
    sentence that takes a count,
    `CountedSentence("review.shifts", "{} shift …", "{} shifts …", count, …)`,
    whose form for one and form for any other number are carried as
    `<key>.one` and `<key>.many`. `{}` is the place of a value, in the order
    the call gives them; the count is a value like the others where the
    sentence shows it. The browser's dialog says the same sentences from
    here and picks a counted sentence's form by the number.

    Each sentence has one wording: a call whose key or sentence is no
    literal, and a key that is said twice, stop the generator.

    Not carried here, because they are not the dialog's own: what the shift
    library says in the dialog's log, a list's stored warnings, and the
    entries of Recording, which are the shared recording picker's.
    """
    key = r'"([a-z0-9_]+(?:\.[a-z0-9_]+)*)"'
    result = {}

    def add(name, text):
        if name in result or not text:
            raise ValueError(
                f"Qt shift videos sentence {name} changed; review the shared control"
            )
        result[name] = text

    for file in ("ShiftVideosModel.cpp", "ShiftVideosDialog.cpp"):
        code = code_of((root / (UI + file)).read_text())
        plain = re.findall(rf"\bSentence\(\s*{key}\s*,\s*({LITERALS})[,)]", code)
        counted = re.findall(
            rf"\bCountedSentence\(\s*{key}\s*,\s*({LITERALS}),\s*({LITERALS}),", code
        )
        # Every call is read: one whose key or whose sentence is no literal
        # would say words the contract does not carry. The two functions'
        # own definition takes its key as `const char*`.
        calls = re.findall(r"\b(Counted)?Sentence\(\s*(?!\s|const char\*)", code)
        if len(calls) != len(plain) + len(counted) or calls.count("Counted") != len(counted):
            raise ValueError(
                f"Qt shift videos sentences of {file} changed; review the shared control"
            )
        for name, text in plain:
            add(name, cpp_string(text))
        for name, one, many in counted:
            add(name + ".one", cpp_string(one))
            add(name + ".many", cpp_string(many))
    for name in result:
        if name.endswith(".one") and name[: -len(".one")] in result:
            raise ValueError(
                f"Qt shift videos sentence {name} changed; review the shared control"
            )
    if not result:
        raise ValueError("Qt shift videos sentences changed; review the shared control")
    return result


def accessible_names(root):
    """The name a control has for assistive technology where no label stands beside it."""
    names = {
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
    # The Shift videos dialog's two tables and the list of a player's videos.
    # The heading over the shifts and over the videos names the selected
    # player, so the fixed name of each is this one.
    shift_videos = (root / (UI + "ShiftVideosDialog.cpp")).read_text()
    for name, widget in (
        ("shiftPlayersTable", "players_table_"),
        ("shiftsTable", "shifts_table_"),
        ("shiftPlayerVideosList", "videos_list_"),
    ):
        names[name] = qt_literal(
            shift_videos,
            rf'{widget}->setObjectName\("{name}"\);\s*{widget}->setAccessibleName\(({LITERAL})\);',
            name + " name",
        )
    # Stitching Experiments' Seam blend selector and its saved image, and
    # the buttons over each picture of the calibration frames window.
    return experiment_control_words(root, "accessible_names", names)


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
    """Stitching experiments: what the dialog, its windows and its camera group say.

    Four keys came first and keep their names: the pitch/roll variants'
    field, where `{}` stands for the item it could not read, and
    `selection_belongs_elsewhere`, which Use selected answers for a
    candidate that no longer belongs to the game and the web service's
    experiment session says for the same refusal.

    Every other key is a sentence both interfaces have an occasion for, read
    from the statement that says it, so that the browser can say it under
    the rule the desktop says it under. A key's first part tells where the
    sentence stands: `status` the dialog's status line in its ordinary
    colour and `refusal` that line in its error colour, `cell` a cell of the
    candidate table, `help` hover help of a cell, a header, a stage or what
    stands beside Execution profile, `confirm` and `close` a question the
    dialog asks, `progress` the bar under the table and `cache` the line
    under the status line, `log` the runner log viewer, `blend` the Seam
    blend selector's entries, `frames` the calibration frames window,
    `editor` the match editor, `opening` what the main window answers to the
    Stitching experiments button and `window` what it logs for the dialog,
    `workflow` the Workflow tab and `camera` the camera group. `{}` stands
    for a value, in the order the sentence takes them; Qt's `%1`, `%2`… are
    written so, and so is each value a sentence is put together around.

    A fixed label that the sections which go by object name do not carry
    is here too, under a group that says what it is: `dialog` the dialog's
    own title, `table` the candidate table's headers, `tab` its two view
    tabs, `group` the title over controls that has no object name, `choice`
    a selector's own entry. A window's title is such a label though the
    window is named: it is the dialog's own text, and its form holds the
    window's name. The calibration frames window, the match editor and the
    camera group keep theirs under `frames`, `editor` and `camera`.

    Not here:

    - The fixed label, help or name of a control that has an object name: a
      group's title, a button, a field's label, a view's help. `control_labels`,
      `control_help` and `accessible_names` carry those by that name, and
      `state_help` a control's help in one state; the readers below give
      those sections what they find (`experiment_control_words`), read as
      strictly as the sections read their own. A question's title and its
      texts are sentences of the dialog and are here, with the buttons that
      have no object name.
    - What only the desktop has an occasion for. Of the dialog's own runner
      that is what only a batch of several rows can say: the player scan,
      and a baseline or a shared frame selection that failed. The browser's
      batches are workflows; the one row that Save & recalibrate or Prepare
      editable copy gives that runner it has, and what such a row can say
      is here. Also the desktop's alone: its local experiment store, process
      ownership, the file dialogs, the workflow controller's command
      failures.
    - The first words of an error whose text is a status object's or an
      exception's, where the browser has no occasion for them: the service
      reads the game's files for the page and answers in its own words.

    What a reader holds is the statement, with the test written in it. A
    rule one step away (a function the test calls, the branch that decides
    which runner a batch gets), an `else` put before a held `if`, an
    `#ifdef` put around a statement and a second place that says the same
    sentence are not held unless a reader names them.
    """
    source = (root / (UI + "StitchingExperimentDialog.cpp")).read_text()
    invalid, required = qt_literals(
        source,
        r"parse_rotations\(const QString& text, QString\* error\) \{.*?"
        rf"\*error = QString\(({LITERAL})\)\.arg\(item\.trimmed\(\)\);.*?\*error = ({LITERAL});",
        "rotation variants",
    )
    if invalid.count("%1") != 1:
        raise ValueError("Qt rotation variants changed; review the shared control")
    result = {
        "rotations_default": qt_literal(
            source,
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

    words, _ = stitching_experiment_words(root)
    if result.keys() & words.keys():
        raise ValueError(
            "Qt stitching experiment text changed; review the shared control"
        )
    result.update(words)
    return result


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


def qt_arguments(text, what):
    """A Qt text's `%1`, `%2`… as `{}`, which the browser fills in the order they are written.

    A text that takes its values in another order, asks for one in the
    locale's number form (`%L1`) or holds `{}` of its own stops the
    generator: `{}` alone cannot say any of these.
    """
    numbers = [int(number) for number in re.findall(r"%(\d+)", text)]
    if (
        numbers != list(range(1, len(numbers) + 1))
        or re.search(r"%L\d", text)
        or "{}" in text
    ):
        raise ValueError(f"Qt {what} changed; review the shared control")
    return re.sub(r"%\d+", "{}", text)


def statement_texts(code, form, what, **groups):
    """The texts of the one statement that holds `form`, in the order it writes them.

    `<text>` and `<other>` each stand for one text; a caller takes the ones
    it shares and leaves the rest, which the form still has to hold.
    """
    groups.setdefault("other", rf"({LITERALS})")
    return [cpp_string(text) for text in statement(code, form, what, **groups)]


def same_text(what, *values):
    """One wording that Qt writes in more than one place."""
    if len(set(values)) != 1:
        raise ValueError(f"Qt {what} changed; review the shared control")
    return values[0]


class Once(dict):
    """Words by key in which a key is given once: a second text for one stops the generator."""

    def __setitem__(self, key, value):
        if key in self:
            raise ValueError(
                "Qt stitching experiment text changed; review the shared control"
            )
        super().__setitem__(key, value)

    def update(self, words):
        for key, value in words.items():
            self[key] = value


def set_times(code, receiver, setter):
    """How many statements of `code` call `setter` on `receiver`.

    `receiver` is a widget as the code names it, whatever reaches it
    (`s.blend_mode`, `blend_mode`), or nothing for the widget whose own
    methods the code is (`setToolTip(…)`, `this->setToolTip(…)`).

    The count is of a name, not of a control. The same control under
    another name, an alias or the variable of a loop over several, is not
    counted; another variable of the same name anywhere in the file is,
    and stops the generator though the control did not change.
    """
    receiver = (
        rf"\b{re.escape(receiver)}\s*->\s*"
        if receiver
        else r"(?:(?<![\w.>:])|\bthis\s*->\s*)"
    )
    return len(re.findall(rf"{receiver}{setter}\s*\(", code))


def experiment_dialog_text(dialog, controls):
    """The dialog's own sentences, each from the statement that says it.

    A key's group says where the sentence stands: `status` the status line
    in its ordinary colour and `refusal` that line in its error colour, as
    the statement's own call says it; `cell` a cell of the candidate table,
    `help` hover help of a cell or a header, `confirm` and `close` a question
    the dialog asks, `progress` the bar under the table, `cache` the line
    under the status line, `log` the runner log viewer, `blend` the Seam
    blend selector's entries and `frames` the calibration frames window.
    What the dialog says of match editing is on its status line.

    The fixed words of a control that has an object name are not this
    section's: `controls` takes them for the sections that carry a
    control's words by that name (its label, its help, its name for
    assistive technology, its help in one state). A button's label is the
    text Qt draws: `&` marks a mnemonic and is not carried.

    Only what the browser has an occasion for is read. Of the dialog's own
    runner that is the one row Save & recalibrate or Prepare editable copy
    gives it; a batch of several rows is a workflow's in the browser, and
    under a workflow a row's Status cell is the state of its stage, which
    the statements below hold without a text.
    """
    result = Once()
    labels = controls["control_labels"]
    # The status line's two colours, which `status` and `refusal` name: each
    # statement below holds the flag its call passes. `status.idle` is the
    # label's first text: no call says it and it has no colour of its own.
    statement(
        dialog,
        """
        void show_status(const QString& message, bool error = false) {
          status->setText(message);
          status->setStyleSheet(error ? "color:#b42318;" : "color:#475467;");
        }
        """,
        "experiment status colours",
    )
    result["intro"] = statement_texts(
        dialog,
        """
        auto* intro = new QLabel( <text> );
        intro->setWordWrap(true);
        """,
        "experiment introduction",
    )[0]
    result["dialog.title"] = statement_texts(
        dialog,
        """
        setObjectName("stitchingExperimentDialog");
        setWindowTitle( <text> );
        """,
        "experiment dialog title",
    )[0]
    result["status.idle"] = statement_texts(
        dialog,
        """
        s.status = new QLabel( <text> );
        s.status->setObjectName("stitchExperimentStatus");
        """,
        "experiment idle status",
    )[0]

    # Add options to batch. The fields are read before anything else is asked.
    integers, empty = statement_texts(
        dialog,
        """
        if (!ok || value < minimum || value > maximum) {
          *error = QString( <text> ).arg(label).arg(minimum).arg(maximum).arg(item.trimmed());
          return std::nullopt;
        }
        if (unique.insert(value).second)
          values.push_back(value);
        }
        if (values.empty()) {
          *error = <text>;
          return std::nullopt;
        }
        return values;
        }
        """,
        "experiment list refusal",
    )
    # The two lists, with the bounds the first sentence is given.
    points, frames = statement_texts(
        dialog,
        """
        auto points = parse_positive_list(
            control_points->text(), hm::stitching::kMinimumCalibrationControlPoints, 5000, <text>, &error);
        auto frames = parse_positive_list(frame_counts->text(), 1, 16, <text>, &error);
        """,
        "experiment list bounds",
    )
    time_invalid, time_empty = statement_texts(
        dialog,
        """
        } catch (const std::exception&) {
          *error = QString( <text> ).arg(item.trimmed());
          return std::nullopt;
        }
        if (unique.insert(normalized).second)
          values.push_back(normalized);
        }
        if (values.empty()) {
          *error = <text>;
          return std::nullopt;
        }
        return values;
        }
        """,
        "experiment time refusal",
    )
    result.update(
        {
            "refusal.list.integers": qt_arguments(integers, "experiment list refusal"),
            "refusal.list.empty": empty,
            "refusal.list.control_points": points,
            "refusal.list.frame_counts": frames,
            "refusal.time.invalid": qt_arguments(
                time_invalid, "experiment time refusal"
            ),
            "refusal.time.empty": time_empty,
        }
    )
    # The one call that shows what the field readers wrote, as an error: the
    # six refusals above and the pitch/roll variants' two.
    statement(
        dialog,
        """
        if (!points || !frames || !starts || (!shared_rotation->isChecked() && !rink_rotations)) {
          show_status(error, true);
          return;
        }
        """,
        "experiment field refusal colour",
    )
    result["refusal.add.reference"] = statement_texts(
        dialog,
        """
        if (saved->empty() && same_count &&
            hm::stitch_frame_time_to_nanoseconds(same_count->settings.stitch_frame_time) !=
                hm::stitch_frame_time_to_nanoseconds(settings.stitch_frame_time)) {
          show_status( <text>, true);
          return;
        }
        """,
        "experiment reference refusal",
    )[0]
    result["refusal.add.limit"] = statement_texts(
        dialog,
        """
        if (std::count_if(
                candidates.begin(), candidates.end(), [](const Candidate& item) { return item.queued; }) +
                additions.size() >
            64) {
          show_status( <text>, true);
          return;
        }
        """,
        "experiment batch limit",
    )[0]
    result["status.add.none"] = statement_texts(
        dialog,
        """
        if (additions.empty()) {
          show_status( <text> );
          return;
        }
        """,
        "experiment add without additions",
    )[0]
    # What Add says once its rows are in the table: the sentence for the save
    # under way, then the one for the save that ended well.
    _, result["status.add.saved"], result["status.add.saving"] = statement_texts(
        dialog,
        """
        if (!result->status.ok()) {
          store_error = QString::fromStdString(result->status.ToString());
          show_status( <other> + store_error, true);
        } else {
          show_status( <text> );
        }
        release_local_operation();
        update_controls();
        maybe_finish_close();
        });
        QObject::connect(worker, &QThread::finished, worker, &QObject::deleteLater);
        show_status( <text> );
        worker->start();
        update_controls();
        }
        """,
        "experiment add status",
    )

    # Start batch with nothing to start: said in the ordinary colour.
    result["status.start.none"] = statement_texts(
        dialog,
        """
        if (std::none_of(candidates.begin(), candidates.end(), runnable)) {
          show_status( <text> );
          return;
        }
        """,
        "experiment start without candidates",
    )[0]
    # The bar under the table while a workflow owns the batch: the stages
    # that have ended, then all of them.
    statement(
        dialog,
        """
        if (state == "succeeded" || state == "reused" || state == "failed" || state == "unavailable" ||
            state == "blocked" || state == "cancelled")
          ++complete;
        """,
        "experiment workflow progress count",
    )
    stages = statement_texts(
        dialog,
        """
        progress->setRange(0, nodes.size());
        progress->setFormat( <text> );
        progress->setValue(complete);
        """,
        "experiment workflow progress",
    )[0]
    if re.findall(r"%[A-Za-z]", stages) != ["%v", "%m"]:
        raise ValueError("Qt experiment progress changed; review the shared control")
    result["progress.workflow"] = stages.replace("%v", "{}").replace("%m", "{}")
    # A row under a workflow says nothing of the dialog's own: its Status cell
    # is the state of its stage and the cell's help that stage's reason, for a
    # stage that has ended too. The stage is the first the workflow lists for
    # the row, unless a run or a baseline stage of the row is listed: then it
    # is that one, the last of them.
    statement(
        dialog,
        """
        const auto key = node.value("candidate_id").toString();
        const auto kind = node.value("kind").toString();
        if (!stages.count(key) || kind == "experiment-run" || kind == "experiment-baseline")
          stages[key] = node;
        """,
        "experiment workflow row stage",
    )
    statement(
        dialog,
        """
        if (stages.count(key)) {
          const auto node = stages.at(key);
          table->item(candidate.row, 5)->setText(node.value("state").toString());
          table->item(candidate.row, 5)->setToolTip(node.value("reason").toString());
        }
        """,
        "experiment workflow row status",
    )

    # Remove selected asks only where a completed result goes with the rows.
    statement(
        dialog,
        """
        removes_completed |= candidate.complete || (candidate.stored && candidate.stored->state == "complete");
        retains_workflow_history |= candidate.stored && !candidate.stored->workflow_id.empty();
        """,
        "experiment removal rule",
    )
    (
        result["confirm.remove.title"],
        result["confirm.remove.one"],
        dependents,
        result["confirm.remove.info_workflow"],
        result["confirm.remove.info"],
        remove,
        keep,
    ) = statement_texts(
        dialog,
        """
        if (removes_completed) {
          const auto dependents = sequences.size() - 1;
          QMessageBox prompt(
              QMessageBox::Warning,
              <text>,
              dependents == 0 ? <text>
                              : QString( <text> )
                                    .arg(dependents)
                                    .arg(dependents == 1 ? "" : "s"),
              QMessageBox::NoButton,
              dialog);
          prompt.setObjectName("stitchExperimentRemoveGuard");
          prompt.setInformativeText(retains_workflow_history ? <text> : <text>);
          auto* remove = prompt.addButton( <text>, QMessageBox::DestructiveRole);
          auto* keep = prompt.addButton( <text>, QMessageBox::RejectRole);
          remove->setObjectName("stitchExperimentRemoveConfirm");
          remove->setIcon(action_icon(ActionIcon::Remove));
          keep->setIcon(action_icon(ActionIcon::Cancel));
          prompt.setDefaultButton(keep);
          prompt.setEscapeButton(keep);
          prompt.exec();
          if (prompt.clickedButton() != remove)
            return;
        }
        """,
        "experiment removal question",
    )
    result["confirm.remove.dependents"] = qt_arguments(
        dependents, "experiment removal question"
    )
    # A question's button that has an object name is a control; the other one
    # stays with the question.
    labels["stitchExperimentRemoveConfirm"] = qt_text(remove)
    result["confirm.remove.cancel"] = qt_text(keep)
    result["refusal.remove.dependents"] = statement_texts(
        dialog,
        """
        if (!removable_candidate(candidate)) {
          show_status( <text>, true);
          return;
        }
        """,
        "experiment removal refusal",
    )[0]
    remaining, result["status.remove.last"] = statement_texts(
        dialog,
        """
        if (!candidates.empty()) {
          table->selectRow(std::min(row, static_cast<int>(candidates.size()) - 1));
          show_status(QString( <text> ).arg(candidates.size()));
        } else {
          session.reset();
          next_candidate_sequence = 0;
          show_status( <text> );
        }
        """,
        "experiment removal status",
    )
    result["status.remove.remaining"] = qt_arguments(
        remaining, "experiment removal status"
    )

    # Discard experiments… always asks.
    (
        result["confirm.discard.title"],
        result["confirm.discard.text"],
        result["confirm.discard.info_workflow"],
        result["confirm.discard.info"],
    ) = statement_texts(
        dialog,
        """
        QMessageBox prompt(QMessageBox::Warning, <text>, <text>, QMessageBox::NoButton, dialog);
        prompt.setObjectName("stitchExperimentDiscardGuard");
        const bool retains_workflow_history = std::any_of(candidates.begin(), candidates.end(), [](const Candidate& row) {
          return row.stored && !row.stored->workflow_id.empty();
        });
        QString preserved = retains_workflow_history ? <text> : <text>;
        """,
        "experiment discard question",
    )
    discard, keep = statement_texts(
        dialog,
        """
        prompt.setInformativeText(preserved);
        auto* discard = prompt.addButton( <text>, QMessageBox::DestructiveRole);
        auto* keep = prompt.addButton( <text>, QMessageBox::RejectRole);
        discard->setIcon(action_icon(ActionIcon::Delete));
        keep->setIcon(action_icon(ActionIcon::Cancel));
        discard->setObjectName("stitchExperimentDiscardConfirm");
        prompt.setDefaultButton(keep);
        prompt.setEscapeButton(keep);
        prompt.exec();
        if (prompt.clickedButton() != discard)
          return;
        """,
        "experiment discard buttons",
    )
    labels["stitchExperimentDiscardConfirm"] = qt_text(discard)
    result["confirm.discard.cancel"] = qt_text(keep)
    result["status.discard.done"], _, result["status.discard.running"] = (
        statement_texts(
            dialog,
            """
        restore_persistent_store(initial_settings);
        show_status(kept_histories.isEmpty() ? <text> : <other>);
        }
        update_controls();
        maybe_finish_close();
        });
        QObject::connect(worker, &QThread::finished, worker, &QObject::deleteLater);
        show_status( <text> );
        worker->start();
        update_controls();
        }
        """,
            "experiment discard status",
        )
    )

    # Play selected, Stop and what a preview that ends leaves on the line.
    result["refusal.preview.blend"] = statement_texts(
        dialog,
        """
        if (!hm::stitching::ParseBlendMode(selected_blend_mode().toStdString()).ok()) {
          show_status( <text>, true);
          return;
        }
        """,
        "experiment preview blend refusal",
    )[0]
    result["status.preview.validating"] = statement_texts(
        dialog,
        """
        } else if (!closing)
          start_preview(row);
        update_controls();
        maybe_finish_close();
        });
        QObject::connect(worker, &QThread::finished, worker, &QObject::deleteLater);
        show_status( <text> );
        worker->start();
        update_controls();
        return;
        """,
        "experiment preview validation",
    )[0]
    result["status.preview.playing"] = qt_arguments(
        statement_texts(
            dialog,
            """
            show_status(QString( <text> ).arg(candidate.sequence));
            const auto intended = persist_preview_process();
            """,
            "experiment preview start",
        )[0],
        "experiment preview start",
    )
    result["status.preview.stopping"] = statement_texts(
        dialog,
        """
        connect(s.stop_preview, &QPushButton::clicked, this, [&s]() {
          s.set_preview_focus(false);
          s.stop_preview_process();
          s.show_status( <text> );
        });
        """,
        "experiment preview stop",
    )[0]
    result["status.preview.cleanup"] = statement_texts(
        dialog,
        """
        if (descendants_remain && !calibration && !closing) {
          show_status( <text> );
        """,
        "experiment preview cleanup",
    )[0]
    result["status.preview.stopped"] = statement_texts(
        dialog,
        """
        if (persisted.ok() && !replay && !closing && !retained && !failed_to_start)
          show_status( <text> );
        """,
        "experiment preview end",
    )[0]

    # Use selected in main Program.
    result["status.promote.publishing"] = qt_arguments(
        statement_texts(
            dialog,
            """
            Candidate& candidate = candidates[row];
            show_status(QString( <text> ).arg(candidate.sequence));
            QApplication::setOverrideCursor(Qt::WaitCursor);
            """,
            "experiment publication start",
        )[0],
        "experiment publication start",
    )
    result["status.promote.selected"] = qt_arguments(
        statement_texts(
            dialog,
            """
            } else {
              results_applied = true;
              show_status(QString( <text> ).arg(sequence));
              if (selection_applied)
                selection_applied();
              request_close(QDialog::Accepted);
              return;
            }
            """,
            "experiment publication end",
        )[0],
        "experiment publication end",
    )

    # Inspect calibration frames: the button's help in each state, the last
    # three in the order the button asks them. The sentence for a workspace
    # in use is also what the status line says, as an error, if the click
    # still arrives.
    statement_texts(
        dialog,
        """
        s.inspect_frames = new QPushButton(action_icon(ActionIcon::Inspect), <other>);
        s.inspect_frames->setObjectName("inspectStitchExperimentFramesButton");
        """,
        "experiment inspection button",
    )
    busy = statement_texts(
        dialog,
        "constexpr char kWorkspaceInUseTip[] = <text>;",
        "experiment inspection help",
    )[0]
    unselected, unavailable, ready_help = statement_texts(
        dialog,
        """
        inspect_frames->setEnabled(
            inspectable_row && (remote || !workflow_busy) && !selection_busy && !closing && !close_after_workflow);
        inspect_frames->setToolTip(
            row < 0 ? <text>
                : !inspectable_row ? <text>
                : !inspect_frames->isEnabled() ? kWorkspaceInUseTip
                : <text>);
        """,
        "experiment inspection help",
    )
    statement(
        dialog,
        """
        if (local_work_owns_workspace(candidates[row])) {
          show_status(kWorkspaceInUseTip, true);
          return;
        }
        """,
        "experiment inspection refusal",
    )
    controls["state_help"].update(
        {
            "inspectStitchExperimentFramesButton.unselected": unselected,
            "inspectStitchExperimentFramesButton.unavailable": unavailable,
            "inspectStitchExperimentFramesButton.busy": busy,
            "inspectStitchExperimentFramesButton.ready": ready_help,
        }
    )

    # Close: the question while a workflow owns the batch, what the line and
    # the button say while the dialog waits, and the question about results
    # nobody applied.
    waiting, close = statement_texts(
        dialog,
        """
        close_button->setText(close_after_workflow ? <text> : <text>);
        close_button->setEnabled(!closing && !close_after_workflow);
        """,
        "experiment close button",
    )
    result["close.button.waiting"], result["close.button"] = (
        qt_text(waiting),
        qt_text(close),
    )
    (
        result["close.workflow.title"],
        result["close.workflow.text"],
        result["close.workflow.info"],
        stop,
        keep_running,
        result["close.waiting"],
        result["close.publication"],
        result["close.results.title"],
        result["close.results.text"],
        result["close.results.info"],
        use,
        keep_results,
        cancel,
        result["close.results.info_unavailable"],
    ) = statement_texts(
        dialog,
        """
        if (workflow && (workflow->active() || workflow->busy())) {
          close_prompt_active = true;
          QMessageBox prompt(QMessageBox::Question, <text>, <text>, QMessageBox::NoButton, dialog);
          prompt.setObjectName("stitchExperimentWorkflowCloseGuard");
          prompt.setInformativeText( <text> );
          auto* stop = prompt.addButton( <text>, QMessageBox::DestructiveRole);
          auto* keep = prompt.addButton( <text>, QMessageBox::RejectRole);
          stop->setIcon(action_icon(ActionIcon::Cancel));
          keep->setIcon(action_icon(ActionIcon::Play));
          stop->setObjectName("stitchExperimentCloseWorkflowCancel");
          keep->setObjectName("stitchExperimentCloseWorkflowKeep");
          prompt.setDefaultButton(keep);
          prompt.setEscapeButton(keep);
          prompt.exec();
          close_prompt_active = false;
          if (prompt.clickedButton() != stop)
            return;
          pending_dialog_result = result;
          close_after_workflow = true;
          close_cancel_sent = false;
          view_tabs->setCurrentIndex(1);
          show_status( <text> );
          update_controls();
          continue_workflow_close();
          return;
        }
        if (promotion_worker) {
          show_status( <text> );
          return;
        }
        const bool unapplied_results =
            !results_applied && std::any_of(candidates.begin(), candidates.end(), [](const Candidate& candidate) {
              return !candidate.main_calibration && (candidate.complete || candidate.has_selected_frames);
            });
        if (unapplied_results) {
          close_prompt_active = true;
          QMessageBox prompt(QMessageBox::Question, <text>, <text>, QMessageBox::NoButton, dialog);
          prompt.setObjectName("stitchExperimentCloseGuard");
          prompt.setInformativeText( <text> );
          auto* use = prompt.addButton( <text>, QMessageBox::AcceptRole);
          auto* discard = prompt.addButton( <text>, QMessageBox::ActionRole);
          auto* keep = prompt.addButton( <text>, QMessageBox::RejectRole);
          use->setIcon(action_icon(ActionIcon::Apply));
          discard->setIcon(action_icon(ActionIcon::Save));
          keep->setIcon(action_icon(ActionIcon::Cancel));
          use->setObjectName("stitchExperimentCloseUse");
          discard->setObjectName("stitchExperimentCloseDiscard");
          keep->setObjectName("stitchExperimentCloseCancel");
          prompt.setDefaultButton(keep);
          prompt.setEscapeButton(keep);
          use->setEnabled(can_apply_selected());
          if (!use->isEnabled())
            prompt.setInformativeText( <text> );
          prompt.exec();
        """,
        "experiment close questions",
    )
    # Both questions' buttons have object names: they are controls.
    labels.update(
        {
            "stitchExperimentCloseWorkflowCancel": qt_text(stop),
            "stitchExperimentCloseWorkflowKeep": qt_text(keep_running),
            "stitchExperimentCloseUse": qt_text(use),
            "stitchExperimentCloseDiscard": qt_text(keep_results),
            "stitchExperimentCloseCancel": qt_text(cancel),
        }
    )
    result["close.unconfirmed"] = (
        "{}"
        + statement_texts(
            dialog,
            """
        void workflow_close_failed(const QString& error) {
          close_after_workflow = false;
          close_cancel_sent = false;
          show_status(error + <text>, true);
          update_controls();
        }
        """,
            "experiment close failure",
        )[0]
    )
    result["close.recovery"] = statement_texts(
        dialog,
        """
        if (!error.isEmpty() || value.value("state").toString() == "recovery")
          s.workflow_close_failed(error.isEmpty() ? <text> : error);
        """,
        "experiment close recovery",
    )[0]

    # Seam blend: the selector's three modes, and the entry it adds for a
    # saved mode that is none of them or for settings it cannot read. Its name
    # for assistive technology goes with the control's other words.
    (
        controls["accessible_names"]["stitchExperimentBlendMode"],
        _,
        result["blend.laplacian"],
        result["blend.alpha"],
        result["blend.hard_seam"],
    ) = statement_texts(
        dialog,
        """
        s.blend_mode->setObjectName("stitchExperimentBlendMode");
        s.blend_mode->setAccessibleName( <text> );
        s.blend_mode->setToolTip( <other> );
        s.blend_mode->addItem( <text>, "laplacian");
        s.blend_mode->addItem( <text>, "alpha");
        s.blend_mode->addItem( <text>, "gpu-hard-seam");
        """,
        "experiment seam blend",
    )
    unsupported = statement_texts(
        dialog,
        """
        int index = s.blend_mode->findData(mode);
        if (index < 0) {
          s.blend_mode->addItem(mode + <text>, mode);
          index = s.blend_mode->count() - 1;
        }
        """,
        "experiment unsupported seam blend",
    )[0]
    result["blend.unsupported"] = "{}" + unsupported
    result["blend.unavailable"] = statement_texts(
        dialog,
        """
        } catch (const std::exception& error) {
          s.blend_settings_error = <other> + QString::fromUtf8(error.what());
          s.blend_mode->addItem( <text>, QString());
          s.blend_mode->setCurrentIndex(s.blend_mode->count() - 1);
          s.blend_mode->setEnabled(false);
        """,
        "experiment seam blend failure",
    )[1]

    # The candidate table: one row's cells, in the order of its columns.
    (
        rotation,
        result["cell.rotation.saved"],
        result["cell.name.main"],
        manual,
        players,
        baseline,
        candidate,
        result["cell.cp.edited"],
        queued,
        ready,
        result["cell.status.saved_frames"],
        result["cell.input_lens.per_camera"],
        result["cell.input_lens.saved"],
        result["cell.match_selection.manual"],
        _,
        _,
    ) = statement_texts(
        dialog,
        """
        const QString rotation = settings.rink_rotation_degrees ? QString( <text> )
                                                                      .arg((*settings.rink_rotation_degrees)[1], 0, 'g', 6)
                                                                      .arg((*settings.rink_rotation_degrees)[2], 0, 'g', 6)
                                                                : <text>;
        const QStringList columns = {
            candidate.main_calibration           ? QString( <text> )
                : settings.manual_control_points ? QString( <text> ).arg(candidate.sequence)
                : candidate.has_selected_frames || candidate.selection_owner_sequence != 0 ||
                    !candidate.saved_selection_fingerprint.empty()
                ? QString( <text> ).arg(candidate.sequence)
                : QString(candidate.requires_ice_mask ? <text> : <text>).arg(candidate.sequence),
            settings.manual_control_points ? QString( <text> ) : QString::number(settings.control_points),
            QString::number(settings.frame_count),
            QString::fromStdString(settings.stitch_frame_time),
            rotation,
            candidate.queued                   ? <text>
                : candidate.complete           ? <text>
                : !candidate.failure.isEmpty() ? candidate.failure
                                               : <text>,
            frame_selection_policy(candidate).first,
            candidate_image_size(candidate),
            candidate_matcher_label(candidate),
            settings.camera
                ? (settings.camera->input_cameras.empty() ? QString::fromStdString(settings.camera->input_lens.projection)
                                                          : QString( <text> ))
                : QString( <text> ),
            settings.manual_control_points                                                  ? <text>
                : settings.control_point_selection.value_or("legacy") == "quality-coverage" ? <other>
                                                                                            : <other>,
        };
        """,
        "experiment table row",
    )
    # A row's name and its Status cell are written again elsewhere, and each
    # place has to write the row's words: a row whose saved frames came with
    # the save, a row that became a baseline, the rows left by a removal, a
    # row that Start queued, and the cell of a calibration that ended well.
    players_saved, queued_saved = statement_texts(
        dialog,
        """
        if (candidates[row].has_selected_frames)
          table->item(row, 0)->setText(QString( <text> ).arg(candidates[row].sequence));
        table->item(row, 5)->setText(candidates[row].queued ? <text> : candidates[row].failure);
        """,
        "experiment saved row",
    )
    baseline_marked = statement_texts(
        dialog,
        """
        baseline.requires_ice_mask = true;
        table->item(baseline.row, 0)->setText(QString( <text> ).arg(baseline.sequence));
        """,
        "experiment baseline row",
    )[0]
    players_kept, baseline_kept, candidate_kept = statement_texts(
        dialog,
        """
        table->item(index, 0)->setText(QString(
                                           !candidate.saved_selection_fingerprint.empty() ? <text>
                                               : candidate.requires_ice_mask              ? <text>
                                                                                          : <text>)
                                           .arg(candidate.sequence));
        """,
        "experiment renumbered row",
    )
    queued_started = statement_texts(
        dialog,
        """
        const auto saved = persist_candidate(candidate, "queued");
        if (!saved.ok()) {
          candidate.queued = false;
          show_status(QString::fromStdString(saved.ToString()), true);
          return;
        }
        table->item(candidate.row, 5)->setText( <text> );
        """,
        "experiment queued row",
    )[0]
    # The end of a run of the dialog's own runner: Ready, or the first reason
    # that applies, which becomes the Status cell's text.
    ready_finished, _, cancelled_run, _, _, calibration_failed = statement_texts(
        dialog,
        """
        if (finished.complete) {
          finished.failure.clear();
          table->item(pending_candidate_row, 5)->setText( <text> );
        } else if (!continue_with_solve) {
          if (current_candidate_workspace_unsafe)
            finished.failure = <other>;
          else if (cancelling || closing)
            finished.failure = <text>;
          else if (!pending_candidate_startup_error.isEmpty())
            finished.failure = pending_candidate_startup_error;
          else if (pending_candidate_exit_status != QProcess::NormalExit)
            finished.failure = <other>;
          else if (pending_candidate_exit_code != 0) {
            finished.failure = candidate_process_error(finished);
            if (finished.failure.isEmpty())
              finished.failure = QString( <other> ).arg(pending_candidate_exit_code);
          } else if (!configured.ok())
            finished.failure = QString::fromStdString(configured.ToString());
          else
            finished.failure = <text>;
          table->item(pending_candidate_row, 5)->setText(finished.failure);
        """,
        "experiment finished row",
    )
    what = "experiment table row"
    result.update(
        {
            "cell.rotation": qt_arguments(rotation, what),
            "cell.name.manual": qt_arguments(manual, what),
            "cell.name.players": qt_arguments(
                same_text(what, players, players_saved, players_kept), what
            ),
            "cell.name.baseline": qt_arguments(
                same_text(what, baseline, baseline_marked, baseline_kept), what
            ),
            "cell.name.candidate": qt_arguments(
                same_text(what, candidate, candidate_kept), what
            ),
            "cell.status.queued": same_text(what, queued, queued_saved, queued_started),
            "cell.status.ready": same_text(what, ready, ready_finished),
        }
    )

    # The dialog's own runner. Start batch gives it rows only where no
    # workflow takes them, an occasion the browser does not have: its batches
    # are workflows. Save & recalibrate and Prepare editable copy always give
    # it the one row they make, and that occasion the browser has. Such a row
    # is new, with the frames its source saved or none to find: it has no
    # baseline and follows no frame owner, so nothing scans for it and
    # nothing it waits for can have failed. What it can say is carried; the
    # player scan's two texts and the failures of a baseline and of a shared
    # frame selection are held with the rules that keep them from such a row
    # (`<other>`), and are not.
    statement(
        dialog,
        """
        Candidate candidate;
        candidate.stored = **result;
        candidate.workspace = (**result).workspace;
        candidate.settings = (**result).workspace.settings;
        candidate.sequence = (**result).sequence;
        candidate.saved_selection_fingerprint = (**result).selection_fingerprint;
        candidate.has_selected_frames = !candidate.saved_selection_fingerprint.empty();
        set_candidate_row(std::move(candidate));
        const int row = static_cast<int>(candidates.size()) - 1;
        table->selectRow(row);
        if (!closing)
          start_candidate_batch(candidate_key(candidates[row]), true, preparing);
        """,
        "experiment one-row batch",
    )
    statement_texts(
        dialog,
        """
        if (!owner_workspace && !candidate.has_selected_frames && candidate.baseline_sequence != 0 &&
            candidate.selection_owner_sequence == candidate.sequence) {
          Candidate* baseline = baseline_for(candidate);
          if (!baseline || !baseline->complete || !baseline->workspace) {
            candidate.failure = <other>;
            if (baseline && !baseline->failure.isEmpty())
              candidate.failure += QString( <other> ).arg(baseline->sequence).arg(baseline->failure);
            (void)persist_candidate(candidate, "failed");
            (void)release_reservation(candidate);
            table->item(candidate.row, 5)->setText(candidate.failure);
            table->item(candidate.row, 5)->setToolTip(candidate.failure);
            append_output_message(QString( <other> ).arg(candidate.sequence).arg(candidate.failure));
            QTimer::singleShot(0, dialog, [this]() { launch_next_candidate(); });
            return;
          }
          candidate.phase = CandidatePhase::kScan;
        }
        """,
        "experiment player scan rule",
    )
    statement_texts(
        dialog,
        """
        if (!candidate.has_selected_frames && candidate.selection_owner_sequence != 0 &&
            candidate.selection_owner_sequence != candidate.sequence) {
          Candidate* owner = selection_owner_for(candidate);
          if (!owner || !owner->has_selected_frames || !owner->workspace || owner->selection_reuse_blocked) {
            candidate.failure = <other>;
            if (owner && !owner->failure.isEmpty())
              candidate.failure += QString( <other> ).arg(owner->sequence).arg(owner->failure);
        """,
        "experiment shared selection rule",
    )
    # The status line and the bar from the batch's start to its end. The bar
    # shows a percentage: of the table's rows, how far the walk over them is.
    percent, starting = statement_texts(
        dialog,
        """
        progress->setRange(0, static_cast<int>(candidates.size()));
        progress->setFormat( <text> );
        progress->setValue(0);
        show_status(QString( <text> ).arg(candidates.size()));
        update_controls();
        launch_next_candidate();
        """,
        "experiment batch start",
    )
    if percent != "%p%":
        raise ValueError("Qt experiment progress changed; review the shared control")
    result["progress.batch"] = "{}%"
    # Each row first has its saved frames checked, then its process started.
    result["cell.status.preparing"] = statement_texts(
        dialog,
        """
        preparation_worker = worker;
        table->item(candidate.row, 5)->setText( <text> );
        """,
        "experiment frame preparation status",
    )[0]
    cancelled_prepared = statement_texts(
        dialog,
        """
        if (!result->ok() || cancelling || closing) {
          prepared.failure = result->ok() ? <text> : QString::fromStdString(result->status().ToString());
        """,
        "experiment frame preparation end",
    )[0]
    _, result["cell.status.calibrating"], _, calibrating = statement_texts(
        dialog,
        """
        table->item(candidate.row, 5)->setText(scanning ? <other> : <text>);
        progress->setValue(running_candidate);
        show_status(
            QString(scanning ? <other> : <text>)
                .arg(running_candidate + 1)
                .arg(candidates.size()));
        """,
        "experiment batch progress",
    )
    # The batch's end: the rows it did not reach, then the line's sentence.
    cancelled_left, _, cancelled_cell, cancelled, unfinished, complete = (
        statement_texts(
            dialog,
            """
        if (cancelling || closing || running_candidate >= static_cast<int>(candidates.size())) {
          calibration_process.reset();
          calibration_process_group = 0;
          calibration_process_token.clear();
          batch_active = false;
          for (Candidate& pending : candidates) {
            if (!pending.queued || (batch_only_row >= 0 && pending.row != batch_only_row))
              continue;
            if (!pending.selection_reuse_blocked) {
              (void)release_reservation(pending);
              pending.queued = false;
              pending.failure = <text>;
              const auto saved = persist_candidate(pending, "failed");
              if (!saved.ok())
                show_status(QString::fromStdString(saved.ToString()), true);
            }
            table->item(pending.row, 5)
                ->setText(pending.selection_reuse_blocked ? <other> : <text>);
          }
          progress->setValue(std::min(running_candidate, static_cast<int>(candidates.size())));
          const auto unfinished = std::count_if(candidates.begin(), candidates.end(), retryable_candidate);
          show_status(
              cancelling || closing
                  ? <text>
                  : unfinished > 0
                  ? QString( <text> ).arg(unfinished)
                  : <text>);
        """,
            "experiment batch end",
        )
    )
    result["status.batch.cancelling"] = statement_texts(
        dialog,
        """
        connect(s.cancel, &QPushButton::clicked, this, [&s]() {
          s.local_after_workflows = false;
          if (s.workflow && s.workflow->active()) {
            s.workflow->cancel();
            return;
          }
          s.cancelling = true;
          s.show_status( <text> );
          s.stop_calibration_process();
        });
        """,
        "experiment batch cancel",
    )[0]
    result.update(
        {
            "status.batch.starting": qt_arguments(starting, "experiment batch start"),
            "status.batch.calibrating": qt_arguments(
                calibrating, "experiment batch progress"
            ),
            "status.batch.cancelled": cancelled,
            "status.batch.unfinished": qt_arguments(unfinished, "experiment batch end"),
            "status.batch.complete": complete,
            "cell.status.cancelled": same_text(
                "experiment cancelled status",
                cancelled_run,
                cancelled_prepared,
                cancelled_left,
                cancelled_cell,
            ),
            "cell.status.calibration_failed": calibration_failed,
        }
    )
    # A row whose record belongs to an active workflow, until that workflow's
    # status gives the cell the state of the row's stage.
    owner_before, owner_after = statement_texts(
        dialog,
        """
        if (record.workflow_active)
          candidate.failure = <text> + QString::fromStdString(record.workflow_id) + <text>;
        """,
        "experiment workflow owner",
    )
    result["cell.status.workflow_owner"] = owner_before + "{}" + owner_after
    # Frame selection: the cell's word and its help, policy by policy.
    (
        result["cell.frame_selection.anchor"],
        result["help.frame_selection.anchor"],
        unavailable_selection,
        result["cell.frame_selection.unconfirmed"],
        result["help.frame_selection.unavailable"],
        result["cell.frame_selection.saved"],
        result["help.frame_selection.saved"],
        result["help.frame_selection.saved.workflow"],
        unavailable_pending,
        result["cell.frame_selection.pending"],
        result["help.frame_selection.pending"],
        result["cell.frame_selection.baseline"],
        result["cell.frame_selection.ordinary"],
        result["help.frame_selection.baseline"],
        result["help.frame_selection.ordinary"],
    ) = statement_texts(
        dialog,
        """
        static std::pair<QString, QString> frame_selection_policy(const Candidate& candidate) {
          if (candidate.settings.frame_count == 1) {
            return { <text>, <text> };
          }
          const bool frozen = candidate.has_selected_frames || !candidate.saved_selection_fingerprint.empty() ||
              (candidate.stored && !candidate.stored->selection_fingerprint.empty());
          const bool scan_planned =
              candidate.baseline_sequence != 0 || (candidate.stored && !candidate.stored->baseline_workspace_key.empty());
          const bool workflow_owned = candidate.stored && candidate.stored->workflow_active;
          const bool workflow_lock_only = workflow_owned && candidate.stored->process_token.empty() &&
              candidate.stored->process_session_id == 0 && candidate.stored->failure.empty() &&
              candidate.stored->state != "failed" && candidate.stored->state != "quarantined";
          if ((candidate.selection_reuse_blocked && !workflow_lock_only) ||
              (candidate.main_calibration && !candidate.failure.isEmpty())) {
            return { frozen || scan_planned ? <text> : <text>, <text> };
          }
          if (frozen) {
            return { <text>, QString( <text> ) + (workflow_owned ? <text> : "") };
          }
          if (scan_planned || candidate.selection_owner_sequence != 0) {
            return {
                !candidate.queued && !candidate.failure.isEmpty() && !workflow_lock_only ? <text> : <text>,
                <text> };
          }
          return {
              candidate.requires_ice_mask ? <text> : <text>,
              candidate.requires_ice_mask ? <text> : <text> };
        }
        """,
        "experiment frame selection policy",
    )
    result["cell.frame_selection.unavailable"] = same_text(
        "experiment frame selection policy", unavailable_selection, unavailable_pending
    )
    result["help.cp.edited"] = statement_texts(
        dialog,
        """
        table->item(row, 6)->setToolTip(frame_selection_policy(candidate).second);
        table->item(row, 5)->setToolTip(candidate.failure);
        if (settings.manual_control_points)
          table->item(row, 1)->setToolTip( <text> );
        """,
        "experiment cell help",
    )[0]
    # The Input lens cell's help: one camera's lines, then how the lines of
    # several are joined, each under its source's name.
    result["help.input_lens"] = qt_arguments(
        statement_texts(
            dialog,
            r"""
            const auto describe = [](const hm::stitching::StitchCameraSelection& camera) {
              const auto& lens = camera.input_lens;
              return QString( <text> )
                  .arg(camera.horizontal_fov, 0, 'g', 12)
                  .arg(QString::fromStdString(lens.optimization))
                  .arg(lens.distortion[0], 0, 'g', 12)
                  .arg(lens.distortion[1], 0, 'g', 12)
                  .arg(lens.distortion[2], 0, 'g', 12)
                  .arg(lens.center_offset[0] * 100, 0, 'g', 12)
                  .arg(lens.center_offset[1] * 100, 0, 'g', 12)
                  .arg(QString::fromStdString(lens.projection));
            };
            QStringList descriptions;
            for (const auto& [source, values] : settings.camera->input_cameras)
              descriptions << QString::fromStdString(source) + "\n" + describe(settings.camera->for_source(source));
            table->item(row, 9)->setToolTip(descriptions.empty() ? describe(*settings.camera) : descriptions.join("\n\n"));
            """,
            "experiment input lens help",
        )[0],
        "experiment input lens help",
    )
    (
        result["cell.image_size.inherited"],
        result["cell.image_size.native"],
        size_unavailable,
    ) = statement_texts(
        dialog,
        """
        QString candidate_image_size(const Candidate& candidate) const {
          try {
            const QString fixed = fixed_feature_size(candidate_matcher(candidate));
            if (!fixed.isEmpty())
              return fixed;
            if (!candidate.settings.control_point_resolution)
              return <text>;
            const auto& resolution = *candidate.settings.control_point_resolution;
            return resolution == "native" ? <text> : QString::fromStdString(resolution).toUpper();
          } catch (const std::exception&) {
            return <text>;
          }
        }
        """,
        "experiment image size",
    )
    (
        result["cell.matcher.filters_off"],
        result["cell.matcher.ransac_off"],
        result["cell.matcher.homography_off"],
        matcher_unavailable,
    ) = statement_texts(
        dialog,
        """
        if (candidate.settings.control_point_filtering && !candidate.settings.manual_control_points) {
          const auto filtering = *candidate.settings.control_point_filtering;
          if (!filtering.epipolar_ransac && !filtering.homography_consistency)
            label += <text>;
          else if (!filtering.epipolar_ransac)
            label += <text>;
          else if (!filtering.homography_consistency)
            label += <text>;
        }
        return label;
        } catch (const std::exception&) {
          return <text>;
        }
        """,
        "experiment matcher label",
    )
    result["cell.unavailable"] = same_text(
        "experiment unavailable cell", size_unavailable, matcher_unavailable
    )
    # The table's columns, in their order, and the help of the second one.
    *headers, result["help.cp_header"] = statement_texts(
        dialog,
        """
        s.table->setObjectName("stitchExperimentCandidates");
        s.table->setHorizontalHeaderLabels(
            { <text>,
             <text>,
             <text>,
             <text>,
             <text>,
             <text>,
             <text>,
             <text>,
             <text>,
             <text>,
             <text> });
        s.table->horizontalHeaderItem(1)->setToolTip( <text> );
        """,
        "experiment table header",
    )
    columns = (
        "candidate",
        "cp",
        "frames",
        "first_frame",
        "rotation",
        "status",
        "frame_selection",
        "image_size",
        "matcher",
        "input_lens",
        "match_selection",
    )
    result.update(
        {
            f"table.header.{name}": header
            for name, header in zip(columns, headers, strict=True)
        }
    )
    # What stands in the dialog without an object name: the two view tabs,
    # the title over the preview, the label of the row that holds the player
    # search's two controls, and the one entry of Match selection that is no
    # selection policy. A tab's text is what Qt draws on it.
    _, preview_tab, _, workflow_tab = statement_texts(
        dialog,
        """
        s.view_tabs->setObjectName("stitchExperimentViewTabs");
        s.view_tabs->addTab(preview_panel, tab_icon( <other> ), <text> );
        s.view_tabs->addTab(workflow_panel, tab_icon( <other> ), <text> );
        splitter->addWidget(s.view_tabs);
        """,
        "experiment view tabs",
    )
    result.update(
        {"tab.preview": qt_text(preview_tab), "tab.workflow": qt_text(workflow_tab)}
    )
    result["group.preview"] = statement_texts(
        dialog,
        """
        auto* preview_header = new QHBoxLayout();
        preview_header->addWidget(new QLabel( <text>, preview_panel));
        """,
        "experiment preview title",
    )[0]
    result["group.player_search"] = statement_texts(
        dialog,
        """
        auto* player_options = new QHBoxLayout();
        player_options->addWidget(s.prefer_player_frames);
        player_options->addWidget(s.scan_duration);
        matrix_layout->addRow( <text>, player_options);
        """,
        "experiment player search row",
    )[0]
    result["choice.match_selection.both"] = statement_texts(
        dialog,
        """
        s.control_point_selection->setObjectName("stitchExperimentControlPointSelection");
        s.control_point_selection->addItem( <other>, "quality-coverage");
        s.control_point_selection->addItem( <other>, "legacy");
        s.control_point_selection->addItem( <text>, "both");
        s.control_point_selection->setToolTip(
        """,
        "experiment match selection entries",
    )[2]

    # View runner log, for a row: what a log that cannot be read says, the
    # viewer's title, and the line over a log of which only the end is shown.
    unreadable, title, truncated = statement_texts(
        dialog,
        """
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) {
          show_status( <text> + file.errorString(), true);
          return;
        }
        constexpr qint64 maximum = 1024 * 1024;
        const bool truncated = file.size() > maximum;
        if (truncated)
          file.seek(file.size() - maximum);
        const QByteArray bytes = file.read(maximum);
        QDialog viewer(dialog);
        viewer.setObjectName("stitchExperimentRunnerLogViewer");
        viewer.setWindowTitle(QString( <text> ).arg(candidates[row].sequence));
        viewer.resize(1050, 650);
        auto* layout = new QVBoxLayout(&viewer);
        auto* location = new QLabel((truncated ? <text> : "") + path);
        """,
        "experiment runner log viewer",
    )
    result["refusal.log.unreadable"] = unreadable + "{}"
    result["log.title"] = qt_arguments(title, "experiment runner log viewer")
    result["log.truncated"] = truncated + "{}"
    result["log.close"] = qt_text(
        statement_texts(
            dialog,
            """
            contents->setObjectName("stitchExperimentRetainedRunnerLog");
            contents->setReadOnly(true);
            layout->addWidget(contents, 1);
            auto* close = new QPushButton(action_icon(ActionIcon::Close), <text> );
            QObject::connect(close, &QPushButton::clicked, &viewer, &QDialog::accept);
            """,
            "experiment runner log viewer button",
        )[0]
    )
    before, after = statement_texts(
        dialog,
        """
        QString location = <text> + QString::fromStdString(store->directory.string()) + <text>;
        """,
        "experiment cache line",
    )
    result["cache.location"] = before + "{}" + after

    # Inspect calibration frames opens a window on the selected row: its
    # title, and the one button that leads to the match editor. The button has
    # two labels, by what the row saved, and a help for each.
    result["frames.title"] = qt_arguments(
        statement_texts(
            dialog,
            """
            viewer.setObjectName("stitchExperimentFrameInspector");
            viewer.setWindowTitle(QString( <text> ).arg(candidates[row].sequence));
            """,
            "experiment frames window",
        )[0],
        "experiment frames window",
    )
    (
        edit_matches,
        edit_copy,
        controls["state_help"]["stitchExperimentEditMatches.editable"],
        controls["state_help"]["stitchExperimentEditMatches.copy"],
    ) = statement_texts(
        dialog,
        """
        bool editable = false;
        const auto config =
            hm::stitching::load_game_config_file(candidates[row].workspace->game_directory / "_hockeymon/config.yaml");
        if (config.ok() && config->has_value()) {
          const YAML::Node saved = (**config)["hstream_ui"]["stitching_calibration"]["match_snapshot"];
          editable = saved && saved.IsScalar();
        }
        auto* footer = new QHBoxLayout();
        auto* edit = new QPushButton(
            action_icon(editable ? ActionIcon::Inspect : ActionIcon::Prepare),
            editable ? <text> : <text>);
        edit->setObjectName("stitchExperimentEditMatches");
        edit->setToolTip(editable ? <text> : <text>);
        edit->setEnabled(store && store_error.isEmpty() && !batch_active && !(workflow && workflow->active()));
        """,
        "experiment frames edit button",
    )
    result["frames.edit.matches"], result["frames.edit.copy"] = (
        qt_text(edit_matches),
        qt_text(edit_copy),
    )

    # What the dialog says of match editing: the three kinds of work, and the
    # refusal while other work has the dialog.
    result["status.matches.loading"] = statement_texts(
        dialog,
        """
        editor.exec();
        });
        QObject::connect(worker, &QThread::finished, worker, &QObject::deleteLater);
        show_status( <text> );
        worker->start();
        update_controls();
        }
        """,
        "experiment match loading",
    )[0]
    result["status.matches.preparing"], result["status.matches.saving"] = (
        statement_texts(
            dialog,
            "show_status(preparing ? <text> : <text>);",
            "experiment match candidate",
        )
    )
    result["refusal.matches.busy"] = statement_texts(
        dialog,
        """
        if (report_refusal && !closing && row >= 0 && row < static_cast<int>(candidates.size()) &&
            candidates[row].workspace)
          show_status( <text>, true);
        return;
        """,
        "experiment match refusal",
    )[0]
    _, saving_matches, preparing_copy, needs_idle = statement_texts(
        dialog,
        """
        const QString reason = !store ? QString( <other> )
                                      : QString(edited ? <text> : <text>) + <text>;
        show_status(reason, true);
        if (editor)
          editor->setSaving(false, reason);
        """,
        "experiment match candidate refusal",
    )
    result.update(
        {
            "refusal.matches.saving": saving_matches + needs_idle,
            "refusal.matches.copy": preparing_copy + needs_idle,
        }
    )
    # Edit matches… on a row that saved no matches: the worker's status, which
    # the line shows as an error behind the name of the status code.
    result["refusal.matches.unavailable"] = statement_texts(
        dialog,
        """
        const auto snapshot = (**config)["hstream_ui"]["stitching_calibration"]["match_snapshot"];
        if (!snapshot || !snapshot.IsScalar()) {
          result->status = absl::NotFoundError( <text> );
          return;
        }
        """,
        "experiment match snapshot refusal",
    )[0]
    statement(
        dialog,
        """
        if (!result->status.ok()) {
          show_status(QString::fromStdString(result->status.ToString()), true);
          return;
        }
        const auto expected = result->matches.fingerprint;
        """,
        "experiment match snapshot refusal colour",
    )
    return result


def experiment_workflow_text(workflow):
    """The Workflow tab's sentences: what a batch that Slurm runs says of itself.

    `workflow.availability.*` stand beside the execution profile and
    `workflow.status.*` on the dialog's status line; the rest belong to the
    monitor: its summary line, a card's name, the attempt list, the lines of
    the stage details and the stage log.
    """
    result = Once()
    (
        result["help.workflow.availability.unconfigured"],
        result["workflow.availability.unconfigured"],
        result["workflow.availability.loading"],
        loading_before,
        loading_after,
    ) = statement_texts(
        workflow,
        """
        if (registry.isEmpty()) {
          const QString reason = <text>;
          profile->setToolTip(reason);
          availability->setText( <text> );
          availability->setToolTip(reason);
          controls();
          return;
        }
        profile->setToolTip({});
        availability->setText( <text> );
        availability->setToolTip( <text> + registry + <text> );
        """,
        "workflow availability",
    )
    result["help.workflow.availability.loading"] = loading_before + "{}" + loading_after
    cannot_load, result["workflow.availability.failed"], repair = statement_texts(
        workflow,
        """
        if (!error.isEmpty()) {
          const QString reason = <text> + error;
          notify(reason, true);
          profile->setToolTip(reason);
          availability->setText( <text> );
          availability->setToolTip(reason + <text> );
          controls();
          return;
        }
        """,
        "workflow profile failure",
    )
    result["help.workflow.availability.failed"] = cannot_load + "{}" + repair
    result["workflow.status.profiles_failed"] = cannot_load + "{}"
    (
        entry_open,
        entry_close,
        result["help.workflow.availability.none"],
        result["workflow.availability.none"],
        result["workflow.availability.choose"],
    ) = statement_texts(
        workflow,
        """
        profile->addItem((label.isEmpty() ? id : label) + <text> + object.value("executor").toString() + <text>, id);
        }
        profiles_ready = true;
        if (profile->count() == 1) {
          const QString reason = <text>;
          profile->setToolTip(reason);
          availability->setText( <text> );
          availability->setToolTip(reason);
        } else {
          availability->setText( <text> );
          availability->setToolTip({});
        }
        """,
        "workflow profiles",
    )
    result["workflow.profile"] = "{}" + entry_open + "{}" + entry_close
    result["workflow.profile.retained"] = (
        "{}"
        + statement_texts(
            workflow,
            "profile->addItem(profile_id + <text>, profile_id);",
            "workflow retained profile",
        )[0]
    )

    # Start batch with a profile: the monitor's line while the request is on
    # its way, then what the status line says of its answer.
    result["workflow.summary.submitting"] = (
        statement_texts(
            workflow,
            """
        if (!exporting) {
          workflow = id;
          snapshot = {{"workflow_id", id}, {"state", "submitting"}, {"epoch", 0}, {"nodes", QJsonArray{}}};
          showMonitor(true);
          summary->setText( <text> + id);
        """,
            "workflow submission",
        )[0]
        + "{}"
    )
    unconfirmed = statement_texts(
        workflow,
        """
        } else {
          notifyUnconfirmed(error + <text>);
          refresh();
        }
        """,
        "workflow submission failure",
    )[0]
    result["workflow.status.unconfirmed"] = "{}" + unconfirmed
    result["workflow.status.submitted"], result["workflow.status.unanswered"] = (
        statement_texts(
            workflow,
            """
        if (currentSnapshot(result)) {
          render(result);
          notify( <text> );
        } else {
          notifyUnconfirmed( <text> );
          refresh();
        }
        """,
            "workflow submission answer",
        )
    )
    # The sentence that takes an unconfirmed one's place once the workflow's
    # state is known again.
    (
        confirmed_before,
        confirmed_after,
        result["workflow.status.confirmed.cleanup"],
        result["workflow.status.confirmed.succeeded"],
        result["workflow.status.confirmed.failed"],
        result["workflow.status.recovered"],
    ) = statement_texts(
        workflow,
        """
        QString value = <text> + state + <text>;
        bool error = state == "failed" || state == "recovery";
        if (terminal(state) && !snapshot.value("owner_released").toBool())
          value += <text>;
        else if (state == "succeeded")
          value += <text>;
        else if (error)
          value += <text>;
        else if (!terminal(state))
          value = <text>;
        """,
        "workflow confirmation",
    )
    result["workflow.status.confirmed"] = confirmed_before + "{}" + confirmed_after
    # Reading the workflow's state failed, or answered for an earlier one.
    (
        unavailable_before,
        unavailable_state,
        status_before,
        status_after,
        result["workflow.status.waiting"],
    ) = statement_texts(
        workflow,
        """
        if (!error.isEmpty()) {
          summary->setText( <text> + workflow + <text> + error);
          notifyUnconfirmed( <text> + error + <text> );
          return;
        }
        if (!currentSnapshot(result)) {
          notifyUnconfirmed( <text> );
        """,
        "workflow monitoring failure",
    )
    result["workflow.status.unavailable"] = status_before + "{}" + status_after
    result["workflow.summary.unavailable"] = (
        unavailable_before + "{}" + unavailable_state + "{}"
    )

    # A retry whose answer does not prove what became of it, and a status
    # that is older than the retry. Each is an unconfirmed notice, which the
    # status line shows as an error.
    retry_unconfirmed = statement_texts(
        workflow,
        """
        if (retry_epoch >= 0) {
          notifyUnconfirmed(error + <text>);
          refresh();
        } else
        """,
        "workflow retry failure",
    )[0]
    result["workflow.status.retry.unconfirmed"] = "{}" + retry_unconfirmed
    result["workflow.status.retry.waiting"] = statement_texts(
        workflow,
        """
        if (retry_epoch >= 0) {
          if (result.value("workflow_id").toString() != workflow || !result.value("epoch").isDouble() ||
              result.value("epoch").toInt(-1) < retry_epoch) {
            notifyUnconfirmed( <text> );
            return;
          }
        """,
        "workflow retry status",
    )[0]
    statement(
        workflow,
        """
        void notifyUnconfirmed(const QString& value) {
          const auto previous = transient_notice;
          notify(value, true, previous);
          transient_notice = value;
        }
        """,
        "workflow unconfirmed notice",
    )
    # The monitor. Its line names the workflow and its state.
    summary_before, summary_between, result["workflow.summary.waiting_release"] = (
        statement_texts(
            workflow,
            """
        summary->setText(
            <text> + workflow + <text> + snapshot.value("state").toString() +
            (terminal(snapshot.value("state").toString()) && !snapshot.value("owner_released").toBool()
                 ? <text>
                 : ""));
        """,
            "workflow summary",
        )
    )
    result["workflow.summary"] = summary_before + "{}" + summary_between + "{}"
    same_text("workflow summary", summary_before, unavailable_before)
    result["workflow.card.name"] = (
        "{}"
        + statement_texts(
            workflow,
            "button->setAccessibleName(stageLabel(node) + <text> + stageStatus(node));",
            "workflow card name",
        )[0]
        + "{}"
    )
    result["workflow.attempt"] = qt_arguments(
        statement_texts(
            workflow,
            """
            attempt->addItem(
                QString( <text> )
                    .arg(saved.value("epoch").toInt())
                    .arg(saved.value("state").toString(), saved.value("id").toString().left(8)),
                saved.value("id").toString());
            """,
            "workflow attempt label",
        )[0],
        "workflow attempt label",
    )
    # A stage's name, by its kind: as a plan names it, and as the monitor
    # renames the stages of a plan sealed with the earlier names.
    (
        create,
        retained,
        baseline,
        scan,
        materialize,
        reuse,
        run,
        numbered,
    ) = statement_texts(
        workflow,
        """
        QString replacement;
        if (kind == "experiment-create" && prefix == "Prepare")
          replacement = <text>;
        else if (kind == "experiment-create" && prefix == "Prepare retained frames")
          replacement = <text>;
        else if (kind == "experiment-baseline" && prefix == "Baseline")
          replacement = <text>;
        else if (kind == "experiment-scan" && prefix == "Scan")
          replacement = <text>;
        else if (kind == "experiment-materialize" && prefix == "Materialize")
          replacement = <text>;
        else if (kind == "experiment-reuse-selection" && prefix == "Selection")
          replacement = <text>;
        else if (kind == "experiment-run" && prefix == "Solve")
          replacement = <text>;
        return replacement.isEmpty() ? label : replacement + (separator < 0 ? "" : <text> + label.mid(separator + 3));
        """,
        "workflow stage names",
    )
    limit_before, limit_after, *planned, planned_retained = statement_texts(
        workflow,
        """
        QString label = phase == "run"   ? <text> + QString::number(row.workspace.settings.control_points) + <text>
            : phase == "create"          ? <text>
            : phase == "baseline"        ? <text>
            : phase == "scan"            ? <text>
            : phase == "materialize"     ? <text>
            : phase == "reuse-selection" ? <text>
                                         : phase;
        if (phase == "create" &&
            (!row.saved_selection_fingerprint.empty() ||
             (!row.selection_fingerprint.empty() &&
              (row.selection_workspace || row.result_workspace || row.state == "complete"))))
          label = <text>;
        """,
        "workflow planned stage names",
    )
    if (
        planned != [create, baseline, scan, materialize, reuse]
        or planned_retained != retained
    ):
        raise ValueError("Qt workflow stage names changed; review the shared control")
    if not limit_before.startswith(run):
        raise ValueError("Qt workflow stage names changed; review the shared control")
    result.update(
        {
            "workflow.stage.create": create,
            "workflow.stage.create.retained": retained,
            "workflow.stage.baseline": baseline,
            "workflow.stage.scan": scan,
            "workflow.stage.materialize": materialize,
            "workflow.stage.reuse_selection": reuse,
            "workflow.stage.run": run,
            "workflow.stage.run.limit": limit_before + "{}" + limit_after,
            "workflow.stage.numbered": "{}" + numbered + "{}",
        }
    )
    (
        result["help.workflow.stage.create.retained"],
        result["help.workflow.stage.create"],
        result["help.workflow.stage.baseline"],
        result["help.workflow.stage.scan"],
        result["help.workflow.stage.materialize"],
        result["help.workflow.stage.reuse_selection"],
        result["help.workflow.stage.run"],
    ) = statement_texts(
        workflow,
        """
        QString stagePurpose(const QJsonObject& node) {
          const auto kind = node.value("kind").toString();
          if (kind == "experiment-create")
            return stageLabel(node).contains("retained frames") ? <text> : <text>;
          if (kind == "experiment-baseline")
            return <text>;
          if (kind == "experiment-scan")
            return <text>;
          if (kind == "experiment-materialize")
            return <text>;
          if (kind == "experiment-reuse-selection")
            return <text>;
          if (kind == "experiment-run")
            return <text>;
          return {};
        }
        """,
        "workflow stage purposes",
    )
    planned_number = statement_texts(
        workflow,
        """
        {"label", label + <text> + QString::number(row.sequence)},
        """,
        "workflow planned stage number",
    )[0]
    same_text("workflow stage names", numbered, planned_number)
    # The Stage selector lists each stage by its name and its state.
    stage_entry = statement_texts(
        workflow,
        """
        stage->addItem(stageLabel(row) + <text> + row.value("state").toString(), row.value("id").toString());
        """,
        "workflow stage entry",
    )[0]
    result["workflow.stage.entry"] = "{}" + stage_entry + "{}"
    # The lines under a stage's purpose, on its card's help and in its details.
    result["workflow.card.allocation.cpu"], gpus = statement_texts(
        workflow,
        """
        const auto gpus = node.value("resources").toObject().value("gpus").toInt();
        lines << (gpus == 0 ? <text> : QString( <text> ).arg(gpus));
        """,
        "workflow stage allocation",
    )
    result["workflow.card.allocation.gpu"] = qt_arguments(
        gpus, "workflow stage allocation"
    )
    prerequisites, none_before, used_by, none_after = statement_texts(
        workflow,
        r"""
        lines << <text> + (prerequisites.isEmpty() ? <text> : prerequisites.join(", "));
        lines << <text> + (dependents.isEmpty() ? <text> : dependents.join(", "));
        return lines.join("\n");
        """,
        "workflow stage relations",
    )
    result.update(
        {
            "workflow.card.prerequisites": prerequisites + "{}",
            "workflow.card.used_by": used_by + "{}",
            "workflow.card.none": same_text(
                "workflow stage relations", none_before, none_after
            ),
        }
    )
    ran_before, ran_after, hint = statement_texts(
        workflow,
        """
        QString tip = stageDescription(node, nodes_);
        if (const auto work_time = stageWorkTime(node))
          tip += <text> + hm::ui::elapsed_text(*work_time) + <text>;
        button->setToolTip(tip + <text>);
        """,
        "workflow card help",
    )
    if not ran_before.startswith("\n") or not hint.startswith("\n"):
        raise ValueError("Qt workflow card help changed; review the shared control")
    result["workflow.card.ran"] = ran_before[1:] + "{}" + ran_after
    result["workflow.card.log_hint"] = hint[1:]
    result["workflow.card.log"] = (
        statement_texts(
            workflow,
            "log->setToolTip( <text> + stageLabel(node));",
            "workflow card log button",
        )[0]
        + "{}"
    )
    result["workflow.card.status"] = (
        "{}"
        + statement_texts(
            workflow,
            "return work_time ? state + <text> + hm::ui::elapsed_text(*work_time) : state;",
            "workflow card status",
        )[0]
        + "{}"
    )
    # The stage details, line by line: each label is written before its value.
    (
        state_line,
        stage_line,
        attempt_line,
        epoch_open,
        epoch_close,
        result["workflow.details.scheduler_id"],
        result["workflow.details.host"],
        result["workflow.details.cluster"],
        result["workflow.details.reason"],
        resources_line,
    ) = statement_texts(
        workflow,
        r"""
        QString value = stageLabel(node) + "\n" + stageDescription(node, snapshot.value("nodes").toArray()) +
            <text> + node.value("state").toString() + <text> + node.value("id").toString();
        if (!saved.isEmpty()) {
          value += <text> + saved.value("id").toString() + <text> +
              QString::number(saved.value("epoch").toInt()) + <text>;
          for (const auto& item :
               {std::pair<QString, QString>{"scheduler_id", <text>},
                {"host", <text>},
                {"cluster", <text>},
                {"reason", <text>}})
            if (!fields.value(item.first).toString().isEmpty())
              value += "\n" + item.second + ": " + fields.value(item.first).toString();
        }
        if (node.contains("resources"))
          value += <text> +
              QString::fromUtf8(QJsonDocument(node.value("resources").toObject()).toJson(QJsonDocument::Compact));
        """,
        "workflow stage details",
    )
    lines = [state_line, stage_line, attempt_line, resources_line]
    if any(not line.startswith("\n") or not line.endswith(": ") for line in lines):
        raise ValueError("Qt workflow stage details changed; review the shared control")
    result.update(
        {
            "workflow.details.state": state_line[1:] + "{}",
            "workflow.details.stage": stage_line[1:] + "{}",
            "workflow.details.attempt": attempt_line[1:]
            + "{}"
            + epoch_open
            + "{}"
            + epoch_close,
            "workflow.details.resources": resources_line[1:] + "{}",
        }
    )
    # The stage log: its window's title, and what stands in the log's place
    # while there is none to show or it is on its way.
    result["workflow.log.title"] = (
        statement_texts(
            workflow,
            "log_view->window()->setWindowTitle( <text> + stageLabel(selectedNode()));",
            "workflow stage log title",
        )[0]
        + "{}"
    )
    none, loading = statement_texts(
        workflow,
        """
        if (!owner->hasSelection() || selected_attempt.isEmpty()) {
          setLogContents( <text> + details->toPlainText(), source);
          return;
        }
        if (changed) {
          setLogContents(details->toPlainText() + <text>, source);
        }
        """,
        "workflow stage log",
    )
    if not none.endswith("\n\n") or not loading.startswith("\n\n"):
        raise ValueError("Qt workflow stage log changed; review the shared control")
    result["workflow.log.none"] = none[:-2]
    result["workflow.log.loading"] = loading[2:]
    result["workflow.log.close"] = qt_text(
        statement_texts(
            workflow,
            """
            log->setObjectName("stitchWorkflowLog");
            log->setReadOnly(true);
            log->setMaximumBlockCount(20000);
            layout->addWidget(log);
            auto* close = new QPushButton(action_icon(ActionIcon::Close), <text>, dialog);
            """,
            "workflow stage log button",
        )[0]
    )
    # The profile selector's own entry, which stands before the registry's
    # profiles, and the title of the window the monitor expands into.
    result["choice.profile.local"] = statement_texts(
        workflow,
        """
        s.profile->setObjectName("stitchWorkflowProfile");
        s.profile->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        s.profile->setMinimumContentsLength(12);
        s.profile->addItem( <text>, "");
        """,
        "workflow local profile",
    )[0]
    result["workflow.window.title"] = statement_texts(
        workflow,
        """
        dialog->setObjectName("stitchWorkflowExpandedWindow");
        dialog->setWindowTitle( <text> );
        """,
        "workflow expanded window",
    )[0]
    return result


def match_editor_text(editor, controls):
    """The match editor: its sentences, and its fixed labels.

    Its status line and what an image that cannot be shown says are
    sentences. Of its fixed words, a control that has an object name gives
    them to `controls`: the Frame pair selector's label, the four coordinate
    fields' (named by number), the buttons that are named where `action`
    builds them, the two buttons of the discard question, and a camera
    view's help, which both views are built with. Add match and the window
    button have two texts by state and stay here, as do the window's title,
    which is the dialog's own text, and the words without an object name:
    the selectors' entries, the titles over the views, the buttons under
    each view and the discard question.
    """
    result = Once()
    labels = controls["control_labels"]
    result["editor.title"] = statement_texts(
        editor,
        """
        setObjectName("matchEditorDialog");
        setWindowTitle( <text> );
        """,
        "match editor title",
    )[0]
    result["editor.pair"] = qt_arguments(
        statement_texts(
            editor,
            "s.pairs->addItem(QString( <text> ).arg(i + 1));",
            "match editor pair entries",
        )[0],
        "match editor pair entries",
    )
    result["editor.match"] = qt_arguments(
        statement_texts(
            editor,
            "selection->addItem(QString( <text> ).arg(i + 1));",
            "match editor match entries",
        )[0],
        "match editor match entries",
    )
    # The window button: what it is built with, and its text by state.
    maximize = statement_texts(
        editor,
        """
        s.maximize->setIcon(action_icon(ActionIcon::Expand));
        s.maximize->setText( <text> );
        """,
        "match editor window button",
    )[0]
    restore, maximize_again = statement_texts(
        editor,
        """
        impl_->maximize->setText(isMaximized() ? <text> : <text>);
        impl_->maximize->setIcon(action_icon(isMaximized() ? ActionIcon::Restore : ActionIcon::Expand));
        """,
        "match editor window button state",
    )
    right_title, left_title = statement_texts(
        editor,
        """
        for (int camera = 0; camera < 2; ++camera) {
          auto* group = new QGroupBox(camera ? <text> : <text>);
          auto* layout = new QVBoxLayout(group);
          auto* view = new MatchView(group);
        """,
        "match editor view titles",
    )
    # The buttons under each view have no object name.
    zoom_out, zoom_in, actual, fit, find = statement_texts(
        editor,
        """
        const auto button = [&](const QString& text, ActionIcon icon, std::function<void()> action) {
          auto* control = new QPushButton(action_icon(icon), text);
          control->setAutoDefault(false);
          connect(control, &QPushButton::clicked, this, std::move(action));
          nav->addWidget(control);
        };
        button( <text>, ActionIcon::ZoomOut, [view] { view->zoom(0.8); });
        button( <text>, ActionIcon::ZoomIn, [view] { view->zoom(1.25); });
        button( <text>, ActionIcon::ActualSize, [view] { view->actualSize(); });
        button( <text>, ActionIcon::Fit, [view] { view->fit(); });
        button( <text>, ActionIcon::Inspect, [&s, camera] {
        """,
        "match editor view buttons",
    )
    # The coordinate fields are named by number; each label is its side and its axis.
    left, right, vertical, horizontal = statement_texts(
        editor,
        """
        for (int i = 0; i < 4; ++i) {
          values->addWidget(new QLabel(QString(i < 2 ? <text> : <text>).arg(i % 2 ? <text> : <text>)));
          auto* field = new QDoubleSpinBox();
          s.coordinates[i] = field;
          field->setObjectName(QString("matchEditorCoordinate%1").arg(i));
        """,
        "match editor coordinates",
    )
    for index in range(4):
        side = qt_arguments(left if index < 2 else right, "match editor coordinates")
        if side.count("{}") != 1:
            raise ValueError(
                "Qt match editor coordinates changed; review the shared control"
            )
        labels[f"matchEditorCoordinate{index}"] = side.replace(
            "{}", vertical if index % 2 else horizontal
        )
    # The buttons along the bottom take their object name where `action` builds them.
    statement(
        editor,
        """
        const auto action = [&](const QString& text, const QString& name, ActionIcon icon, std::function<void()> callback) {
          auto* button = new QPushButton(action_icon(icon), text);
          button->setObjectName(name);
        """,
        "match editor button names",
    )
    add = statement_texts(
        editor,
        's.add = action( <text>, "matchEditorAdd", ActionIcon::Add, [&s] {',
        "match editor add button",
    )[0]
    cancel_adding, add_again = statement_texts(
        editor,
        """
        add->setText(adding ? <text> : <text>);
        add->setIcon(action_icon(adding ? ActionIcon::Cancel : ActionIcon::Add));
        """,
        "match editor add button state",
    )
    delete = statement_texts(
        editor,
        's.remove = action( <text>, "matchEditorDelete", ActionIcon::Delete, [&s] {',
        "match editor delete button",
    )[0]
    undo, redo, reset = statement_texts(
        editor,
        """
        s.undo = action( <text>, "matchEditorUndo", ActionIcon::Undo, [&s] { s.travel(false); });
        s.redo = action( <text>, "matchEditorRedo", ActionIcon::Next, [&s] { s.travel(true); });
        s.reset = action( <text>, "matchEditorReset", ActionIcon::Reset, [&s] { s.resetAutomatic(); });
        """,
        "match editor history buttons",
    )
    cancel, save = statement_texts(
        editor,
        """
        actions->addStretch();
        action( <text>, "matchEditorCancel", ActionIcon::Cancel, [this] { reject(); });
        s.save = action( <text>, "matchEditorSave", ActionIcon::Save, [this] {
        """,
        "match editor closing buttons",
    )
    # Close with unsaved edits asks; the question's buttons have object names.
    (
        result["editor.discard.title"],
        result["editor.discard.text"],
        discard,
        keep,
    ) = statement_texts(
        editor,
        """
        if (s.changed()) {
          s.close_prompt_active = true;
          QMessageBox prompt(
              QMessageBox::Question,
              <text>,
              <text>,
              QMessageBox::NoButton,
              this);
          prompt.setObjectName("matchEditorDiscardPrompt");
          auto* discard = prompt.addButton( <text>, QMessageBox::DestructiveRole);
          discard->setObjectName("matchEditorDiscardChanges");
          discard->setIcon(action_icon(ActionIcon::Delete));
          auto* keep = prompt.addButton( <text>, QMessageBox::RejectRole);
          keep->setObjectName("matchEditorKeepEditing");
        """,
        "match editor discard question",
    )
    what = "match editor buttons"
    result.update(
        {
            "editor.window.maximize": qt_text(
                same_text(what, maximize, maximize_again)
            ),
            "editor.window.restore": qt_text(restore),
            "editor.view.left": qt_text(left_title),
            "editor.view.right": qt_text(right_title),
            "editor.zoom.out": qt_text(zoom_out),
            "editor.zoom.in": qt_text(zoom_in),
            "editor.zoom.actual": qt_text(actual),
            "editor.zoom.fit": qt_text(fit),
            "editor.find": qt_text(find),
            "editor.add": qt_text(same_text(what, add, add_again)),
            "editor.add.cancel": qt_text(cancel_adding),
        }
    )
    labels.update(
        {
            "matchEditorDelete": qt_text(delete),
            "matchEditorUndo": qt_text(undo),
            "matchEditorRedo": qt_text(redo),
            "matchEditorReset": qt_text(reset),
            "matchEditorCancel": qt_text(cancel),
            "matchEditorSave": qt_text(save),
            "matchEditorDiscardChanges": qt_text(discard),
            "matchEditorKeepEditing": qt_text(keep),
        }
    )
    statement(
        editor,
        """
        auto* view = new MatchView(group);
        s.views[camera] = view;
        view->setObjectName(camera ? "matchEditorRight" : "matchEditorLeft");
        """,
        "match editor view names",
    )
    view_help = statement_texts(
        editor,
        """
        setMouseTracking(true);
        setToolTip( <text> );
        }
        """,
        "match editor view help",
    )[0]
    controls["control_help"].update(
        {"matchEditorLeft": view_help, "matchEditorRight": view_help}
    )
    (
        result["editor.image.missing"],
        result["editor.image.dimensions"],
        decode,
        _,
        _,
    ) = statement_texts(
        editor,
        """
        if (!info.isFile() || info.isSymLink())
          return <text>;
        QImageReader reader(filename, "png");
        const QSize size = reader.size();
        if (size != QSize(expected.width, expected.height) || size.width() <= 0 || size.height() <= 0 ||
            size.width() > hm::stitching::kMaximumEditableImageDimension ||
            size.height() > hm::stitching::kMaximumEditableImageDimension ||
            qint64(size.width()) * size.height() > kMaximumImagePixels)
          return <text>;
        QImage decoded = readCalibrationPng(filename, size, true);
        if (decoded.isNull())
          decoded = reader.read();
        if (decoded.isNull())
          return <text> + reader.errorString();
        if (decoded.size() != size)
          return <other>;
        image_->setPixmap(QPixmap::fromImage(decoded.convertToFormat(QImage::Format_RGB32)));
        ready_ = !image_->pixmap().isNull();
        fit();
        return ready_ ? QString() : QString( <other> );
        """,
        "match editor image",
    )
    result["editor.image.decode"] = decode + "{}"
    (
        result["editor.status.saving"],
        result["editor.status.add.right"],
        result["editor.status.add.left"],
        result["editor.status.add"],
        matches,
        result["editor.status.none"],
    ) = statement_texts(
        editor,
        """
        if (saving)
          status->setText( <text> );
        else if (!image_error.isEmpty())
          status->setText(image_error);
        else if (adding)
          status->setText(
              pending[0]       ? <text>
                  : pending[1] ? <text>
                               : <text>);
        else
          status->setText(
              validPair()
                  ? QString( <text> )
                        .arg(matches().size())
                        .arg(totalMatches())
                        .arg(set.frames.size())
                  : <text>);
        """,
        "match editor status",
    )
    result["editor.status.matches"] = qt_arguments(matches, "match editor status")
    error, right, left, identity = statement_texts(
        editor,
        """
        if (!error.isEmpty())
          image_error += QString( <text> ).arg(camera ? <text> : <text>, error);
        }
        identity->setText(QString( <text> )
                              .arg(frame.source_seconds[0], 0, 'f', 6)
                              .arg(frame.source_seconds[1], 0, 'f', 6));
        """,
        "match editor pair",
    )
    result.update(
        {
            "editor.image.error": qt_arguments(error, "match editor pair"),
            "editor.image.left": left,
            "editor.image.right": right,
            "editor.identity": qt_arguments(identity, "match editor pair"),
        }
    )
    return result


def experiment_frames_text(dialog, view, controls):
    """The calibration frames window, which Inspect calibration frames opens on the selected row.

    Its title and the button that leads to the match editor are read with
    the dialog's sentences. Here are its explanation, the table's headers
    and cells for each kind of frame set, what stands beside the two check
    boxes, the titles over its pictures, the coverage legend, the lines of
    the identity pane, its Close, and what a picture that cannot be shown
    says (`view` is the picture's own source). A picture's help and the four
    buttons over each picture have object names and go to `controls`: a
    button's object name is its picture's with a suffix, and its one word
    is its help and its name for assistive technology, since it draws an
    icon alone.
    """
    result = Once()
    (
        result["frames.explanation.players"],
        result["frames.explanation.ordinary"],
    ) = statement_texts(
        dialog,
        """
        auto* explanation = new QLabel(
            inspection->player_selected
                ? <text>
                : <text>);
        explanation->setWordWrap(true);
        """,
        "experiment frames explanation",
    )
    (
        pair,
        result["frames.header.time_after_anchor"],
        result["frames.header.people"],
        result["frames.header.bands"],
        result["frames.header.quality"],
        pair_again,
        result["frames.header.left_time"],
        result["frames.header.right_time"],
    ) = statement_texts(
        dialog,
        """
        choices->setObjectName("stitchExperimentSelectedFrames");
        choices->setHorizontalHeaderLabels(
            inspection->player_selected
                ? QStringList{ <text>, <text>, <text>, <text>, <text> }
                : QStringList{ <text>, <text>, <text>, "", ""});
        if (!inspection->player_selected) {
          choices->hideColumn(3);
          choices->hideColumn(4);
        }
        """,
        "experiment frames headers",
    )
    anchor, bands, unavailable, seconds, unavailable_right, seconds_right = (
        statement_texts(
            dialog,
            """
        const QStringList values = inspection->player_selected ? QStringList{
            index == 0 ? <text> : QString::number(index + 1),
            exact_frame_time(frame.timeline_ns - inspection->frames.front().timeline_ns),
            QString::number(frame.eligible_people),
            QString( <text> )
                .arg(frame.size_band_counts[0])
                .arg(frame.size_band_counts[1])
                .arg(frame.size_band_counts[2]),
            QString::number(frame.quality, 'g', 6),
        } : QStringList{
            QString::number(index + 1),
            frame.camera_paths[0].empty() ? <text> : QString::number(frame.source_seconds[0], 'f', 6) + <text>,
            frame.camera_paths[1].empty() ? <text> : QString::number(frame.source_seconds[1], 'f', 6) + <text>,
            "", ""};
        """,
            "experiment frames cells",
        )
    )
    (
        result["frames.matches.retained"],
        result["frames.matches.unrecorded"],
    ) = statement_texts(
        dialog,
        """
        match_status->setText(
            available ? <text>
                      : <text>);
        """,
        "experiment frames match status",
    )
    # The pictures: two cameras' and the matches', each under a title, each
    # with its object name and the four buttons that take their name from it.
    # A group's title is the text Qt draws: `&` marks a mnemonic.
    result["frames.group.left"], result["frames.group.right"] = map(
        qt_text,
        statement_texts(
            dialog,
            """
            auto* group = new QGroupBox(camera == 0 ? <text> : <text>);
            camera_groups[camera] = group;
            """,
            "experiment frames camera titles",
        ),
    )
    left_view, right_view = statement_texts(
        dialog,
        """
        camera_images[camera] = new CalibrationFrameView(group);
        camera_images[camera]->setObjectName(
            camera == 0 ? <name> : <name>);
        add_image_navigation(image_layout, camera_images[camera]);
        """,
        "experiment frames camera pictures",
        name=rf"({LITERAL})",
    )
    matches_title, matches_view = statement_texts(
        dialog,
        """
        auto* match_group = new QGroupBox( <text> );
        auto* match_layout = new QVBoxLayout(match_group);
        auto* match_image = new CalibrationFrameView(match_group);
        match_image->setObjectName( <name> );
        add_image_navigation(match_layout, match_image);
        """,
        "experiment frames match picture",
        name=rf"({LITERAL})",
    )
    result["frames.group.matches"] = qt_text(matches_title)
    buttons = statement_texts(
        dialog,
        """
        void add_image_navigation(QVBoxLayout* layout, CalibrationFrameView* view) {
          auto* controls = new QHBoxLayout();
          const auto add = [&](const char* name, const char* label, ActionIcon icon, auto method) {
            auto* button = new QToolButton(view->parentWidget());
            button->setObjectName(view->objectName() + name);
            button->setIcon(action_icon(icon));
            button->setText(label);
            button->setToolTip(label);
            button->setAccessibleName(label);
            QObject::connect(button, &QToolButton::clicked, view, method);
            controls->addWidget(button);
          };
          add( <name>, <text>, ActionIcon::ZoomOut, &CalibrationFrameView::zoomOut);
          add( <name>, <text>, ActionIcon::ZoomIn, &CalibrationFrameView::zoomIn);
          add( <name>, <text>, ActionIcon::ActualSize, &CalibrationFrameView::actualSize);
          add( <name>, <text>, ActionIcon::Fit, &CalibrationFrameView::fitImage);
          controls->addStretch();
          layout->addLayout(controls);
        }
        """,
        "experiment frames picture buttons",
        name=rf"({LITERAL})",
    )
    # Two callers build them, for the two cameras' pictures and for the
    # matches': a third would give buttons under names nothing here reads.
    if len(re.findall(r"\badd_image_navigation\s*\(", dialog)) != 3:
        raise ValueError(
            "Qt experiment frames picture buttons changed; review the shared control"
        )
    hint = statement_texts(
        view,
        """
        setResizeAnchor(QGraphicsView::AnchorViewCenter);
        setToolTip( <text> );
        }
        """,
        "calibration frame picture help",
    )[0]
    for picture in (left_view, right_view, matches_view):
        controls["control_help"][picture] = hint
        for suffix, word in zip(buttons[::2], buttons[1::2], strict=True):
            controls["control_help"][picture + suffix] = word
            controls["accessible_names"][picture + suffix] = word
    coverage_title, legend = statement_texts(
        dialog,
        """
        auto* coverage_group = new QGroupBox( <text> );
        auto* coverage_layout = new QVBoxLayout(coverage_group);
        auto* coverage = new SelectedFrameCoverage(coverage_group);
        coverage->setObjectName("stitchExperimentSelectedCoverage");
        coverage_layout->addWidget(coverage, 1);
        auto* legend = new QLabel( <text> );
        legend->setWordWrap(true);
        coverage_layout->addWidget(legend);
        images->addWidget(coverage_group, 1);
        coverage_group->setVisible(inspection->player_selected);
        """,
        "experiment frames coverage",
    )
    result["frames.group.coverage"] = qt_text(coverage_title)
    result["frames.coverage.legend"] = legend
    # The identity pane: one text for the pair, then one for each camera.
    (
        identity,
        players,
        left,
        right,
        ordinary,
        left_again,
        right_again,
        result["frames.identity.no_metadata"],
        unavailable_identity,
        seconds_identity,
        fingerprint,
    ) = statement_texts(
        dialog,
        """
        QString identity = inspection->player_selected ? QString( <text> )
                                                             .arg(exact_frame_time(inspection->anchor_ns))
                                                             .arg(inspection->anchor_ns)
                                                             .arg(frame.timeline_ns)
                                                       : QString();
        for (size_t camera = 0; camera < camera_images.size(); ++camera) {
          camera_images[camera]->load(frame.thumbnails[camera]);
          identity += inspection->player_selected
              ? QString( <text> )
                    .arg(camera == 0 ? <text> : <text>)
                    .arg(QString::fromStdString(frame.camera_paths[camera]))
                    .arg(exact_frame_time(frame.source_pts_ns[camera]))
                    .arg(frame.source_pts_ns[camera])
                    .arg(frame.decoded_sequences[camera])
              : QString( <text> )
                    .arg(camera == 0 ? <text> : <text>)
                    .arg(
                        frame.camera_paths[camera].empty() ? <text>
                                                           : QString::fromStdString(frame.camera_paths[camera]))
                    .arg(
                        frame.camera_paths[camera].empty()
                            ? <text>
                            : QString::number(frame.source_seconds[camera], 'f', 9) + <text>);
        }
        if (inspection->player_selected)
          identity += <text> + QString::fromStdString(inspection->fingerprint);
        """,
        "experiment frames identity",
    )
    result["frames.close"] = qt_text(
        statement_texts(
            dialog,
            """
            footer->addWidget(edit);
            footer->addStretch();
            auto* close = new QPushButton(action_icon(ActionIcon::Close), <text> );
            QObject::connect(close, &QPushButton::clicked, &viewer, &QDialog::accept);
            footer->addWidget(close);
            """,
            "experiment frames close",
        )[0]
    )
    # What a picture says in place of an image it cannot show.
    (
        result["frames.image.pending"],
        result["frames.image.no_matches"],
        limits,
        limits_again,
        result["frames.image.unreadable"],
    ) = statement_texts(
        view,
        """
        if (!info.isFile()) {
          message_->setPlainText(
              maximum_width == 1024 ? <text>
                                    : <text>);
        } else if (info.isSymLink() || info.size() > 5 * 1024 * 1024) {
          message_->setPlainText( <text> );
        } else {
          QImageReader reader(file);
          const QSize size = reader.size();
          if (!size.isValid() || size.width() > maximum_width || size.height() > 1024) {
            message_->setPlainText( <text> );
          } else {
            image_->setPixmap(QPixmap::fromImage(reader.read()));
            if (image_->pixmap().isNull())
              message_->setPlainText( <text> );
        """,
        "calibration frame picture messages",
    )
    what = "experiment frames words"
    result.update(
        {
            "frames.header.pair": same_text(what, pair, pair_again),
            "frames.cell.anchor": anchor,
            "frames.cell.bands": qt_arguments(bands, what),
            "frames.unavailable": same_text(
                what, unavailable, unavailable_right, unavailable_identity
            ),
            "frames.seconds": "{}"
            + same_text(what, seconds, seconds_right, seconds_identity),
            "frames.identity.anchor": qt_arguments(identity, what),
            "frames.identity.players": qt_arguments(players, what),
            "frames.identity.ordinary": qt_arguments(ordinary, what),
            "frames.identity.left": same_text(what, left, left_again),
            "frames.identity.right": same_text(what, right, right_again),
            "frames.identity.fingerprint": fingerprint + "{}",
            "frames.image.limits": same_text(what, limits, limits_again),
        }
    )
    return result


def experiment_still_words(still, dialog, controls):
    """The saved panorama a ready row shows before Play: its name for assistive technology and its help."""
    statement(
        dialog,
        """
        s.still_preview = new StitchingStillPreview(s.video);
        s.still_preview->setObjectName("stitchExperimentStillPreview");
        """,
        "saved stitching image name",
    )
    (
        controls["accessible_names"]["stitchExperimentStillPreview"],
        controls["control_help"]["stitchExperimentStillPreview"],
    ) = statement_texts(
        still,
        """
        if (!image_.isNull()) {
          setProperty("calibrationImage", result->name);
          setAccessibleName( <text> );
          setToolTip( <text> );
        """,
        "saved stitching image",
    )


def experiment_opening_text(window):
    """What the main window answers to its Stitching experiments button (`opening`), and the two lines it logs for the dialog (`window`).

    The refusal for a window without a recording is held and not shared: a
    page of the browser is a recording's. While the game's own workflow owns
    it (`monitoring`), the button opens the dialog to follow that workflow
    and neither the first use nor the unsaved refusal applies.
    """
    result = Once()
    statement(
        window,
        """
        const bool monitoring = owner.ok() && owner->has_value() && (**owner).kind == "workflow" && !owner_error &&
            (**owner).workflow_directory == (canonical_game / "_hockeymon/workflows" / (**owner).id).string();
        """,
        "experiment opening while a workflow owns the game",
    )
    statement(
        window,
        """
        const bool initialize_preset = !monitoring && !has_saved_preset(settings_path);
        if (initialize_preset) {
        """,
        "experiment first use",
    )
    title, result["opening.pipeline"], second, _ = statement_texts(
        window,
        """
        if ((pipeline_process_ && pipeline_process_->state() != QProcess::NotRunning) || isArchiveFinalizing()) {
          QMessageBox::information( this, <text>, <text> );
          return;
        }
        const QString game_id = game_id_edit_ ? game_id_edit_->text().trimmed() : QString();
        const QString game_directory = gameDirectory(game_id);
        if (game_id.isEmpty() || !QFileInfo(game_directory).isDir()) {
          QMessageBox::information( this, <text>, <other> );
          return;
        }
        """,
        "experiment opening refusal",
    )
    third, result["opening.cameras"], fourth, result["opening.unsaved"] = (
        statement_texts(
            window,
            """
        if (cameras != 2 && !names_left_and_right(settings_path)) {
          QMessageBox::information( this, <text>, <text> );
          return;
        }
        } else if (!monitoring && save_preset_button_ && save_preset_button_->isEnabled()) {
          QMessageBox::information( this, <text>, <text> );
          return;
        }
        """,
            "experiment opening preset refusal",
        )
    )
    # The two messages only the desktop has are held for their title.
    fifth = statement_texts(
        window,
        """
        if (!monitoring && QFileInfo(runner).isAbsolute() && !QFileInfo::exists(runner)) {
          QMessageBox::warning( this, <text>, <other> + runner );
          return;
        }
        """,
        "experiment opening runner refusal",
    )[0]
    sixth = statement_texts(
        window,
        """
        const QString runtime_error =
            monitoring ? QString() : configure_pipeline_runtime_environment(env, working_directory, development_bazel_bin_);
        if (!runtime_error.isEmpty()) {
          QMessageBox::warning( this, <text>, runtime_error );
          return;
        }
        """,
        "experiment opening runtime refusal",
    )[0]
    seventh, result["opening.save_failed"], result["window.initialized"] = (
        statement_texts(
            window,
            """
        if (initialize_preset) {
          QString error;
          if (!savePreset(false, &error, true)) {
            QMessageBox::warning( this, <text>, error.isEmpty() ? <text> : error );
            return;
          }
          appendLog( <text> );
        }
        """,
            "experiment first use save",
        )
    )
    result["opening.title"] = same_text(
        "experiment opening title", title, second, third, fourth, fifth, sixth, seventh
    )
    result["window.published"] = statement_texts(
        window,
        """
        [this]() {
          loadSavedControlConfig();
          appendLog( <text> );
        },
        """,
        "experiment publication log",
    )[0]
    return result


def camera_input_controls(root):
    """The controls of a camera's Input page, in their order: what `CameraSourceStartWidget` builds."""
    return statement_texts(
        code_of((root / (UI + "CameraOpticsWidget.cpp")).read_text()),
        """
        start_->setObjectName("cameraSourceStartTime");
        start_->setDisplayFormat("HH:mm:ss.zzz");
        start_->setKeyboardTracking(false);
        form->addRow( <text>, start_);
        horizontal_flip_ = new QCheckBox( <text>, this);
        vertical_flip_ = new QCheckBox( <text>, this);
        horizontal_flip_->setObjectName("cameraFlipHorizontal");
        vertical_flip_->setObjectName("cameraFlipVertical");
        """,
        "camera source start",
    )


def experiment_camera_text(root, dialog, controls):
    """The camera group's words that are not a control's fixed label or help.

    The dialog builds the group and its tabs; the two widgets are the ones
    the main window's Input tabs use, so their words are those tabs' too. A
    group's title and the lens group's help go to `controls`, by the group's
    object name: a title from the reader `control_labels` has for its own
    entries, where that reader sees the group built and named. What stays
    here has no such home: the tabs' names, which follow each source's role;
    a status line's first text and the prefix of another; a title that
    changes with the cameras' records; two notes; and the resolver's words
    for a camera it reads nothing for.
    """

    def code(name, directory=UI):
        return code_of((root / (directory + name)).read_text())

    optics, lens = code("CameraOpticsWidget.cpp"), code("InputLensWidget.cpp")
    resolver = code("AutoInputLens.cpp", "src/libs/stitching/")
    metadata = code("VideoLensMetadata.cpp", "src/libs/stitching/")
    built = qt_source(root / (UI + "StitchingExperimentDialog.cpp"))
    lens_built = qt_source(root / (UI + "InputLensWidget.cpp"))
    result = Once()
    labels = controls["control_labels"]
    labels["stitchExperimentCameraGroup"] = built.label("stitchExperimentCameraGroup")
    # The group gives way to one tab a camera where the cameras have their own records.
    statement(
        dialog,
        """
        matrix_layout->addRow(camera_group);
        if (!s.camera_settings.input_cameras.empty()) {
          camera_group->hide();
          auto* camera_tabs = new QTabWidget();
          camera_tabs->setObjectName("stitchExperimentCameraTabs");
        """,
        "experiment camera tabs",
    )
    left, right, numbered = statement_texts(
        dialog,
        """
        const QString label = metadata.role == "left" ? <text>
            : metadata.role == "right"                ? <text>
                                                      : QString( <text> ).arg(s.camera_editors.size() + 1);
        """,
        "experiment camera tab names",
    )
    # A tab's name is the text Qt draws on it.
    result.update(
        {
            "camera.tab.left": qt_text(left),
            "camera.tab.right": qt_text(right),
            "camera.tab.numbered": qt_arguments(
                qt_text(numbered), "experiment camera tab names"
            ),
        }
    )
    labels["stitchExperimentCameraMetadataGroup"] = built.label(
        "stitchExperimentCameraMetadataGroup"
    )
    # The line in that group, before the first read writes one.
    result["camera.metadata.unchecked"] = statement_texts(
        dialog,
        """
        auto* metadata_layout = new QVBoxLayout(s.camera_metadata_group);
        s.camera_metadata_status = new QLabel( <text> );
        s.camera_metadata_status->setObjectName("stitchExperimentCameraMetadataStatus");
        """,
        "experiment camera metadata",
    )[0]
    # The field-of-view group has one title, in the dialog and on a camera's page.
    labels["stitchExperimentCameraFovGroup"] = same_text(
        "camera field of view title",
        built.label("stitchExperimentCameraFovGroup"),
        qt_text(
            statement_texts(
                optics,
                "auto* fov = new QGroupBox( <text>, this);",
                "camera field of view",
            )[0]
        ),
    )
    unavailable = statement_texts(
        dialog,
        """
        const auto resolved = !source_config.ok()
            ? hm::stitching::
                  AutoInputLensResult{s.camera_settings, <text> + source_config.status().ToString()}
            : hm::stitching::ReadAutoInputLensForGame(s.game_directory.toStdString(), effective, s.camera_settings);
        """,
        "experiment camera resolution",
    )[0]
    result["camera.auto_unavailable"] = unavailable + "{}"
    # The lens group names itself in its constructor, where the sections'
    # reader does not look: its title and help are read from that statement.
    (
        title,
        controls["control_help"]["stitchInputLensControls"],
        shared,
    ) = statement_texts(
        lens,
        """
        InputLensWidget::InputLensWidget(QWidget* parent) : QGroupBox( <text>, parent) {
          setObjectName("stitchInputLensControls");
          setToolTip( <text> );
          auto* layout = new QFormLayout(this);
          mismatch_group_ = new QGroupBox( <text>, this);
          mismatch_group_->setObjectName("inputLensMismatchGroup");
        """,
        "camera lens group",
    )
    labels["stitchInputLensControls"] = qt_text(title)
    labels["inputLensValuesGroup"] = lens_built.label("inputLensValuesGroup")
    # The entries of the lens group's two selectors. Their labels and help
    # are the fields', which the contract had.
    (
        result["camera.lens.projection.rectilinear"],
        result["camera.lens.projection.full_frame_fisheye"],
    ) = statement_texts(
        lens,
        """
        projection_->setObjectName("inputLensProjectionCombo");
        projection_->addItem( <text>, "rectilinear");
        projection_->addItem( <text>, "full-frame-fisheye");
        projection_->setToolTip(
        """,
        "camera lens projections",
    )
    (
        result["camera.lens.optimization.auto"],
        result["camera.lens.optimization.refine"],
        result["camera.lens.optimization.fixed"],
    ) = statement_texts(
        lens,
        """
        optimization_->setObjectName("inputLensOptimizationCombo");
        optimization_->addItem( <text>, "auto");
        optimization_->addItem( <text>, "refine");
        optimization_->addItem( <text>, "fixed");
        optimization_->setToolTip(
        """,
        "camera lens fits",
    )
    result["camera.lens.note"] = statement_texts(
        lens,
        """
        auto* calibration_help = new QLabel( <text>, this);
        calibration_help->setWordWrap(true);
        layout->addRow(calibration_help);
        """,
        "camera lens note",
    )[0]
    source = statement_texts(
        lens,
        """
        metadata_status_->setText( <text> + message);
        metadata_status_->setVisible(!message.isEmpty());
        """,
        "camera lens source",
    )[0]
    result["camera.lens.source"] = source + "{}"
    # What the cameras' details are headed with: one title for cameras that
    # share the controls, another once each has its own.
    details_shared, result["camera.details.independent"] = statement_texts(
        lens,
        """
        mismatch_group_->setTitle(input_cameras_.empty() ? <text> : <text>);
        mismatch_status_->setText(QString::fromStdString(result.camera_details));
        mismatch_group_->setVisible(!result.camera_details.empty());
        """,
        "camera details",
    )
    result["camera.details.shared"] = same_text(
        "camera details", shared, details_shared
    )
    # A camera's Input page: its three controls are the layout's, read by
    # `camera_input_controls`; the paragraph under them is here.
    result["camera.start.note"] = statement_texts(
        optics,
        """
        auto* description = new QLabel( <text>, this);
        description->setWordWrap(true);
        layout->addWidget(description);
        """,
        "camera source start note",
    )[0]
    # What the resolver says of a camera whose automatic settings are off:
    # where a value came from, and that the recording was not checked. It
    # writes both where an answer starts and where one ends at once, and the
    # second place also builds the field-of-view line from the two sources.
    fov_source, lens_source, unchecked = statement_texts(
        resolver,
        """
        AutoInputLensResult result{selection, ""};
        result.fov_message = <text>;
        result.lens_message = <text>;
        result.recording_message = <text>;
        try {
        """,
        "camera resolver answer",
    )
    manual, unchecked_again, horizontal, vertical = statement_texts(
        metadata,
        r"""
        const std::string manual_source = <text>;
        std::string horizontal_source = fallback.automatic_fov() ? baseline_source : manual_source;
        std::string vertical_source = horizontal_source;
        std::string fov_note;
        result.lens_message = fallback.automatic_lens() ? baseline_source : manual_source;
        result.recording_message = <text>;
        auto finish = [&](const std::string& warning = "") {
          result.fov_message = <text> + horizontal_source + <text> + vertical_source;
        """,
        "camera resolver manual source",
    )
    statement(
        metadata,
        """
        if (!fallback.automatic_fov() && !fallback.automatic_lens())
          return finish();
        """,
        "camera resolver manual answer",
    )
    result.update(
        {
            "camera.manual.source": same_text(
                "camera resolver manual source", fov_source, lens_source, manual
            ),
            "camera.manual.unchecked": same_text(
                "camera resolver manual source", unchecked, unchecked_again
            ),
            "camera.manual.fov": horizontal + "{}" + vertical + "{}",
        }
    )
    return result


def experiment_fixed_controls(root, dialog, workflow, editor, controls):
    """The fixed label and the fixed help of the named controls of the dialog, of its Workflow tab and of its windows.

    Read as `control_labels` and `control_help` read their own entries: by
    the sections' reader, which sees each control built and named and takes
    the words Qt draws on or beside it. A label that a later statement sets
    again stops the generator here, which that reader does not see. Two
    controls it does not see whole are read from their statements: the
    filtering toggle, whose text is set after it is built, and the stage
    graph, which names itself in its constructor.
    """
    labels, helps = controls["control_labels"], controls["control_help"]
    again = ("setText", "setTitle")
    for file, code, names in (
        (
            "StitchingExperimentDialog.cpp",
            dialog,
            """
            stitchExperimentMatrix stitchExperimentSharedRotation
            addStitchExperimentsToBatchButton removeStitchExperimentFromBatchButton
            startStitchExperimentBatchButton cancelStitchExperimentsButton
            stitchExperimentPreviewStart stitchExperimentPreviewDuration
            stitchExperimentLoop previewStitchExperimentButton
            stopStitchExperimentPreviewButton applyStitchExperimentButton
            inspectStitchExperimentFramesButton viewStitchExperimentRunnerLogButton
            stitchExperimentShowMatches stitchExperimentMatchPointsOnly
            """,
        ),
        ("MatchEditorDialog.cpp", editor, "matchEditorPair"),
        (
            "StitchingWorkflow.cpp",
            workflow,
            """
            stitchWorkflowProfile configureStitchWorkflowButton
            stitchWorkflowParallel exportStitchWorkflowButton stitchWorkflowMonitor
            stitchWorkflowStage stitchWorkflowAttempt retryStitchWorkflowStageButton
            retryFailedStitchWorkflowButton openStitchWorkflowDagsterButton
            """,
        ),
    ):
        source = qt_source(root / (UI + file))
        for name in names.split():
            member = source.widget(name)["member"]
            if any(set_times(code, member, setter) for setter in again):
                raise ValueError(
                    f"Qt control {name} changed; review the shared control"
                )
            labels[name] = source.label(name)
    pane = qt_source(root / (UI + "StitchingWorkflow.cpp"))
    for name in ("configureStitchWorkflowButton", "retryFailedStitchWorkflowButton"):
        helps[name] = pane.help(name)
    labels["stitchExperimentGeometricFilteringToggle"] = qt_text(
        statement_texts(
            dialog,
            """
            auto* filtering_toggle = new QToolButton();
            filtering_toggle->setObjectName("stitchExperimentGeometricFilteringToggle");
            filtering_toggle->setText( <text> );
            """,
            "experiment filtering toggle",
        )[0]
    )
    statement(
        workflow,
        """
        explicit StageGraph(QWidget* parent) : QWidget(parent) {
          setObjectName("stitchWorkflowGraph");
        """,
        "workflow graph name",
    )
    helps["stitchWorkflowGraph"] = statement_texts(
        workflow,
        """
        s.graph = new StageGraph(scroll);
        s.graph->setToolTip( <text> );
        """,
        "workflow graph help",
    )[0]


# How often the dialog's sources make a call on a name: (source, the widget as
# the code names it or nothing for a bare call, the call, times). A control's
# fixed words are fixed while one statement sets them, and a list has the
# entries its statements give it: a statement more stops the generator.
EXPERIMENT_SET_TIMES = (
    ("StitchingExperimentDialog.cpp", "camera_group", "setTitle", 0),
    ("StitchingExperimentDialog.cpp", "camera_metadata_group", "setTitle", 0),
    ("StitchingExperimentDialog.cpp", "camera_fov_group", "setTitle", 0),
    ("StitchingExperimentDialog.cpp", "still_preview", "setToolTip", 0),
    ("StitchingExperimentDialog.cpp", "still_preview", "setAccessibleName", 0),
    ("StitchingExperimentDialog.cpp", "blend_mode", "setAccessibleName", 1),
    ("StitchingExperimentDialog.cpp", "inspect_frames", "setToolTip", 1),
    ("StitchingExperimentDialog.cpp", "edit", "setToolTip", 1),
    ("StitchingExperimentDialog.cpp", "remove", "setText", 0),
    ("StitchingExperimentDialog.cpp", "discard", "setText", 0),
    ("StitchingExperimentDialog.cpp", "stop", "setText", 0),
    ("StitchingExperimentDialog.cpp", "keep", "setText", 0),
    ("StitchingExperimentDialog.cpp", "use", "setText", 0),
    ("StitchingExperimentDialog.cpp", "filtering_toggle", "setText", 1),
    ("StitchingExperimentDialog.cpp", "start_label", "setText", 0),
    ("StitchingExperimentDialog.cpp", "duration_label", "setText", 0),
    ("StitchingExperimentDialog.cpp", "button", "setToolTip", 1),
    ("StitchingExperimentDialog.cpp", "button", "setAccessibleName", 1),
    ("StitchingExperimentDialog.cpp", "match_image", "setToolTip", 0),
    ("StitchingExperimentDialog.cpp", "camera_images[camera]", "setToolTip", 0),
    ("StitchingExperimentDialog.cpp", "view_tabs", "addTab", 2),
    ("StitchingExperimentDialog.cpp", "control_point_selection", "addItem", 3),
    ("CalibrationFrameView.cpp", "", "setToolTip", 1),
    ("CalibrationFrameView.cpp", "message_", "setPlainText", 5),
    ("StitchingWorkflow.cpp", "graph", "setToolTip", 1),
    ("MatchEditorDialog.cpp", "add", "setText", 1),
    ("MatchEditorDialog.cpp", "maximize", "setText", 2),
    ("MatchEditorDialog.cpp", "remove", "setText", 0),
    ("MatchEditorDialog.cpp", "undo", "setText", 0),
    ("MatchEditorDialog.cpp", "redo", "setText", 0),
    ("MatchEditorDialog.cpp", "reset", "setText", 0),
    ("MatchEditorDialog.cpp", "save", "setText", 0),
    ("MatchEditorDialog.cpp", "discard", "setText", 0),
    ("MatchEditorDialog.cpp", "keep", "setText", 0),
    ("MatchEditorDialog.cpp", "", "button", 5),
    ("StitchingStillPreview.cpp", "", "setToolTip", 1),
    ("StitchingStillPreview.cpp", "", "setAccessibleName", 1),
    ("MatchEditorDialog.cpp", "", "setToolTip", 1),
    ("MatchEditorDialog.cpp", "view", "setToolTip", 0),
    ("InputLensWidget.cpp", "", "setTitle", 0),
    ("InputLensWidget.cpp", "", "setToolTip", 1),
    ("InputLensWidget.cpp", "values_group_", "setTitle", 0),
    ("InputLensWidget.cpp", "projection_", "addItem", 2),
    ("InputLensWidget.cpp", "optimization_", "addItem", 3),
)


def check_set_times(code):
    """Stop unless every counted call stands as often as `EXPERIMENT_SET_TIMES` says.

    `code` gives a source's code by the source's name.
    """
    for source, receiver, setter, times in EXPERIMENT_SET_TIMES:
        if set_times(code(source), receiver, setter) != times:
            raise ValueError(
                "Qt stitching experiment text changed; review the shared control"
            )


def stitching_experiment_words(root):
    """What the Stitching Experiments readers give: the section's texts, and the words that are a control's.

    The second is by section: `control_labels`, `control_help`,
    `accessible_names` and `state_help` each take what belongs to them, by
    the control's object name. Every text is checked here: none is empty,
    none keeps one of Qt's own marks or an escape the reader did not turn
    into its character, and no key or name is given twice, by one reader or
    by two.

    A control's words are fixed only while one statement sets them. The
    sections' own reader refuses a second help for a control it reads; here
    every control word is asked the same of, by the name its statement
    gives the widget (`EXPERIMENT_SET_TIMES`): a title, a label or a name
    set again, or a help set more often than its statement does, stops the
    generator. So does an entry, a tab, a button under a view of the match
    editor or a picture's message more than the statements read here give.
    """

    read = {}

    def code(name):
        if name not in read:
            read[name] = code_of((root / (UI + name)).read_text())
        return read[name]

    def refuse():
        raise ValueError(
            "Qt stitching experiment text changed; review the shared control"
        )

    controls = {
        section: Once()
        for section in (
            "control_labels",
            "control_help",
            "accessible_names",
            "state_help",
        )
    }
    dialog = code("StitchingExperimentDialog.cpp")
    editor = code("MatchEditorDialog.cpp")
    still, workflow = code("StitchingStillPreview.cpp"), code("StitchingWorkflow.cpp")
    result = Once()
    picture = code("CalibrationFrameView.cpp")
    for words in (
        experiment_dialog_text(dialog, controls),
        experiment_frames_text(dialog, picture, controls),
        experiment_workflow_text(workflow),
        match_editor_text(editor, controls),
        experiment_opening_text(code("HStreamWindow.cpp")),
        experiment_camera_text(root, dialog, controls),
    ):
        result.update(words)
    experiment_still_words(still, dialog, controls)
    experiment_fixed_controls(root, dialog, workflow, editor, controls)
    check_set_times(code)
    for words in (result, *controls.values()):
        for text in words.values():
            if (
                not isinstance(text, str)
                or not text.strip()
                or re.search(r"%L?\d|\\", text)
            ):
                refuse()
    return result, controls


def experiment_control_words(root, section, words):
    """`words`, a section of control words, with what the Stitching Experiments readers found for it."""
    more = stitching_experiment_words(root)[1][section]
    if words.keys() & more.keys():
        raise ValueError(
            "Qt stitching experiment controls changed; review the shared control"
        )
    return {**words, **more}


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
            "input_controls": camera_input_controls(root),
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
        "shift_videos_text": shift_videos_text(root),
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
                "src/libs/stitching/AutoInputLens.cpp",
                "src/libs/stitching/VideoLensMetadata.cpp",
                "src/apps/hstream-ui/CalibrationFrameView.cpp",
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
                "src/apps/hstream-ui/MatchEditorDialog.cpp",
                "src/apps/hstream-ui/StitchingStillPreview.cpp",
                "src/apps/hstream-ui/WorkflowSetupDialog.cpp",
                "src/apps/hstream-ui/LogTextEdit.h",
                "src/apps/hstream-ui/ElapsedText.h",
                "src/apps/hstream-ui/Int8PreparationDialog.cpp",
                "src/apps/hstream-ui/ShiftVideosDialog.cpp",
                "src/apps/hstream-ui/ShiftVideosModel.cpp",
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
