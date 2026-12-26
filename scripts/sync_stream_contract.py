"""Generate browser startup controls from reviewed native configuration families.

Run with --check in compatibility CI. Review a regenerated diff before deploying
the web service and matching HStream distribution together.
"""

import argparse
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


def cpp_string(text):
    """One C++ string, including the adjacent literals a long one is split into."""
    return "".join(
        part.replace('\\"', '"').replace("\\\\", "\\")
        for part in STRING_LITERAL.findall(text)
    )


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
    program = re.findall(
        r'control_tabs->addTab\([^\n]*, "([^"\n]+)"\);', source[:rotation]
    )
    stitched = re.findall(
        r'control_tabs->addTab\([^\n]*, "([^"\n]+)"\);', source[rotation:]
    )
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
    label = re.search(r'reading_rate_label = new QLabel\("([^"\n]+):"\);', qt)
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

    for key, label, identifier in (
        ("flip_horizontal", "Flip horizontally", "scoreboardFlipHorizontal"),
        ("flip_vertical", "Flip vertically", "scoreboardFlipVertical"),
    ):
        add("rink.scoreboard." + key, "Program scoreboard", label=label)
        fields[-1].update(
            qt_control_id=identifier, qt_stage="program", qt_tab="Runtime"
        )

    for key, choices in {
        "control_point_matcher": [
            "akaze-hamming",
            "superpoint-lightglue",
            "dedode-lightglue",
            "loftr",
        ],
        "control_point_selection": ["quality-coverage", "legacy"],
        "control_point_resolution": ["auto", "native", "1k", "2k"],
        "mapping_backend": ["nona", "opencv-magsac", "opencv-affine-ransac"],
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
    return {
        "telemetry_reuse_modes": replay_modes,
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
        "stitching_control_policies": stitching_control_policies(root),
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
        "qt_sources": {
            name: hashlib.sha256((root / name).read_bytes()).hexdigest()
            for name in (
                "src/apps/hstream-ui/HStreamWindow.cpp",
                "src/apps/hstream-ui/ScoreboardTeamsDialog.cpp",
                "src/apps/hstream-ui/ProjectionCropDialog.cpp",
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
