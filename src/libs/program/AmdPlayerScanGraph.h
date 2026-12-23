#pragma once

#include <functional>
#include <memory>

#include "hstream/src/gst-plugins/gst-hminfer/PanoramaInfer.h"
#include "hstream/src/libs/gpu/vaapi/VaStereoVideo.h"
#include "hstream/src/libs/program/ProgramCalibration.h"
#include "hstream/src/libs/program/ProgramLaunchConfig.h"

namespace hm::program {

struct AmdPlayerScanGraphConfig {
  // Resolved for Program: the saved cameras, the detector and the blend.
  const ProgramLaunchConfig& launch;
  // Positioned by this graph. One graph at a time uses a reader.
  gpu::VaStereoVideo& reader;
  // The saved calibration the stitcher loads: its canvas bound, and the
  // reference and revision the launch names, if it names them.
  ProgramCalibrationRequest calibration;
  // The first pair's place on the synchronized recording.
  GstClockTime start;
  // An interrupt, a termination or the game owner's stop.
  std::function<bool()> cancelled;
};

// The analysis graph of the player frame scan on HIP: synchronized VA camera
// pairs, the shared stitcher on the saved maps with Program's tone and the
// saved rotation, the panorama detector on every frame it is given, the saved
// rink mask, and a sink that drops the result. It is the head of the Program
// graph, without tracking, camera, cropper or any output.
//
// The stitcher leaves each frame its camera pair's identity. A scan gates the
// frames the detector is given on `detector()`'s sink pad and reads the people
// the mask kept on `fieldmask()`'s source pad.
class AmdPlayerScanGraph {
 public:
  // Compiles or loads the detector and builds the stopped graph.
  static absl::StatusOr<std::unique_ptr<AmdPlayerScanGraph>> Create(const AmdPlayerScanGraphConfig& config);
  // Stops the graph. Probes on its pads are removed before this.
  ~AmdPlayerScanGraph();
  AmdPlayerScanGraph(const AmdPlayerScanGraph&) = delete;
  AmdPlayerScanGraph& operator=(const AmdPlayerScanGraph&) = delete;

  GstElement* pipeline() const;
  GstElement* detector() const;
  GstElement* fieldmask() const;
  // What the detector was prepared from, and what it compiled.
  const PanoramaInferModel& model() const;
  // What the stitcher and the rink filter were given.
  double rotation_degrees() const;
  size_t max_output_width() const;
  float raise_bbox_center_by_height_ratio() const;
  float lower_bbox_bottom_by_height_ratio() const;

  // Plays pairs until `complete` answers true, the recording ends, the graph
  // fails or the run is cancelled, and then stops the graph. `complete` is
  // asked from another thread, at the launch's cancellation interval.
  // Returns whether the recording ended: every pair it held went through the
  // graph. A cancelled run returns Cancelled. Call once.
  absl::StatusOr<bool> Run(const std::function<bool()>& complete);

 private:
  struct Impl;
  explicit AmdPlayerScanGraph(std::unique_ptr<Impl> impl);
  std::unique_ptr<Impl> impl_;
};

} // namespace hm::program
