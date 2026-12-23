#include "hstream/src/libs/detection/HipDetector.h"
#include "hstream/src/libs/gpu/Runtime.h"

#include <cmath>
#include <cstdio>
#include <limits>
#include <stdexcept>
#include <utility>

#include "hstream/src/libs/detection/DetectionPostprocess.h"

namespace hm::detection {
namespace {
void Hip(hipError_t status) {
  if (status != hipSuccess)
    throw std::runtime_error(hipGetErrorString(status));
}
void Cleanup(hipError_t status) noexcept {
  if (status != hipSuccess)
    std::fprintf(stderr, "AMD detector cleanup: %s\n", hipGetErrorString(status));
}
struct DrainOnFailure {
  hipStream_t stream;
  bool complete{false};
  ~DrainOnFailure() {
    if (!complete)
      Cleanup(hipStreamSynchronize(stream));
  }
};
class DeviceScope {
 public:
  explicit DeviceScope(int device) {
    Hip(hipGetDevice(&previous_));
    Hip(hipSetDevice(device));
  }
  ~DeviceScope() {
    Cleanup(hipSetDevice(previous_));
  }

 private:
  int previous_;
};
} // namespace
struct HipDetector::Impl {
  DetectorConfig config;
  std::unique_ptr<gpu::MigraphxSession> session;
  hipStream_t stream{nullptr};
  bool retired{false};
  uint32_t rows{0};
  uint32_t rows_per_tile{0};
  uint32_t* device_count{nullptr};
  uint32_t* host_count{nullptr};
  Proposal* device_proposals{nullptr};
  Proposal* host_proposals{nullptr};
  explicit Impl(DetectorConfig config) : config(std::move(config)) {}
  ~Impl() {
    try {
      DeviceScope scope(config.device);
      if (stream)
        Cleanup(hipStreamSynchronize(stream));
      session.reset();
      if (device_count)
        Cleanup(hm::gpu::FreeDeviceReady(device_count));
      if (host_count)
        Cleanup(hipHostFree(host_count));
      if (device_proposals)
        Cleanup(hm::gpu::FreeDeviceReady(device_proposals));
      if (host_proposals)
        Cleanup(hipHostFree(host_proposals));
    } catch (const std::exception& error) {
      std::fprintf(stderr, "AMD detector cleanup: %s\n", error.what());
    }
  }
};
HipDetector::HipDetector(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
HipDetector::~HipDetector() = default;
const std::string& HipDetector::program_key() const {
  return impl_->session->cache_key();
}

absl::StatusOr<std::unique_ptr<HipDetector>> HipDetector::Create(const DetectorConfig& config) {
  if (config.width <= 0 || config.height <= 0 || config.classes <= 0 || config.maximum_detections <= 0 ||
      !std::isfinite(config.scale) || config.scale <= 0 || !std::isfinite(config.confidence_threshold) ||
      config.confidence_threshold < 0 || config.confidence_threshold > 1 || !std::isfinite(config.iou_threshold) ||
      config.iou_threshold < 0 || config.iou_threshold > 1)
    return absl::InvalidArgumentError("Invalid AMD detector configuration");
  if (config.tiling) {
    const auto status = ValidateTileInference(*config.tiling);
    if (!status.ok())
      return status;
  }
  const size_t batch = config.tiling ? 2 : 1;
  auto session = gpu::MigraphxSession::Compile(
      config.onnx,
      {{config.input_name, {batch, 3, static_cast<size_t>(config.height), static_cast<size_t>(config.width)}}},
      config.precision,
      config.device,
      config.maximum_io_bytes,
      config.cache);
  if (!session.ok())
    return session.status();
  if ((*session)->output_count() != 1)
    return absl::InvalidArgumentError("Detector must have one [batch,N,6] output");
  const auto& shape = (*session)->output(0).dimensions;
  if (shape.size() != 3 || shape[0] != batch || shape[2] != 6 || !shape[1] ||
      shape[1] > (std::numeric_limits<uint32_t>::max() - 255) / batch ||
      shape[1] > config.maximum_io_bytes / (batch * 2 * sizeof(Proposal)))
    return absl::InvalidArgumentError("Detector output is not bounded [batch,N,6]");
  try {
    DeviceScope scope(config.device);
    auto impl = std::make_unique<Impl>(config);
    impl->rows_per_tile = shape[1];
    impl->rows = batch * shape[1];
    impl->session = std::move(*session);
    Hip(hm::gpu::AllocateDeviceReady(reinterpret_cast<void**>(&impl->device_count), sizeof(uint32_t)));
    Hip(hipHostMalloc(reinterpret_cast<void**>(&impl->host_count), sizeof(uint32_t)));
    Hip(hm::gpu::AllocateDeviceReady(reinterpret_cast<void**>(&impl->device_proposals), impl->rows * sizeof(Proposal)));
    Hip(hipHostMalloc(reinterpret_cast<void**>(&impl->host_proposals), impl->rows * sizeof(Proposal)));
    return std::unique_ptr<HipDetector>(new HipDetector(std::move(impl)));
  } catch (const std::exception& error) {
    return absl::InternalError(std::string("AMD detector preparation: ") + error.what());
  }
}

absl::StatusOr<std::vector<Proposal>> HipDetector::Detect(const Image& image, hipStream_t stream) {
  auto& impl = *impl_;
  const auto& config = impl.config;
  if (impl.retired)
    return absl::FailedPreconditionError("AMD detector retired after GPU failure");
  if (!stream || stream == hipStreamLegacy || stream == hipStreamPerThread || (impl.stream && impl.stream != stream))
    return absl::InvalidArgumentError("AMD detector requires one explicit caller stream");
  std::vector<DetectionTile> tiles{FullFrameDetectionCrop(image.width, image.height, config.primary_gie)};
  if (config.tiling) {
    const auto plan = MakeDetectionTiles(image.width, image.height, config.tiling->overlap);
    if (!plan.ok())
      return plan.status();
    tiles.assign(plan->begin(), plan->end());
  }
  const auto make_letterbox = config.primary_gie ? MakePrimaryLetterbox : MakeLetterbox;
  const auto box = make_letterbox(
      tiles[0].width,
      tiles[0].height,
      config.width,
      config.height,
      config.maintain_aspect,
      config.symmetric_padding,
      config.scale);
  if (!box.ok())
    return box.status();
  try {
    DeviceScope scope(config.device);
    hipDevice_t stream_device;
    Hip(hipStreamGetDevice(stream, &stream_device));
    if (stream_device != config.device)
      return absl::InvalidArgumentError("Detector stream belongs to another device");
    impl.stream = stream;
    DrainOnFailure drain{stream};
    const size_t tensor_stride = size_t(config.width) * config.height * 3;
    const auto prepare = config.primary_gie ? PreprocessPrimaryDetectorTile : PreprocessDetectorTile;
    for (size_t index = 0; index < tiles.size(); ++index)
      Hip(prepare(image, tiles[index], *box, impl.session->input(0).data + index * tensor_stride, stream));
    auto status = impl.session->Enqueue(stream);
    if (!status.ok()) {
      impl.retired = true;
      return status;
    }
    Hip(FilterDetectorProposals(
        impl.session->output(0).data,
        impl.rows,
        config.classes,
        config.confidence_threshold,
        config.width,
        config.height,
        impl.device_proposals,
        impl.device_count,
        stream));
    Hip(hipMemcpyAsync(impl.host_count, impl.device_count, sizeof(uint32_t), hipMemcpyDeviceToHost, stream));
    Hip(hipStreamSynchronize(stream));
    if (*impl.host_count > impl.rows)
      throw std::runtime_error("Invalid compact proposal count");
    if (*impl.host_count) {
      Hip(hipMemcpyAsync(
          impl.host_proposals,
          impl.device_proposals,
          *impl.host_count * sizeof(Proposal),
          hipMemcpyDeviceToHost,
          stream));
      Hip(hipStreamSynchronize(stream));
    }
    drain.complete = true;
    const auto suppress = [&](std::vector<Proposal> proposals, const DetectionTile& tile) {
      if (config.primary_gie)
        return PrimaryFrameProposals(
            std::move(proposals),
            config.iou_threshold,
            config.maximum_detections,
            *box,
            tile.width,
            tile.height,
            image.height);
      return SuppressProposals(
          std::move(proposals), config.iou_threshold, config.maximum_detections, *box, tile.width, tile.height);
    };
    if (!config.tiling)
      return suppress({impl.host_proposals, impl.host_proposals + *impl.host_count}, tiles.front());
    std::array<std::vector<Proposal>, 2> per_tile;
    for (uint32_t index = 0; index < *impl.host_count; ++index) {
      const auto& p = impl.host_proposals[index];
      per_tile[p.source_index / impl.rows_per_tile].push_back(p);
    }
    std::vector<TileProposal> merged;
    for (unsigned index = 0; index < tiles.size(); ++index) {
      const auto& tile = tiles[index];
      auto selected = suppress(std::move(per_tile[index]), tile);
      if (!selected.ok())
        return selected.status();
      for (auto p : *selected) {
        if (config.primary_gie) {
          p.right = std::min(p.right, float(tile.width));
          p.bottom = std::min(p.bottom, float(tile.height));
          if (p.right <= p.left || p.bottom <= p.top)
            continue;
        }
        p.left += tile.left;
        p.right += tile.left;
        p.top += tile.top;
        p.bottom += tile.top;
        merged.push_back({p, index});
      }
    }
    const auto selected = MergeTileProposals(merged, config.tiling->merge_iou);
    if (!selected.ok())
      return selected.status();
    std::vector<Proposal> result;
    for (size_t index : *selected)
      result.push_back(merged[index].box);
    return result;
  } catch (const std::exception& error) {
    impl.retired = true;
    return absl::InternalError(std::string("AMD detector: ") + error.what());
  }
}
} // namespace hm::detection
