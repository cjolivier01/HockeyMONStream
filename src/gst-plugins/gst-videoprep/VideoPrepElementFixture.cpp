#include "hstream/src/gst-plugins/gst-videoprep/algorithm-base/CustomAlgorithmBase.h"

#include <string>

namespace {
class MarkInput final : public hm::CustomAlgorithmBase {
 public:
  MarkInput() : CustomAlgorithmBase(0, 1) {}

  bool SetProperty(const hm::Property& property) override {
    if (property.key == "finalize-telemetry")
      return property.value == "1";
    // Stand-ins for the stitcher's rotation and for the scoreboard corners it leaves ungraded,
    // which it takes as belonging to the rotation it was given before them: corners here have
    // to name the rotation this algorithm was last given. An output epoch carries a rotation, and
    // stands for one here by its whole text.
    if (property.key == "post-stitch-rotate-degrees" || property.key == "stitched-output-epoch") {
      rotation_ = property.value;
      return true;
    }
    if (property.key == "scoreboard-ungraded-polygon")
      return property.value == rotation_;
    return CustomAlgorithmBase::SetProperty(property);
  }

  absl::Status GenerateOutput(NvDsBatchMeta*, NvBufSurface* input, NvBufSurface* output) override {
    if (output || !input || input->batchSize != 1 || !input->surfaceList || !input->surfaceList[0].dataPtr)
      return absl::InternalError("Expected an in-place native GPU surface");
    auto result = cudaMemsetAsync(input->surfaceList[0].dataPtr, 0x5a, 4, cuda_stream_);
    if (result == cudaSuccess)
      result = cudaStreamSynchronize(cuda_stream_);
    return hm::to_status(result);
  }

 private:
  std::string rotation_;
};
} // namespace

extern "C" hm::IDSCustomLibrary* CreateCustomAlgoCtx(GObject* element) {
  return GST_IS_BASE_TRANSFORM(element) ? new MarkInput : nullptr;
}
