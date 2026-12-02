#include "hstream/src/gst-plugins/gst-videoprep/algorithm-base/hmcustomlib_base.hpp"

namespace {
// Loaded by the production factory across a real DSO boundary on both backends.
class TestAlgorithm final : public hm::DSCustomLibraryBase {
 public:
  using DSCustomLibraryBase::DSCustomLibraryBase;

  absl::Status PostCapsInit(hm::DSCustom_CreateParams* params) override {
    auto status = DSCustomLibraryBase::PostCapsInit(params);
    if (!status.ok())
      return status;
    params->m_bufferPool = CreateBufferPool(&params->m_bufferPoolConfig, params->m_outCaps);
    return params->m_bufferPool ? absl::OkStatus() : absl::InternalError("Could not activate the GPU pool");
  }

  bool SetProperty(const hm::Property& prop) override {
    return prop.key == "mode" && prop.value == "test";
  }
  bool HandleEvent(GstEvent* event) override {
    return GST_EVENT_TYPE(event) == GST_EVENT_EOS;
  }
  char* QueryProperties() override {
    return g_strdup("mode");
  }
  hm::BufferResult ProcessBuffer(GstBuffer* buffer) override {
    GstMapInfo map = GST_MAP_INFO_INIT;
    if (!gst_buffer_map(buffer, &map, GST_MAP_READ))
      return hm::BufferResult::Buffer_Error;
    const auto* surface = reinterpret_cast<const NvBufSurface*>(map.data);
    const bool matches = map.size == sizeof(NvBufSurface) && surface->surfaceList && surface->batchSize == 1 &&
        surface->gpuId == m_gpuId && surface->surfaceList[0].width == static_cast<guint>(m_outVideoInfo.width) &&
        surface->surfaceList[0].height == static_cast<guint>(m_outVideoInfo.height);
    gst_buffer_unmap(buffer, &map);
    return matches ? hm::BufferResult::Buffer_Ok : hm::BufferResult::Buffer_Error;
  }
};
} // namespace

extern "C" hm::IDSCustomLibrary* CreateCustomAlgoCtx(GObject* object) {
  return GST_IS_BASE_TRANSFORM(object) ? new TestAlgorithm(GST_BASE_TRANSFORM(object)) : nullptr;
}
