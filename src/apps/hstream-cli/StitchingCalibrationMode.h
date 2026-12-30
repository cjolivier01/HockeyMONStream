#pragma once

#include <string>

#include <yaml-cpp/yaml.h>

namespace hm::pipeline_internal {

inline void suppress_player_analytics(YAML::Node pipeline) {
  if (pipeline && pipeline.IsMap())
    pipeline.remove("player-analytics");
}

inline void suppress_rink_framing(YAML::Node pipeline) {
  if (pipeline && pipeline.IsMap() && pipeline["ds-playtracker"].IsMap())
    pipeline["ds-playtracker"]["private-properties"]["rink-camera-enable"] = 0;
}

// Keep stitching calibration on the shortest useful video graph. Sources,
// streammux, hmstitcher, sinks, audio, and preview branches remain available;
// every stage that consumes the stitched output for Program production is
// disabled before the DeepStream graph is parsed and constructed.
inline void configure_stitching_calibration_pipeline(YAML::Node pipeline, bool prepare_ice_mask = false) {
  if (!pipeline || !pipeline.IsMap())
    return;
  suppress_player_analytics(pipeline);
  suppress_rink_framing(pipeline);

  constexpr const char* kDownstreamStages[] = {
      "hm-image-meta-merger",
      "hmplaycropper",
      "segvisual",
      "primary-gie",
      "nvds-analytics",
      "ds-playtracker",
      "tracker",
      "ds-example",
      "ds-fieldmask",
      "pre-process",
      "osd",
      "tiled-display",
      "img-save",
      "message-converter",
  };
  for (const char* stage : kDownstreamStages) {
    if (pipeline[stage].IsDefined())
      pipeline[stage]["enable"] = 0;
  }

  for (const auto& entry : pipeline) {
    if (!entry.first.IsScalar() || !entry.second.IsMap())
      continue;
    const std::string name = entry.first.as<std::string>();
    if (name.rfind("secondary-gie", 0) == 0 || name.rfind("secondary-preprocess", 0) == 0)
      pipeline[name]["enable"] = 0;
  }

  // The explicit calibration UI only needs stitching artifacts. Program mode
  // retains the default and generates the rink mask before continuing into
  // detection and play tracking.
  if (pipeline["hmstitcher"].IsMap())
    pipeline["hmstitcher"]["private-properties"]["calibrate-field-mask"] = prepare_ice_mask ? 1 : 0;
}

// A bounded analysis or measurement pass publishes nothing: one unsynchronized
// fake sink, no audio, no preview window and no looping.
inline void use_only_fake_sink(YAML::Node pipeline) {
  pipeline["hmstitcher"]["show"] = 0;
  for (const auto& entry : pipeline) {
    if (!entry.first.IsScalar() || !entry.second.IsMap())
      continue;
    const std::string name = entry.first.as<std::string>();
    if (name.rfind("hmaudio", 0) == 0 || name.rfind("sink", 0) == 0)
      pipeline[name]["enable"] = 0;
  }
  pipeline["sink0"]["enable"] = 1;
  pipeline["sink0"]["type"] = 1;
  pipeline["sink0"]["sync"] = 0;
  pipeline["sink0"]["sink-id"] = 0;
  pipeline["tests"]["pipeline-recreate-sec"] = 0;
  pipeline["tests"]["file-loop"] = 0;
}

// The benchmark starts with the cameras, stitcher and a single unpaced sink.
// A saved setting or command-line override must not add work or pace the run.
inline void configure_stitching_benchmark_pipeline(YAML::Node pipeline) {
  if (!pipeline || !pipeline.IsMap())
    return;
  configure_stitching_calibration_pipeline(pipeline);
  use_only_fake_sink(pipeline);
  // The parser accepts underscore aliases, and the bin appends private
  // properties after the structural settings. Keep the element load-only,
  // without the bin's preview branch or the stitcher's own diagnostic views.
  auto stitcher = pipeline["hmstitcher"];
  auto properties = stitcher["private-properties"];
  for (const char* key :
       {"configure-only", "configure_only", "one-pass-mode", "one_pass_mode", "ui-preview", "ui_preview"}) {
    stitcher.remove(key);
    properties.remove(key);
  }
  for (const char* key :
       {"show",
        "calibrate_field_mask",
        "mask-preparation",
        "materialize-selected-frames-only",
        "emit-frame-pair-meta",
        "emit-calibration-mask-fingerprint"})
    properties.remove(key);
  stitcher["ui-preview"] = 0;
  stitcher["configure-only"] = 0;
  stitcher["one-pass-mode"] = 0;
  for (const auto& entry : pipeline) {
    if (!entry.first.IsScalar() || !entry.second.IsMap() || !entry.second["enable"].IsDefined())
      continue;
    const std::string name = entry.first.as<std::string>();
    if (name.rfind("source", 0) != 0 && name != "hmstitcher" && name != "sink0")
      pipeline[name]["enable"] = 0;
  }
}

// Player-frame analysis consumes the exact rink-filtered population that feeds
// Program tracking. This policy also runs during asset discovery, before model
// resolution, so enabling inference here provisions the normal detector.
inline void configure_stitching_player_scan_pipeline(YAML::Node pipeline) {
  if (!pipeline || !pipeline.IsMap())
    return;
  configure_stitching_calibration_pipeline(pipeline);
  pipeline["primary-gie"]["enable"] = 1;
  pipeline["primary-gie"]["interval"] = 0;
  pipeline["ds-fieldmask"]["enable"] = 1;
  pipeline["ds-fieldmask"]["require-existing-mask"] = 1;
  pipeline["ds-fieldmask"]["properties"]["require-existing-mask"] = true;
  pipeline["hmstitcher"]["private-properties"]["emit-frame-pair-meta"] = 1;
  // One synchronized camera pair yields one stitched frame. The scan gate can
  // discard unsampled buffers without altering any source/mux completeness rule.
  pipeline["streammux"]["batch-size"] = 2;
  use_only_fake_sink(pipeline);
}

inline void configure_int8_sampling_pipeline(YAML::Node pipeline) {
  configure_stitching_player_scan_pipeline(pipeline);
  if (!pipeline || !pipeline.IsMap())
    return;
  pipeline["primary-gie"]["enable"] = 0;
  pipeline["ds-fieldmask"]["enable"] = 0;
}

inline void configure_selected_frame_materialization_pipeline(YAML::Node pipeline) {
  configure_int8_sampling_pipeline(pipeline);
  pipeline["hmstitcher"]["configure-only"] = 0;
  pipeline["hmstitcher"]["one-pass-mode"] = 1;
  pipeline["hmstitcher"]["private-properties"]["materialize-selected-frames-only"] = 1;
  pipeline["hmstitcher"]["private-properties"]["calibrate-field-mask"] = 0;
  pipeline.remove("ui-preview");
}

// A bounded preparation pass has no Program outputs, audio or previews. It
// reuses the same GPU stitcher and paired-source pipeline as experiment scans.
inline void configure_rink_mask_preparation_pipeline(YAML::Node pipeline, bool create_mask) {
  configure_int8_sampling_pipeline(pipeline);
  pipeline["hmstitcher"]["configure-only"] = 0;
  pipeline["hmstitcher"]["one-pass-mode"] = 1;
  pipeline["hmstitcher"]["private-properties"]["calibrate-field-mask"] = create_mask ? 1 : 0;
  pipeline["hmstitcher"]["private-properties"]["mask-preparation"] = 1;
}

} // namespace hm::pipeline_internal
