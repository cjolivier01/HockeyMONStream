#pragma once

#include "hstream/src/libs/detection/HipDetector.h"
#include "hstream/src/libs/program/ProgramDetectorSettings.h"

namespace hm::program {

inline detection::DetectorConfig MakeHipDetectorConfig(
    const ProgramDetectorSettings& model,
    int device,
    size_t maximum_io_bytes,
    std::optional<gpu::MigraphxCacheConfig> cache,
    std::optional<detection::TileInferenceSettings> tiling) {
  return {
      model.onnx,
      model.input_name,
      model.width,
      model.height,
      model.classes,
      device,
      model.maximum_detections,
      model.scale,
      model.confidence_threshold,
      model.iou_threshold,
      model.maintain_aspect,
      model.symmetric_padding,
      model.fp16 ? gpu::MigraphxSession::Precision::kFloat16 : gpu::MigraphxSession::Precision::kFloat32,
      maximum_io_bytes,
      std::move(cache),
      tiling};
}

} // namespace hm::program
