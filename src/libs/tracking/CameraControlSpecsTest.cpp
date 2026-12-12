#include "hstream/src/libs/tracking/CameraControlSpecs.h"

#include <cstdlib>
#include <iostream>
#include <set>
#include <tuple>
#include <string>
#include <string_view>
#include <vector>

namespace {
void Check(bool condition, const std::string& message) {
  if (!condition) {
    std::cerr << message << '\n';
    std::abort();
  }
}

std::vector<CameraSliderSpec> AllSpecs() {
  const auto zero = [](const char*) { return 0; };
  std::vector<CameraSliderSpec> all = tracking_control_specs(zero);
  for (const auto& group : {motion_control_specs(zero), role_filter_control_specs(zero), player_control_specs(zero)})
    all.insert(all.end(), group.begin(), group.end());
  return all;
}
} // namespace

int main() {
  const std::vector<CameraSliderSpec> specs = AllSpecs();
  std::set<std::string_view> described;
  for (const CameraSliderSpec& spec : specs) {
    const CameraControlPresentation* presentation = FindCameraControlPresentation(spec.id);
    Check(
        presentation != nullptr,
        std::string("No shared presentation for camera control ") + spec.id +
            "; every surface reads this table to build the same widget");
    described.insert(spec.id);

    const std::string label = spec.label;
    Check(
        label.find(" x10") == std::string::npos,
        std::string("Camera control label still carries a scale suffix: ") + spec.label +
            "; the unit belongs on the displayed value");
    Check(
        std::string_view(presentation->description).size() > 40,
        std::string("Camera control ") + spec.id + " needs a plain-language description for its tool tip");
    Check(
        presentation->unit != nullptr,
        std::string("Camera control ") + spec.id + " has no unit, not even an empty one");

    const bool stored_toggle = spec.minimum == 0 && spec.maximum == 1;
    Check(
        stored_toggle == (presentation->widget == CameraControlWidget::kToggle),
        std::string("Camera control ") + spec.id + " disagrees with its stored 0/1 domain about being a check box");
    Check(
        presentation->display_divisor == 1 || presentation->display_divisor == 10 ||
            presentation->display_divisor == 100,
        std::string("Camera control ") + spec.id + " needs a display divisor the shared formatter understands");
    if (presentation->widget == CameraControlWidget::kSlider)
      Check(
          spec.maximum > spec.minimum && spec.maximum < 1000000,
          std::string("Camera control ") + spec.id + " cannot be dragged across its stored domain");
  }

  for (const CameraControlPresentation& presentation : kCameraControlPresentation)
    Check(
        described.count(presentation.id) == 1,
        std::string("Presentation entry ") + presentation.id + " names no shared camera control");

  // The reading a person gets, units included: a breakaway group share is
  // stored as 50..100 and read as a percentage, a frame scale as 100..400
  // and read as a multiplier. Every control that shows a reading is here. A
  // display divisor or unit moved onto the wrong control renders
  // consistently on all four surfaces -- they all format from this table --
  // so only a pinned reading catches it, and the loop after this one keeps
  // the list complete as controls are added.
  std::set<std::string_view> pinned;
  for (const auto& [id, stored, reading] : std::vector<std::tuple<const char*, int, const char*>>{
           {"Breakaway_Group_Share_x100", 50, "50%"},
           {"Follower_Box_Scale_x100", 146, "1.46x"},
           {"Breakaway_Skater_Speed_x10", 45, "4.5 px/frame"},
           {"Breakaway_Nonstop_Frames", 12, "12 frames"},
           {"Overshoot_Speed_Ratio_x100", 70, "0.70x"},
           {"Breakaway_Edge_Bias_x100", 62, "62%"},
           {"Breakaway_Catch_Up_Gain_x100", 150, "1.50x"},
           {"Breakaway_Speed_Limit_Scale_x10", 25, "2.5x"},
           {"Max_Speed_X_x10", 123, "12.3 px/frame"},
           {"Max_Accel_Y_x10", 40, "4.0 px/frame²"},
           {"Max_Speed_Y_x10", 123, "12.3 px/frame"},
           {"Max_Accel_X_x10", 40, "4.0 px/frame²"},
           {"Stop_Direction_Change_Delay_Frames", 6, "6 frames"},
           {"Stop_Cancel_Hysteresis_Frames", 2, "2 frames"},
           {"Stop_Delay_Cooldown_Frames", 9, "9 frames"},
           {"Time_To_Dest_Speed_Limit_Frames", 12, "12 frames"},
           {"Overshoot_Stop_Delay_Frames", 6, "6 frames"},
           {"Post_Nonstop_Stop_Delay_Frames", 6, "6 frames"},
           {"Zoom_In_Aggressiveness", 25, "25"},
           {"Ignore_Largest_Count", 3, "3"},
           {"Oversized_Player_Percent", 100, "100%"}}) {
    Check(
        FormatCameraControlValue(CameraControlPresentationFor(id), stored) == reading,
        std::string("Camera control ") + id + " reads " +
            FormatCameraControlValue(CameraControlPresentationFor(id), stored) + " rather than " + reading);
    pinned.insert(id);
  }
  for (const CameraSliderSpec& spec : specs) {
    if (CameraControlPresentationFor(spec.id).widget == CameraControlWidget::kToggle)
      continue;
    Check(
        pinned.count(spec.id) == 1,
        std::string("Camera control ") + spec.id +
            " shows a reading with no pinned example; add one so a wrong divisor or unit cannot pass");
  }

  // A slider's endpoints drop the unit the reading above them carries.
  Check(
      FormatCameraControlValue(CameraControlPresentationFor("Max_Accel_Y_x10"), 40, false) == "4.0",
      "A slider endpoint must read as a bare number");
  Check(
      FormatCameraControlValue(CameraControlPresentationFor("Breakaway_Group_Share_x100"), 100, false) == "100",
      "A percentage endpoint must read as a bare number");

  bool threw = false;
  try {
    CameraControlPresentationFor("Stitch_Rotate_Degrees");
  } catch (const std::logic_error&) {
    threw = true;
  }
  Check(threw, "A control outside this table must not resolve to another control's presentation");
  Check(
      FindCameraControlPresentation("Stitch_Rotate_Degrees") == nullptr,
      "Controls with their own presentation must stay absent from the shared table");
  return 0;
}
