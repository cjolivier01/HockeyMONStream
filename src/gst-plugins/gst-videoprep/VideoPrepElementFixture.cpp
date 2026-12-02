#include "hstream/src/gst-plugins/gst-videoprep/algorithm-base/CustomAlgorithmBase.h"

namespace {
class MarkInput final : public hm::CustomAlgorithmBase {
 public:
  MarkInput() : CustomAlgorithmBase(0, 1) {}

  bool SetProperty(const hm::Property& property) override {
    if (property.key == "finalize-telemetry")
      return property.value == "1";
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
};
} // namespace

extern "C" hm::IDSCustomLibrary* CreateCustomAlgoCtx(GObject* element) {
  return GST_IS_BASE_TRANSFORM(element) ? new MarkInput : nullptr;
}
