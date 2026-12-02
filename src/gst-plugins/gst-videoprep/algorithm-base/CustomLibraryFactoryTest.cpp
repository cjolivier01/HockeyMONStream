#include "hstream/src/gst-plugins/gst-videoprep/algorithm-base/hmcustomlib_factory.hpp"

#include <gst/video/video.h>
#include <gstnvdsbufferpool.h>
#include <nvbufsurface.h>

#include <filesystem>
#include <memory>

namespace {
void LoadAndAcquire(const char* file) {
  auto* element = gst_element_factory_make("identity", nullptr);
  g_assert_nonnull(element);
  hm::DSCustomLibrary_Factory factory;
  std::unique_ptr<hm::IDSCustomLibrary> algorithm(factory.CreateCustomAlgoCtx(file, G_OBJECT(element)));
  g_assert_nonnull(algorithm);
  g_assert_true(algorithm->SetProperty({"mode", "test"}));
  auto* properties = algorithm->QueryProperties();
  g_assert_cmpstr(properties, ==, "mode");
  g_free(properties);

  auto* caps = gst_caps_from_string("video/x-raw(memory:NVMM),format=RGBA,width=32,height=16,framerate=30/1");
  hm::DSCustom_CreateParams params;
  params.m_element = GST_BASE_TRANSFORM(element);
  params.m_inCaps = params.m_outCaps = caps;
  params.m_bufferPoolConfig.cuda_mem_type = NVBUF_MEM_CUDA_DEVICE;
  params.m_bufferPoolConfig.max_buffers = 1;
  params.m_bufferPoolConfig.extra_buffers = 0;
  params.m_bufferPoolConfig.batch_size = 1;
  g_assert_true(algorithm->PreCapsInit(&params).ok());
  g_assert_true(algorithm->PostCapsInit(&params).ok());
  gst_caps_unref(caps);
  g_assert_true(GST_IS_NVDS_BUFFER_POOL(params.m_bufferPool));

  GstBuffer* frame = nullptr;
  g_assert_cmpint(gst_buffer_pool_acquire_buffer(params.m_bufferPool, &frame, nullptr), ==, GST_FLOW_OK);
  g_assert_cmpint(int(algorithm->ProcessBuffer(frame)), ==, int(hm::BufferResult::Buffer_Ok));
  gst_buffer_unref(frame);
  GstEvent* eos = gst_event_new_eos();
  g_assert_true(algorithm->HandleEvent(eos));
  gst_event_unref(eos);
  gst_buffer_pool_set_active(params.m_bufferPool, FALSE);
  gst_object_unref(params.m_bufferPool);
  algorithm.reset();
  gst_object_unref(element);
}
} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  g_assert_cmpint(argc, ==, 2);
  const auto module = std::filesystem::absolute(argv[1]);
  for (const auto& missing : {module.string() + ".missing", std::string("libgstreamer-1.0.so.0")}) {
    hm::DSCustomLibrary_Factory factory;
    bool rejected = false;
    try {
      factory.CreateCustomAlgoCtx(missing, nullptr);
    } catch (const std::runtime_error&) {
      rejected = true;
    }
    g_assert_true(rejected);
  }
  LoadAndAcquire(module.c_str());
  // Closing the loader after destroying the context must allow a second load.
  LoadAndAcquire(module.c_str());
  return 0;
}
