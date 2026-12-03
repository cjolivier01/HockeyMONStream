#pragma once

#include "VaStereoReference.h"

#include <filesystem>
#include <memory>
#include <optional>
#include <vector>

#include "hstream/src/libs/program/VaProgramBridge.h"
#include "hstream/src/libs/tracking/ProgramTracking.h"

namespace hm::program {
// Offline qualification of the production elements downstream of the stitched panorama.
class VaProgramReference final : public StereoReferenceOutput {
 public:
  VaProgramReference(
      GstElement* graph,
      GstElement* stitcher,
      const std::filesystem::path& game,
      const std::filesystem::path& application,
      const std::filesystem::path& output,
      GstClockTime start);
  GstElement* handoff() const override {
    return handoff_;
  }
  void CheckArchive(unsigned frames) override;
  void MarkTelemetry(bool success) override;
  void FinalizeTelemetry() override;

 private:
  static GstPadProbeReturn Camera(GstPad*, GstPadProbeInfo*, gpointer);
  std::filesystem::path output_;
  YAML::Node camera_settings_;
  media::Mp4AudioReaderConfig audio_reader_{};
  GstElement* camera_ = nullptr;
  GstElement* handoff_ = nullptr;
  std::unique_ptr<VaProgramBridge> bridge_;
  std::unique_ptr<tracking::ProgramCamera> reference_;
  struct Sample {
    GstClockTime pts;
    std::optional<hm::BBox> camera;
  };
  std::vector<Sample> samples_;
  unsigned active_ = 0;
  uint64_t detections_ = 0, tracks_ = 0, rectangles_ = 0;
  float maximum_delta_ = 0;
};
} // namespace hm::program
