#pragma once

#include "hstream/src/libs/common/ConfigLayers.h"
#include "hstream/src/libs/stitching/VideoLensMetadata.h"

namespace hm::stitching {
// Recognized non-null optics leaves distinguish legacy manual settings from
// empty/null maps that simply inherit the selected camera profile.
bool HasManualInputLensOverrides(const YAML::Node& config);
void PreserveLegacyInputLensSelection(YAML::Node& effective, const YAML::Node& layer);

// Resolve the selected source playlists without decoding for orientation. Only
// Auto selections are imported; experiment snapshots can freeze exact values.
AutoInputLensResult ReadAutoInputLensForGame(
    const std::filesystem::path& game,
    const YAML::Node& config,
    const StitchCameraSelection& selection,
    bool force_video_discovery = false,
    bool live_sources = false);
// Apply ranked native and per-camera optics controls before reading automatic
// recording metadata. The resolved camera is written into the effective settings.
absl::Status ResolveCalibrationCamera(
    const std::filesystem::path& game,
    YAML::Node& effective,
    const hm::config::LeafRanks& ranks,
    bool force_video_discovery,
    bool live_sources = false);
} // namespace hm::stitching
