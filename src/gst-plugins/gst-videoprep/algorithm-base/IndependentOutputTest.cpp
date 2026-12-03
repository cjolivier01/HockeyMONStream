#include <vector>

#include "hstream/src/gst-plugins/gst-videoprep/algorithm-base/CustomAlgorithmBase.h"

namespace {

class OutputWorker final : public hm::CustomAlgorithmBase {
 public:
  explicit OutputWorker(bool transform) : CustomAlgorithmBase(0, 1) {
    m_transformMode = transform;
    m_frameinsertinterval = transform ? 1 : 0;
  }

  absl::Status GenerateOutput(NvDsBatchMeta*, NvBufSurface* input, NvBufSurface* output) override {
    if (output)
      output->numFilled = input->numFilled;
    return absl::OkStatus();
  }
};

void CheckLifetime(cudaStream_t stream, bool transform) {
  auto* element = gst_element_factory_make("identity", nullptr);
  auto* source = GST_BASE_TRANSFORM_SRC_PAD(element);
  auto* sink = gst_pad_new("hold-output", GST_PAD_SINK);
  auto* outputs = g_async_queue_new();
  gst_pad_set_element_private(sink, outputs);
  gst_pad_set_chain_function(sink, [](GstPad* pad, GstObject*, GstBuffer* owned) {
    g_async_queue_push(static_cast<GAsyncQueue*>(gst_pad_get_element_private(pad)), owned);
    return GST_FLOW_OK;
  });
  g_assert_true(gst_pad_set_active(sink, TRUE));
  g_assert_true(gst_pad_set_active(source, TRUE));
  g_assert_cmpint(gst_pad_link(source, sink), ==, GST_PAD_LINK_OK);
  auto* caps =
      gst_caps_from_string("video/x-raw(memory:NVMM),format=RGBA,width=64,height=32,framerate=30/1,batch-size=1");
  GstSegment segment;
  gst_segment_init(&segment, GST_FORMAT_TIME);
  g_assert_true(gst_pad_push_event(source, gst_event_new_stream_start("independent-output")));
  g_assert_true(gst_pad_push_event(source, gst_event_new_caps(caps)));
  g_assert_true(gst_pad_push_event(source, gst_event_new_segment(&segment)));

  OutputWorker worker(transform);
  hm::DSCustom_CreateParams params;
  params.m_element = GST_BASE_TRANSFORM(element);
  params.m_inCaps = params.m_outCaps = caps;
  params.m_cudaStream = stream;
  // Retain both the inserted frame and the ordinary transform output.
  params.m_bufferPoolConfig.max_buffers = 2;
  params.m_bufferPoolConfig.extra_buffers = 0;
  g_assert_true(worker.PostCapsInit(&params).ok());
  auto pool_config = params.m_bufferPoolConfig;
  pool_config.max_buffers = 1;
  pool_config.batch_size = 1;
  auto* upstream = worker.CreateBufferPool(&pool_config, caps);
  g_assert_nonnull(upstream);
  GstBuffer* pooled = nullptr;
  g_assert_cmpint(gst_buffer_pool_acquire_buffer(upstream, &pooled, nullptr), ==, GST_FLOW_OK);
  worker.getNvBufSurface(pooled)->numFilled = 1;
  GstMemory* const original_memory = gst_buffer_peek_memory(pooled, 0);
  auto* input = gst_buffer_new();
  gst_buffer_append_memory(input, gst_memory_ref(original_memory));
  g_assert_nonnull(gst_buffer_add_parent_buffer_meta(input, pooled));
  gst_buffer_unref(pooled);
  auto* second_parent = gst_buffer_new();
  g_assert_nonnull(gst_buffer_add_parent_buffer_meta(input, second_parent));
  gst_buffer_unref(second_parent);
  auto* batch = nvds_create_batch_meta(1);
  g_assert_nonnull(batch);
  batch->max_frames_in_batch = 1;
  auto* frame = nvds_acquire_frame_meta_from_pool(batch);
  frame->frame_num = 17;
  nvds_add_frame_meta_to_batch(batch, frame);
  auto* meta = gst_buffer_add_nvds_meta(input, batch, nullptr, nvds_batch_meta_copy_func, nvds_batch_meta_release_func);
  g_assert_nonnull(meta);
  meta->meta_type = NVDS_BATCH_GST_META;
  GST_BUFFER_PTS(input) = GST_SECOND;
  g_assert_cmpint(int(worker.ProcessBuffer(input)), ==, int(hm::BufferResult::Buffer_Async));

  std::vector<GstBuffer*> held;
  for (unsigned i = 0; i < (transform ? 2U : 1U); ++i) {
    auto* output = static_cast<GstBuffer*>(g_async_queue_timeout_pop(outputs, 5 * G_USEC_PER_SEC));
    g_assert_nonnull(output);
    held.push_back(output);
    g_assert_cmpuint(gst_buffer_get_n_meta(output, GST_PARENT_BUFFER_META_API_TYPE), ==, transform ? 0 : 2);
    const auto* output_batch = gst_buffer_get_nvds_batch_meta(output);
    g_assert_nonnull(output_batch);
    g_assert_cmpuint(output_batch->num_frames_in_batch, ==, 1);
    g_assert_cmpint(static_cast<NvDsFrameMeta*>(output_batch->frame_meta_list->data)->frame_num, ==, 17);
    g_assert_true((gst_buffer_peek_memory(output, 0) == original_memory) == !transform);
  }
  GstBufferPoolAcquireParams probe{};
  probe.flags = GST_BUFFER_POOL_ACQUIRE_FLAG_DONTWAIT;
  GstBuffer* next = nullptr;
  const auto while_held = gst_buffer_pool_acquire_buffer(upstream, &next, &probe);
  g_assert_cmpint(while_held, ==, transform ? GST_FLOW_OK : GST_FLOW_EOS);
  for (auto* output : held)
    gst_buffer_unref(output);
  if (!transform)
    g_assert_cmpint(gst_buffer_pool_acquire_buffer(upstream, &next, &probe), ==, GST_FLOW_OK);
  g_assert_true(gst_buffer_peek_memory(next, 0) == original_memory);
  gst_buffer_unref(next);
  worker.Shutdown();
  gst_buffer_pool_set_active(upstream, FALSE);
  gst_object_unref(upstream);
  gst_caps_unref(caps);
  gst_pad_unlink(source, sink);
  gst_pad_set_active(source, FALSE);
  gst_pad_set_active(sink, FALSE);
  gst_object_unref(sink);
  gst_object_unref(element);
  g_async_queue_unref(outputs);
}
} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  cudaStream_t stream = nullptr;
  g_assert_cmpint(cudaStreamCreate(&stream), ==, cudaSuccess);
  CheckLifetime(stream, true);
  CheckLifetime(stream, false);
  g_assert_cmpint(cudaStreamDestroy(stream), ==, cudaSuccess);
}
