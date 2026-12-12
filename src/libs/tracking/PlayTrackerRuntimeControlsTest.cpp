#include "hstream/src/libs/tracking/PlayTrackerRuntimeControls.h"

#include <cmath>
#include <cstdlib>
#include <iostream>
#include <string>
#include <utility>

#include "hstream/src/gst-plugins/gst-playtracker/PlayTrackerRuntimeConfig.h"

namespace {
void Check(bool condition, const char* message) {
  if (!condition) {
    std::cerr << message << '\n';
    std::abort();
  }
}

// The five breakaway detection sliders, from the baseline through the published
// document to the fields the native tracker reads.
void CheckBreakawayDetection(
    const YAML::Node& baseline,
    const YAML::Node& source,
    const hm::tracking::CameraControlValues& defaults) {
  const auto canonical = baseline["rink"]["camera"]["breakaway_detection"];
  Check(
      defaults.at("Breakaway_Skater_Speed_x10") ==
              std::llround(canonical["min_considered_group_velocity"].as<double>() * 10) &&
          defaults.at("Breakaway_Group_Share_x100") ==
              std::llround(canonical["group_ratio_threshold"].as<double>() * 100) &&
          defaults.at("Breakaway_Catch_Up_Gain_x100") ==
              std::llround(canonical["group_velocity_speed_ratio"].as<double>() * 100) &&
          defaults.at("Breakaway_Speed_Limit_Scale_x10") ==
              std::llround(canonical["scale_speed_constraints"].as<double>() * 10) &&
          defaults.at("Breakaway_Nonstop_Frames") == canonical["nonstop_delay_count"].as<int>(),
      "Breakaway detection defaults were not read from the canonical baseline keys");

  auto values = defaults;
  values["Breakaway_Skater_Speed_x10"] = defaults.at("Breakaway_Skater_Speed_x10") + 15;
  values["Breakaway_Group_Share_x100"] = 62;
  // Zero is a real gain, unlike the overshoot ratio's floor of 0.01.
  values["Breakaway_Catch_Up_Gain_x100"] = 0;
  values["Breakaway_Nonstop_Frames"] = defaults.at("Breakaway_Nonstop_Frames") + 5;
  const auto published = hm::tracking::BuildPlaytrackerRuntimeControls(
      source,
      values,
      defaults,
      {"Breakaway_Skater_Speed_x10",
       "Breakaway_Group_Share_x100",
       "Breakaway_Catch_Up_Gain_x100",
       "Breakaway_Speed_Limit_Scale_x10",
       "Breakaway_Nonstop_Frames"},
      false);
  Check(published.ok(), "Valid breakaway detection controls were rejected");
  const auto tracker = (*published)["play-tracker"];
  const auto delta = tracker["hstream-runtime-tuning"];
  const double skater_speed = values.at("Breakaway_Skater_Speed_x10") / 10;
  const double speed_limit_scale = defaults.at("Breakaway_Speed_Limit_Scale_x10") / 10;
  const int nonstop_frames = static_cast<int>(values.at("Breakaway_Nonstop_Frames"));
  Check(
      delta.size() == 5 && delta["min-considered-group-velocity"].as<double>() == skater_speed &&
          delta["group-ratio-threshold"].as<double>() == 0.62 &&
          delta["group-velocity-speed-ratio"].as<double>() == 0 &&
          delta["scale-speed-constraints"].as<double>() == speed_limit_scale &&
          delta["nonstop-delay-count"].as<int>() == nonstop_frames,
      "Breakaway detection sliders changed units on the way to the tracker");
  // Detector settings belong to the tracker, not to either camera box. Only
  // the changed ones join the two overshoot keys at its root.
  Check(
      tracker["min-considered-group-velocity"].as<double>() == skater_speed &&
          tracker["group-ratio-threshold"].as<double>() == 0.62 &&
          tracker["group-velocity-speed-ratio"].as<double>() == 0 &&
          tracker["nonstop-delay-count"].as<int>() == nonstop_frames && !tracker["scale-speed-constraints"].IsDefined(),
      "Changed breakaway detection settings were not recorded at the tracker root");
  for (const auto& box : tracker["live-boxes"])
    Check(
        !box["group-ratio-threshold"].IsDefined() && !box["nonstop-delay-count"].IsDefined(),
        "A detector setting was written to a camera box");

  // The native parser ignores keys it does not know, so a renamed key would
  // otherwise vanish without an error.
  const auto parsed = DsPlayTrackerLoadRuntimeTuningContents(YAML::Dump(*published));
  Check(parsed.ok(), "The native tracker rejected the published breakaway detection document");
  Check(
      parsed->min_considered_group_velocity == static_cast<float>(skater_speed) &&
          parsed->group_ratio_threshold == 0.62f && parsed->group_velocity_speed_ratio == 0.0f &&
          parsed->scale_speed_constraints == static_cast<float>(speed_limit_scale) &&
          parsed->nonstop_delay_count == nonstop_frames,
      "The native tracker did not read every published breakaway detection setting");

  // The speed-limit scale kept its default above, so it was published and not
  // recorded. Changed, it is recorded at the tracker root in its own units,
  // and a document that changes one setting publishes that one.
  auto rescaled = values;
  rescaled["Breakaway_Speed_Limit_Scale_x10"] = defaults.at("Breakaway_Speed_Limit_Scale_x10") + 12;
  const double changed_scale = rescaled.at("Breakaway_Speed_Limit_Scale_x10") / 10;
  const auto republished = hm::tracking::BuildPlaytrackerRuntimeControls(
      source, rescaled, defaults, {"Breakaway_Speed_Limit_Scale_x10"}, false);
  Check(republished.ok(), "A changed speed-limit scale was rejected");
  const auto rescaled_tracker = (*republished)["play-tracker"];
  Check(
      rescaled_tracker["hstream-runtime-tuning"].size() == 1 &&
          rescaled_tracker["hstream-runtime-tuning"]["scale-speed-constraints"].as<double>() == changed_scale &&
          rescaled_tracker["scale-speed-constraints"].as<double>() == changed_scale,
      "A changed speed-limit scale was not published and recorded in its own units");
  const auto reparsed = DsPlayTrackerLoadRuntimeTuningContents(YAML::Dump(*republished));
  Check(
      reparsed.ok() && reparsed->scale_speed_constraints == static_cast<float>(changed_scale) &&
          !reparsed->min_considered_group_velocity && !reparsed->group_ratio_threshold &&
          !reparsed->group_velocity_speed_ratio && !reparsed->nonstop_delay_count,
      "The native tracker did not read the one published setting alone");

  for (const auto& [id, value] :
       {std::pair{"Breakaway_Skater_Speed_x10", 0.0},
        std::pair{"Breakaway_Skater_Speed_x10", 1001.0},
        std::pair{"Breakaway_Group_Share_x100", 49.0},
        std::pair{"Breakaway_Group_Share_x100", 101.0},
        std::pair{"Breakaway_Catch_Up_Gain_x100", -1.0},
        std::pair{"Breakaway_Catch_Up_Gain_x100", 301.0},
        std::pair{"Breakaway_Speed_Limit_Scale_x10", -1.0},
        std::pair{"Breakaway_Speed_Limit_Scale_x10", 101.0},
        std::pair{"Breakaway_Nonstop_Frames", -1.0},
        std::pair{"Breakaway_Nonstop_Frames", 121.0},
        std::pair{"Breakaway_Nonstop_Frames", 2.5}}) {
    auto rejected = defaults;
    rejected[id] = value;
    Check(
        !hm::tracking::BuildPlaytrackerRuntimeControls(source, rejected, defaults, {id}, false).ok(),
        "A breakaway detection value outside its slider range was published");
  }

  auto configured = YAML::Clone(baseline);
  auto configured_detection = configured["rink"]["camera"]["breakaway_detection"];
  configured_detection["min_considered_group_velocity"] = 4.5;
  configured_detection["group_ratio_threshold"] = 0.75;
  configured_detection["group_velocity_speed_ratio"] = 1.25;
  configured_detection["scale_speed_constraints"] = 0;
  configured_detection["nonstop_delay_count"] = 9;
  configured_detection["edge_bias"] = 0.85;
  const auto read = hm::tracking::ReadPlaytrackerControlValues(configured);
  Check(
      read.ok() && read->at("Breakaway_Skater_Speed_x10") == 45 && read->at("Breakaway_Group_Share_x100") == 75 &&
          read->at("Breakaway_Catch_Up_Gain_x100") == 125 && read->at("Breakaway_Speed_Limit_Scale_x10") == 0 &&
          read->at("Breakaway_Nonstop_Frames") == 9 && read->at("Breakaway_Edge_Bias_x100") == 85,
      "Configured breakaway detection was not read back in slider units");
  configured_detection.remove("edge_bias");
  Check(
      !hm::tracking::ReadPlaytrackerControlValues(configured).ok(),
      "A missing breakaway edge bias was silently supplied");
  configured_detection["edge_bias"] = 0.85;
  // The tracker refuses a share below one half, so it cannot be a control value.
  configured_detection["group_ratio_threshold"] = 0.4;
  Check(
      !hm::tracking::ReadPlaytrackerControlValues(configured).ok(),
      "A group share the tracker rejects was accepted as a control value");
  configured_detection.remove("group_ratio_threshold");
  Check(
      !hm::tracking::ReadPlaytrackerControlValues(configured).ok(),
      "A missing breakaway detection default was silently supplied");
}

// Camera Experiments has no parameter defaults of its own. Every control
// opens at the canonical value Program reads, so the baseline states each one
// once, under its own rink.camera / rink.tracking key, and nothing restates it
// for the dialog.
void CheckCameraExperimentDefaults(const YAML::Node& baseline, const hm::tracking::CameraControlValues& canonical) {
  const auto resolved = hm::tracking::ReadCameraExperimentControlDefaults(baseline);
  Check(resolved.ok(), "Baseline camera experiment control defaults were rejected");
  Check(
      !baseline["camera_experiments"]["controls"].IsDefined(),
      "camera_experiments.controls is back; the dialog resolves from the canonical keys instead");
  for (const auto& [id, value] : *resolved)
    Check(value == canonical.at(id), ("A camera experiment default did not follow its canonical value: " + id).c_str());

  // Resolution is live, not a copy made once: a canonical change moves the
  // dialog's starting value with it, through the scale its slider shows.
  auto configured = YAML::Clone(baseline);
  configured["rink"]["camera"]["zoom_in_aggressiveness"] = 61;
  configured["rink"]["camera"]["breakaway_detection"]["min_considered_group_velocity"] = 4.5;
  configured["rink"]["tracking"]["cam_oversized_percent"] = 140;
  configured["rink"]["camera"]["stop_on_dir_change_delay"] = 11;
  configured["rink"]["camera"]["follower_box_scale_width"] = 1.8;
  const auto followed = hm::tracking::ReadCameraExperimentControlDefaults(configured);
  Check(
      followed.ok() && followed->at("Zoom_In_Aggressiveness") == 61 &&
          followed->at("Breakaway_Skater_Speed_x10") == 45 && followed->at("Oversized_Player_Percent") == 140 &&
          followed->at("Stop_Direction_Change_Delay_Frames") == 11 && followed->at("Follower_Box_Scale_x100") == 180,
      "Camera experiment defaults did not follow the canonical values they resolve from");

  // Every Program control that changes play tracking must be available in
  // experiments. Target selectors live above the override tabs.
  const auto specs = hm::tracking::PlaytrackerControlSpecs(canonical);
  Check(specs.ok(), "Program control catalog unavailable");
  for (const auto& spec : *specs)
    if (spec.runtime_key)
      Check(resolved->count(spec.id) == 1, "Program play-tracking control missing from experiments");
  for (const bool excluded : {false, true}) {
    configured["rink"]["tracking"]["cam_ignore_referees"] = excluded;
    configured["rink"]["tracking"]["cam_ignore_goalies"] = excluded;
    const auto roles = hm::tracking::ReadCameraExperimentControlDefaults(configured);
    Check(
        roles.ok() && roles->at("Ignore_Referees") == excluded && roles->at("Ignore_Goalies") == excluded,
        "Experiment role filters did not inherit Program defaults");
  }

  // A canonical value its slider cannot show stops the dialog rather than
  // being clamped into range. ReadPlaytrackerControlValues rejects these
  // before the subset is taken; what matters here is that Camera Experiments
  // inherits that and cannot resolve a value Program would refuse.
  auto out_of_range = YAML::Clone(baseline);
  out_of_range["rink"]["camera"]["breakaway_detection"]["group_ratio_threshold"] = 0.49;
  Check(
      !hm::tracking::ReadCameraExperimentControlDefaults(out_of_range).ok(),
      "A camera experiment default below its slider range was accepted");
  // The four motion overrides scale without rounding, so a canonical value
  // that is not whole once scaled has no slider position. The contract
  // generator has to refuse the same ones; see ROUNDED_EXPERIMENT_CONTROLS.
  auto fractional = YAML::Clone(baseline);
  fractional["rink"]["camera"]["motion_overrides"]["max_speed_x"] = 1.25;
  Check(
      !hm::tracking::ReadCameraExperimentControlDefaults(fractional).ok(),
      "A motion override that does not land on a slider step was accepted");
  auto whole = YAML::Clone(baseline);
  whole["rink"]["camera"]["motion_overrides"]["max_speed_x"] = 1.5;
  const auto scaled = hm::tracking::ReadCameraExperimentControlDefaults(whole);
  Check(scaled.ok() && scaled->at("Max_Speed_X_x10") == 15, "A whole motion override did not reach its slider units");
  auto missing = YAML::Clone(baseline);
  missing["rink"]["camera"].remove("zoom_in_aggressiveness");
  Check(
      !hm::tracking::ReadCameraExperimentControlDefaults(missing).ok(),
      "A missing canonical camera value was silently supplied");
}
} // namespace

int main() {
  const auto baseline = YAML::LoadFile("configs/baseline.yaml");
  const auto resolved_defaults = hm::tracking::ReadPlaytrackerControlValues(baseline);
  Check(resolved_defaults.ok(), "Required baseline camera controls were rejected");
  const auto defaults = *resolved_defaults;
  auto values = defaults;
  const auto source = YAML::Load(R"(
play-tracker:
  camera-name: private-native-camera
  untouched: custom
  hstream-runtime-tuning: {max-speed-y: 99}
  live-boxes:
    - {name: current_roi_aspect, max-speed-x: 7, max-speed-y: 8}
    - {name: current_roi, max-speed-x: 9, max-speed-y: 10}
)");
  values["Apply_To_Fast_Box"] = 1;
  values["Apply_To_Follower_Box"] = 0;
  values["Max_Speed_X_x10"] = 123;
  values["Overshoot_Speed_Ratio_x100"] = 0;
  values["Ignore_Oversized_Players"] = 1;
  values["Oversized_Player_Percent"] = 125.25;
  values["Stop_Direction_Change_Delay_Frames"] = 17;
  const auto result = hm::tracking::BuildPlaytrackerRuntimeControls(
      source,
      values,
      defaults,
      {"Max_Speed_X_x10",
       "Overshoot_Speed_Ratio_x100",
       "Ignore_Oversized_Players",
       "Oversized_Player_Percent",
       "Stop_Direction_Change_Delay_Frames"},
      false);
  Check(result.ok(), "Valid immutable runtime delta was rejected");
  const auto tracker = (*result)["play-tracker"];
  const auto tuning = tracker["hstream-runtime-tuning"];
  Check(tuning.size() == 5 && !tuning["max-speed-y"].IsDefined(), "A stale delta entered the new snapshot");
  Check(
      tuning["max-speed-x"].as<double>() == 12.3 && tuning["overshoot-scale-speed-ratio"].as<double>() == 0.01,
      "Desktop step conversion or minimum overshoot ratio changed");
  Check(tuning["oversized-bbox-percent"].as<double>() == 125.25, "A desktop percentage lost its fractional step");
  Check(
      tuning["ignore-oversized-bboxes"].as<bool>() && tuning["stop-translation-on-dir-change-delay"].as<int>() == 17,
      "Boolean or integer runtime fields changed units");
  Check(
      tracker["live-boxes"][0]["max-speed-x"].as<double>() == 7 &&
          tracker["live-boxes"][1]["max-speed-x"].as<double>() == 12.3 &&
          tracker["live-boxes"][1]["max-speed-y"].as<double>() == 10,
      "Native fast/follower role order or untouched base values changed");
  Check(
      tracker["camera-name"].as<std::string>() == "private-native-camera" &&
          tracker["untouched"].as<std::string>() == "custom" &&
          source["play-tracker"]["live-boxes"][1]["max-speed-x"].as<int>() == 9,
      "Publication mutated its base document or discarded configured fields");
  const auto both = hm::tracking::BuildPlaytrackerRuntimeControls(source, values, defaults, {"Max_Speed_X_x10"}, true);
  Check(
      both.ok() && (*both)["play-tracker"]["hstream-apply-to-fast-box"].as<bool>() &&
          (*both)["play-tracker"]["hstream-apply-to-follower-box"].as<bool>(),
      "Forced replay did not target both configured roles");
  auto invalid = values;
  invalid["Max_Speed_X_x10"] = 2001;
  Check(
      !hm::tracking::BuildPlaytrackerRuntimeControls(source, invalid, defaults, {"Max_Speed_X_x10"}, false).ok(),
      "Out-of-range runtime speed was admitted");
  auto incomplete = defaults;
  incomplete.erase("Max_Speed_X_x10");
  Check(
      !hm::tracking::BuildPlaytrackerRuntimeControls(source, values, incomplete, {}, false).ok(),
      "Missing baseline control acquired an independent default");
  Check(
      !hm::tracking::BuildPlaytrackerRuntimeControls(source, values, defaults, {"unknown"}, false).ok(),
      "Unknown control entered a native runtime document");
  const auto empty = hm::tracking::BuildPlaytrackerRuntimeControls(source, defaults, defaults, {}, false);
  Check(
      empty.ok() && (*empty)["play-tracker"]["hstream-runtime-tuning"].size() == 0,
      "An unchanged control created a sparse runtime override");
  for (const bool excluded : {true, false}) {
    values["Ignore_Referees"] = excluded;
    values["Ignore_Goalies"] = excluded;
    values["Max_Speed_X_x10"] = excluded ? 123 : defaults.at("Max_Speed_X_x10");
    const auto reset = hm::tracking::BuildPlaytrackerRuntimeControls(
        source, values, defaults, {"Ignore_Referees", "Ignore_Goalies", "Max_Speed_X_x10"}, true);
    Check(reset.ok(), "Role filters rejected a coalesced camera edit/reset");
    const auto delta = (*reset)["play-tracker"]["hstream-runtime-tuning"];
    Check(
        delta["ignore-referees"].as<bool>() == excluded && delta["ignore-goalies"].as<bool>() == excluded &&
            delta["max-speed-x"].as<double>() == values.at("Max_Speed_X_x10") / 10,
        "Role filter edits/reset lost boolean values or a coalesced motion change");
  }
  auto missing_role = YAML::Clone(baseline);
  missing_role["rink"]["tracking"].remove("cam_ignore_goalies");
  Check(!hm::tracking::ReadPlaytrackerControlValues(missing_role).ok(), "A missing role default was silently supplied");
  for (const bool excluded : {true, false}) {
    auto canonical = YAML::Clone(baseline);
    canonical["rink"]["tracking"]["cam_ignore_referees"] = !excluded;
    canonical["rink"]["tracking"]["cam_ignore_goalies"] = !excluded;
    auto materialized = YAML::Clone(source);
    materialized["play-tracker"]["ignore-referees"] = excluded;
    materialized["play-tracker"]["ignore-goalies"] = excluded;
    const auto actual = hm::tracking::ReadPlaytrackerControlValues(canonical, &materialized);
    Check(
        actual.ok() && actual->at("Ignore_Referees") == excluded && actual->at("Ignore_Goalies") == excluded,
        "Initial role readback ignored the materialized native tracker precedence");
    materialized["play-tracker"].remove("ignore-goalies");
    Check(
        !hm::tracking::ReadPlaytrackerControlValues(canonical, &materialized).ok(),
        "Incomplete native role state silently fell back to canonical values");
  }
  CheckBreakawayDetection(baseline, source, defaults);
  CheckCameraExperimentDefaults(baseline, defaults);
  return 0;
}
