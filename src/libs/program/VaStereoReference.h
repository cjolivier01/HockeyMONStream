#pragma once

#include <gst/gst.h>
#include <filesystem>
#include <memory>

namespace hm::program {
// Optional downstream branch of the pinned stereo reference. The source and
// stitch-only driver can run without linking a detector or opening its runtime.
class StereoReferenceOutput {
 public:
  virtual ~StereoReferenceOutput() = default;
  virtual GstElement* handoff() const = 0;
  virtual void CheckArchive(unsigned frames) = 0;
  virtual void MarkTelemetry(bool success) = 0;
  virtual void FinalizeTelemetry() = 0;
};

using StereoReferenceFactory = std::unique_ptr<StereoReferenceOutput> (*)(
    GstElement*,
    GstElement*,
    const std::filesystem::path&,
    const std::filesystem::path&,
    const std::filesystem::path&,
    GstClockTime);

int RunVaStereoReference(int argc, char** argv, StereoReferenceFactory make_program);
} // namespace hm::program
