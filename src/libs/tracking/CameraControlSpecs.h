#pragma once

#include <cstdio>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

// Shared presentation ranges and runtime-unit conversion for Program and
// Experiment controls. Each surface owns its own widget/parameter state.
struct CameraSliderSpec {
  const char* id;
  const char* label;
  int minimum;
  int maximum;
  int default_value;
  const char* runtime_key{nullptr};
  int divisor{1};
};

template <typename Defaults>
std::vector<CameraSliderSpec> tracking_control_specs(Defaults default_value) {
  return {
      // How much larger the Program frame is than the box the camera is
      // chasing. Larger is a wider shot. Bounded below at 1.00, where the
      // frame would be the play box itself.
      {"Follower_Box_Scale_x100",
       "Frame size vs play",
       100,
       400,
       default_value("Follower_Box_Scale_x100"),
       "scale-dest-width",
       100},
      {"Zoom_In_Aggressiveness",
       "Zoom-in aggressiveness",
       0,
       100,
       default_value("Zoom_In_Aggressiveness"),
       "zoom-in-aggressiveness",
       1},
      {"Stop_Direction_Change_Delay_Frames",
       "Stop direction-change delay",
       0,
       60,
       default_value("Stop_Direction_Change_Delay_Frames"),
       "stop-translation-on-dir-change-delay",
       1},
      {"Cancel_Stop_On_Opposite_Direction",
       "Cancel stop on opposite direction",
       0,
       1,
       default_value("Cancel_Stop_On_Opposite_Direction"),
       "cancel-stop-on-opposite-dir",
       1},
      {"Stop_Cancel_Hysteresis_Frames",
       "Stop cancel hysteresis",
       0,
       10,
       default_value("Stop_Cancel_Hysteresis_Frames"),
       "cancel-stop-hysteresis-frames",
       1},
      {"Stop_Delay_Cooldown_Frames",
       "Stop-delay cooldown",
       0,
       30,
       default_value("Stop_Delay_Cooldown_Frames"),
       "stop-delay-cooldown-frames",
       1},
      {"Time_To_Dest_Speed_Limit_Frames",
       "Time-to-destination speed limit",
       0,
       120,
       default_value("Time_To_Dest_Speed_Limit_Frames"),
       "time-to-dest-speed-limit-frames",
       1},
      {"Apply_To_Fast_Box", "Apply to fast box", 0, 1, default_value("Apply_To_Fast_Box")},
      {"Apply_To_Follower_Box", "Apply to follower box", 0, 1, default_value("Apply_To_Follower_Box")},
  };
}

template <typename Defaults>
std::vector<CameraSliderSpec> motion_control_specs(Defaults default_value) {
  return {
      {"Overshoot_Stop_Delay_Frames",
       "Overshoot stop-delay",
       0,
       60,
       default_value("Overshoot_Stop_Delay_Frames"),
       "overshoot-stop-delay-count",
       1},
      {"Post_Nonstop_Stop_Delay_Frames",
       "Post-nonstop stop-delay",
       0,
       60,
       default_value("Post_Nonstop_Stop_Delay_Frames"),
       "post-nonstop-stop-delay-count",
       1},
      {"Overshoot_Speed_Ratio_x100",
       "Overshoot speed ratio",
       0,
       200,
       default_value("Overshoot_Speed_Ratio_x100"),
       "overshoot-scale-speed-ratio",
       100},
      {"Breakaway_Skater_Speed_x10",
       "Breakaway skater speed",
       1,
       1000,
       default_value("Breakaway_Skater_Speed_x10"),
       "min-considered-group-velocity",
       10},
      {"Breakaway_Group_Share_x100",
       "Breakaway group share",
       50,
       100,
       default_value("Breakaway_Group_Share_x100"),
       "group-ratio-threshold",
       100},
      {"Breakaway_Edge_Bias_x100",
       "Breakaway edge bias",
       0,
       100,
       default_value("Breakaway_Edge_Bias_x100"),
       "breakaway-edge-bias",
       100},
      {"Breakaway_Catch_Up_Gain_x100",
       "Breakaway catch-up gain",
       0,
       300,
       default_value("Breakaway_Catch_Up_Gain_x100"),
       "group-velocity-speed-ratio",
       100},
      {"Breakaway_Speed_Limit_Scale_x10",
       "Breakaway speed-limit scale",
       0,
       100,
       default_value("Breakaway_Speed_Limit_Scale_x10"),
       "scale-speed-constraints",
       10},
      {"Breakaway_Nonstop_Frames",
       "Breakaway nonstop window",
       0,
       120,
       default_value("Breakaway_Nonstop_Frames"),
       "nonstop-delay-count",
       1},
      {"Max_Speed_X_x10",
       "Max speed X override (0 = automatic)",
       0,
       2000,
       default_value("Max_Speed_X_x10"),
       "max-speed-x",
       10},
      {"Max_Speed_Y_x10",
       "Max speed Y override (0 = automatic)",
       0,
       2000,
       default_value("Max_Speed_Y_x10"),
       "max-speed-y",
       10},
      {"Max_Accel_X_x10",
       "Max accel X override (0 = automatic)",
       0,
       1000,
       default_value("Max_Accel_X_x10"),
       "max-accel-x",
       10},
      {"Max_Accel_Y_x10",
       "Max accel Y override (0 = automatic)",
       0,
       1000,
       default_value("Max_Accel_Y_x10"),
       "max-accel-y",
       10},
  };
}

template <typename Defaults>
std::vector<CameraSliderSpec> role_filter_control_specs(Defaults default_value) {
  return {
      {"Ignore_Referees",
       "Ignore referees for play tracking",
       0,
       1,
       default_value("Ignore_Referees"),
       "ignore-referees",
       1},
      {"Ignore_Goalies",
       "Ignore goalies for play tracking",
       0,
       1,
       default_value("Ignore_Goalies"),
       "ignore-goalies",
       1},
  };
}

template <typename Defaults>
std::vector<CameraSliderSpec> player_control_specs(Defaults default_value) {
  return {
      {"Ignore_Largest_Count",
       "Ignore largest players (0 = off)",
       0,
       2147483647,
       default_value("Ignore_Largest_Count"),
       "ignore-largest-bbox-count",
       1},
      {"Ignore_Oversized_Players",
       "Ignore oversized players",
       0,
       1,
       default_value("Ignore_Oversized_Players"),
       "ignore-oversized-bboxes",
       1},
      {"Oversized_Player_Percent",
       "Larger than other players' average",
       0,
       1000,
       default_value("Oversized_Player_Percent"),
       "oversized-bbox-percent",
       1},
  };
}

// --- Presentation --------------------------------------------------------
//
// Every surface that edits these values builds the same kind of widget over
// the same numeric domain for a given id: the Qt main window, the Qt Camera
// Experiments dialog, and the browser's Program controls and Camera
// Experiments pages. The spec above owns the stored domain and the runtime
// conversion; this table owns how that domain is shown and what the control
// does, so a person reads one thing wherever a value is edited.
enum class CameraControlWidget {
  kSlider,  // Integer slider across the spec's [minimum, maximum].
  kToggle,  // Check box; the stored value is 0 or 1.
  kCount,   // Whole number with no useful upper bound, typed rather than dragged.
  // Percentage with a fractional part. Its widget spans the finite double
  // range rather than the spec's maximum, which no surface applies.
  kPercent,
};

struct CameraControlPresentation {
  const char* id;
  CameraControlWidget widget;
  // Shown value = stored value / display_divisor. This is a reading choice,
  // not CameraSliderSpec::divisor, which is the runtime conversion. A
  // breakaway group share is stored as 50..100, reaches the runtime as
  // 0.50..1.00, and is read by a person as 50%..100%.
  int display_divisor;
  const char* unit;        // Appended to the shown value; "" for a bare number.
  const char* description; // One plain sentence, shown on hover.
};

inline constexpr CameraControlPresentation kCameraControlPresentation[] = {
    {"Follower_Box_Scale_x100",
     CameraControlWidget::kSlider,
     100,
     "x",
     "How much bigger the picture is than the bunch of players the camera is following. 1.00x sits right around "
     "them; larger numbers leave more ice in view."},
    {"Zoom_In_Aggressiveness",
     CameraControlWidget::kSlider,
     1,
     "",
     "How eager the camera is to zoom in when the players bunch together. Higher zooms in sooner and more often, and "
     "25 is the long-standing setting. It never changes how readily the camera zooms back out."},
    {"Stop_Direction_Change_Delay_Frames",
     CameraControlWidget::kSlider,
     1,
     " frames",
     "When the play turns around, the camera slows to a stop over this many frames instead of snapping the other "
     "way. At zero there is no timed brake: the camera sheds speed quickly instead, and only stops outright once it "
     "is already crawling. These are standard-rate frames; the runner converts them for this recording."},
    {"Cancel_Stop_On_Opposite_Direction",
     CameraControlWidget::kToggle,
     1,
     "",
     "If the play turns back again while the camera is slowing down, let it call off the stop and keep going."},
    {"Stop_Cancel_Hysteresis_Frames",
     CameraControlWidget::kSlider,
     1,
     " frames",
     "How many frames in a row the play must keep going the other way before a stop already under way is called "
     "off. Higher ignores quick wobbles. These are standard-rate frames; the runner converts them for this recording."},
    {"Stop_Delay_Cooldown_Frames",
     CameraControlWidget::kSlider,
     1,
     " frames",
     "After a stop is called off, how many frames to wait before the camera may start stopping again. These are standard-rate frames; the runner converts them for this recording."},
    {"Time_To_Dest_Speed_Limit_Frames",
     CameraControlWidget::kSlider,
     1,
     " frames",
     "The camera aims to arrive where it is going in about this many frames, so short moves are gentle and long "
     "moves are quick. For most moves this, and not the top speed, sets the pace. Zero turns it off. These are standard-rate frames; the runner converts them for this recording."},
    {"Apply_To_Fast_Box",
     CameraControlWidget::kToggle,
     1,
     "",
     "Use these settings on the quick inner box that chases the players directly."},
    {"Apply_To_Follower_Box",
     CameraControlWidget::kToggle,
     1,
     "",
     "Use these settings on the smooth outer box that becomes the picture people watch."},
    {"Overshoot_Stop_Delay_Frames",
     CameraControlWidget::kSlider,
     1,
     " frames",
     "When the camera runs past a breakaway it is chasing, brake over this many frames. At zero there is no timed "
     "brake and the overshoot speed ratio trims its speed on every frame instead. These are standard-rate frames; the runner converts them for this recording."},
    {"Post_Nonstop_Stop_Delay_Frames",
     CameraControlWidget::kSlider,
     1,
     " frames",
     "After a stretch where the camera was told not to stop, brake over this many frames. Only the quick inner box "
     "is ever given those stretches, and Program sends this setting to the outer box, so it does nothing unless a "
     "trial applies it to the fast box. These are standard-rate frames; the runner converts them for this "
     "recording."},
    {"Overshoot_Speed_Ratio_x100",
     CameraControlWidget::kSlider,
     100,
     "x",
     "How much of its speed the camera keeps each frame after running past a breakaway, used only when Overshoot "
     "stop-delay is zero. 0.70x keeps seven tenths. It is taken for a frame at the standard rate."},
    {"Breakaway_Skater_Speed_x10",
     CameraControlWidget::kSlider,
     10,
     " px/frame",
     "How fast a skater has to travel along the length of the rink to count towards a breakaway, in picture dots "
     "per frame on a standard rink. Only sideways travel counts. The runner converts it for this recording."},
    {"Breakaway_Group_Share_x100",
     CameraControlWidget::kSlider,
     1,
     "%",
     "How many of the skaters on screen must be heading the same way before the camera calls it a breakaway. At "
     "100% it never calls one."},
    {"Breakaway_Edge_Bias_x100",
     CameraControlWidget::kSlider,
     1,
     "%",
     "During a breakaway, where the camera aims between the middle of the group at 0% and the skater out in front "
     "at 100%. It cannot help when the players are spread wider than the picture can show."},
    {"Breakaway_Catch_Up_Gain_x100",
     CameraControlWidget::kSlider,
     100,
     "x",
     "How hard the camera accelerates to catch a breakaway, as a share of the group's own speed added on each "
     "frame it is behind. It is taken for a frame at the standard rate."},
    {"Breakaway_Speed_Limit_Scale_x10",
     CameraControlWidget::kSlider,
     10,
     "x",
     "How far the camera's speed and acceleration limits are relaxed for the extra push a breakaway adds. In "
     "practice only the acceleration half of that survives."},
    {"Breakaway_Nonstop_Frames",
     CameraControlWidget::kSlider,
     1,
     " frames",
     "Once a breakaway is spotted, how many frames the quick inner box refuses to slow down for a change of "
     "direction. Only that box is ever given one of these stretches. These are standard-rate frames; the runner converts them for this recording."},
    {"Max_Speed_X_x10",
     CameraControlWidget::kSlider,
     10,
     " px/frame",
     "A hand-set ceiling on how fast the camera may pan sideways, in picture dots per frame. Zero keeps the "
     "ceiling worked out from the rink. Short moves are governed by the time-to-destination setting instead. This is a standard-rink speed; the runner converts it for this recording."},
    {"Max_Speed_Y_x10",
     CameraControlWidget::kSlider,
     10,
     " px/frame",
     "A hand-set ceiling on how fast the camera may move up and down, in picture dots per frame. Zero keeps the "
     "ceiling worked out from the rink. This is a standard-rink speed; the runner converts it for this recording."},
    {"Max_Accel_X_x10",
     CameraControlWidget::kSlider,
     10,
     " px/frame²",
     "A hand-set ceiling on how quickly the camera may pick up sideways speed. Zero keeps the ceiling worked out "
     "from the rink. This is measured on a standard rink; the runner converts it for this recording."},
    {"Max_Accel_Y_x10",
     CameraControlWidget::kSlider,
     10,
     " px/frame²",
     "A hand-set ceiling on how quickly the camera may pick up up-and-down speed. Zero keeps the ceiling worked "
     "out from the rink. This is measured on a standard rink; the runner converts it for this recording."},
    {"Ignore_Referees",
     CameraControlWidget::kToggle,
     1,
     "",
     "Leave referees out when deciding where to point the camera. They are still tracked, and still drawn wherever "
     "player boxes are being drawn."},
    {"Ignore_Goalies",
     CameraControlWidget::kToggle,
     1,
     "",
     "Leave goalies out when deciding where to point the camera. They are still tracked, and still drawn wherever "
     "player boxes are being drawn."},
    // No unit: the label already names players, so a suffix would repeat it.
    {"Ignore_Largest_Count",
     CameraControlWidget::kCount,
     1,
     "",
     "Drop this many of the biggest player boxes before aiming the camera, which usually means whoever is standing "
     "closest to the lens. Zero keeps everyone, and at least three players always remain."},
    {"Ignore_Oversized_Players",
     CameraControlWidget::kToggle,
     1,
     "",
     "Also drop players whose box is much bigger than the rest, such as someone at the bench right in front of the "
     "camera."},
    {"Oversized_Player_Percent",
     CameraControlWidget::kPercent,
     1,
     "%",
     "How much bigger than the other players' average a box has to be before Ignore oversized players drops it. "
     "Boxes are compared by area, so 100% means more than twice that average area."},
};

// Null for an id outside this table, so a surface may share its slider row
// with controls that have their own presentation, such as tone and rotation.
inline const CameraControlPresentation* FindCameraControlPresentation(std::string_view id) {
  for (const CameraControlPresentation& entry : kCameraControlPresentation)
    if (id == entry.id)
      return &entry;
  return nullptr;
}

inline const CameraControlPresentation& CameraControlPresentationFor(std::string_view id) {
  if (const CameraControlPresentation* found = FindCameraControlPresentation(id))
    return *found;
  throw std::logic_error("No camera-control presentation for " + std::string(id));
}

inline int CameraControlDisplayDecimals(const CameraControlPresentation& presentation) {
  return presentation.display_divisor >= 100 ? 2 : presentation.display_divisor >= 10 ? 1 : 0;
}

// The reading of one stored value, units included: "1.46x", "50%", "12 frames".
// A slider's two endpoints pass with_unit = false and read as bare numbers,
// the way a slider's tick marks do: the reading above them already names the
// unit, and repeating a unit at both ends leaves a narrow
// panel no room for the slider itself.
inline std::string FormatCameraControlValue(
    const CameraControlPresentation& presentation,
    double stored,
    bool with_unit = true) {
  char text[64];
  std::snprintf(
      text,
      sizeof(text),
      "%.*f%s",
      CameraControlDisplayDecimals(presentation),
      stored / presentation.display_divisor,
      with_unit ? presentation.unit : "");
  return text;
}
