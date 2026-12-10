#pragma once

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
       "Frame size vs play x100",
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
       "Stop direction-change delay frames",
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
       "Stop cancel hysteresis frames",
       0,
       10,
       default_value("Stop_Cancel_Hysteresis_Frames"),
       "cancel-stop-hysteresis-frames",
       1},
      {"Stop_Delay_Cooldown_Frames",
       "Stop-delay cooldown frames",
       0,
       30,
       default_value("Stop_Delay_Cooldown_Frames"),
       "stop-delay-cooldown-frames",
       1},
      {"Time_To_Dest_Speed_Limit_Frames",
       "Time-to-destination speed limit frames",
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
       "Overshoot stop-delay frames",
       0,
       60,
       default_value("Overshoot_Stop_Delay_Frames"),
       "overshoot-stop-delay-count",
       1},
      {"Post_Nonstop_Stop_Delay_Frames",
       "Post-nonstop stop-delay frames",
       0,
       60,
       default_value("Post_Nonstop_Stop_Delay_Frames"),
       "post-nonstop-stop-delay-count",
       1},
      {"Overshoot_Speed_Ratio_x100",
       "Overshoot speed ratio x100",
       0,
       200,
       default_value("Overshoot_Speed_Ratio_x100"),
       "overshoot-scale-speed-ratio",
       100},
      {"Breakaway_Skater_Speed_x10",
       "Breakaway skater speed x10",
       1,
       1000,
       default_value("Breakaway_Skater_Speed_x10"),
       "min-considered-group-velocity",
       10},
      {"Breakaway_Group_Share_x100",
       "Breakaway group share x100",
       50,
       100,
       default_value("Breakaway_Group_Share_x100"),
       "group-ratio-threshold",
       100},
      {"Breakaway_Catch_Up_Gain_x100",
       "Breakaway catch-up gain x100",
       0,
       300,
       default_value("Breakaway_Catch_Up_Gain_x100"),
       "group-velocity-speed-ratio",
       100},
      {"Breakaway_Speed_Limit_Scale_x10",
       "Breakaway speed-limit scale x10",
       0,
       100,
       default_value("Breakaway_Speed_Limit_Scale_x10"),
       "scale-speed-constraints",
       10},
      {"Breakaway_Nonstop_Frames",
       "Breakaway nonstop frames",
       0,
       120,
       default_value("Breakaway_Nonstop_Frames"),
       "nonstop-delay-count",
       1},
      {"Max_Speed_X_x10",
       "Max speed X override x10 (0 = configured)",
       0,
       2000,
       default_value("Max_Speed_X_x10"),
       "max-speed-x",
       10},
      {"Max_Speed_Y_x10",
       "Max speed Y override x10 (0 = configured)",
       0,
       2000,
       default_value("Max_Speed_Y_x10"),
       "max-speed-y",
       10},
      {"Max_Accel_X_x10",
       "Max accel X override x10 (0 = configured)",
       0,
       1000,
       default_value("Max_Accel_X_x10"),
       "max-accel-x",
       10},
      {"Max_Accel_Y_x10",
       "Max accel Y override x10 (0 = configured)",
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
       "Ignore largest players",
       0,
       2147483647,
       default_value("Ignore_Largest_Count"),
       "ignore-largest-bbox-count",
       1},
      {"Ignore_Oversized_Players",
       "Ignore oversized players (0 / 1)",
       0,
       1,
       default_value("Ignore_Oversized_Players"),
       "ignore-oversized-bboxes",
       1},
      {"Oversized_Player_Percent",
       "Larger than average (%)",
       0,
       1000,
       default_value("Oversized_Player_Percent"),
       "oversized-bbox-percent",
       1},
  };
}
