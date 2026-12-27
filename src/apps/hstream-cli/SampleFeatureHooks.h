#pragma once

#include "deepstream_app.h"

#include <gst/gst.h>

// The optional features of the sample application that this product does not use: the SDK's
// custom messages (a stream added, a stream removed, a reconnect given up), nvmultiurisrcbin as
// the source, the converter of messages and the broker's sink, cloud-to-device messages, and
// smart record. deepstream_app.cpp names nothing of them. Where it used to do a feature's work it
// asks through one of the eight functions below, and a build that has the features registers what
// they call: NVIDIA's does, in DeepStreamSampleFeatures.cpp. With nothing registered each
// function does nothing and says that the step went well.
//
// docs/gpu-backend-one-application-plan.md, seam 9 and unit 13.
namespace hm::application {

// What a build that has the features registers: one function for each place deepstream_app.cpp
// asks from. A member that is null is a hook that is not registered. A hook may touch what it is
// handed and nothing else of the application.
//
// The seven hooks of create_pipeline() and destroy_pipeline() run on the thread that makes or
// destroys the pipeline: the application's main thread, or the worker of a seek that makes the
// whole pipeline again, while the bus watch is detached. One pipeline is made or destroyed at a
// time. element_message runs where the bus is dispatched: in the main loop's bus watch, or in
// dispatch_pending_pipeline_bus_messages() on the main thread.
struct SampleFeatureHooks {
  // From reset_pipeline_generation_state(), which create_pipeline() runs first and
  // destroy_pipeline() last: after the pipeline's own record in the context is cleared, before
  // the context's tables are. The hook forgets what it kept in the context for a generation.
  void (*reset_generation)(AppCtx* appCtx);

  // From create_pipeline(), for a configuration that asks for nvmultiurisrcbin, whether it lists
  // its sources or has the one group for all of them: after create_nvmultiurisrcbin_bin() has
  // made the source and, with the one group, the count of sources is set to one, before the
  // source is added to the pipeline. The hook gives the source element the configuration's values.
  void (*configure_multi_uri_source)(NvDsConfig* config, NvDsPipeline* pipeline);

  // From create_common_elements(), where at least one common element was made: after the
  // analytics probe is on the source pad of the last one, which is *src_elem, and before the
  // analytics tee is made. The hook may add an element to the pipeline behind *src_elem and make
  // it *src_elem. FALSE ends the pipeline's creation.
  gboolean (*add_message_converter)(NvDsConfig* config, NvDsPipeline* pipeline, GstElement** src_elem);

  // From create_pipeline(), after the common elements are made and before they are linked to
  // what follows them: the hook adds a sink of the first processing instance that takes its
  // input from the analytics tee. FALSE ends the pipeline's creation.
  gboolean (*add_and_link_broker_sink)(AppCtx* appCtx);

  // From create_pipeline(), as its last step that can fail: after performance measurement is
  // enabled, and before the pipeline's synchronous bus handler is installed, so that a start
  // which fails leaves the bus without one. FALSE ends the pipeline's creation, and
  // destroy_pipeline() then stops what was started.
  gboolean (*start_cloud_messages)(AppCtx* appCtx);

  // From destroy_pipeline(), under the application's lock and the teardown's watchdog, which ends
  // the process when the hook stalls: after the graceful stop and before destroy_pipeline()'s own
  // request for NULL. The graceful stop has asked a pipeline that ran for NULL by then, so the
  // hook finds the pipeline in NULL unless that change did not complete; a pipeline that never
  // ran has not left NULL. NVIDIA's hook also sets the source bin's count of sources to zero, in
  // every teardown, with smart record or without: for this one hook of the eight, a build that
  // registers nothing does not do what an NVIDIA launch without the feature does.
  void (*destroy_smart_record)(AppCtx* appCtx);

  // From destroy_pipeline(), after the pipeline is gone and before the generation's state is
  // reset.
  void (*stop_cloud_messages)(AppCtx* appCtx);

  // From bus_callback(), for an element message that the application's own handler did not take
  // and that is not a forced end of the stream. FALSE ends the bus watch, as bus_callback()
  // returning FALSE does; TRUE leaves it, whether or not the message was the hook's.
  gboolean (*element_message)(AppCtx* appCtx, GstMessage* message);
};

namespace sample_features_internal {
// Null, or what was registered. It is written before the first pipeline is made, by the thread
// that starts the process, and only read after that.
inline const SampleFeatureHooks* registered = nullptr;
} // namespace sample_features_internal

// Registers the hooks, which have to outlive every pipeline. Null registers none.
inline void RegisterSampleFeatureHooks(const SampleFeatureHooks* hooks) {
  sample_features_internal::registered = hooks;
}

inline const SampleFeatureHooks* RegisteredSampleFeatureHooks() {
  return sample_features_internal::registered;
}

// What deepstream_app.cpp calls, one for each hook, each from the place its hook's comment says.

inline void ResetSampleFeatureGeneration(AppCtx* appCtx) {
  const SampleFeatureHooks* hooks = RegisteredSampleFeatureHooks();
  if (hooks && hooks->reset_generation) {
    hooks->reset_generation(appCtx);
  }
}

inline void ConfigureMultiUriSource(NvDsConfig* config, NvDsPipeline* pipeline) {
  const SampleFeatureHooks* hooks = RegisteredSampleFeatureHooks();
  if (hooks && hooks->configure_multi_uri_source) {
    hooks->configure_multi_uri_source(config, pipeline);
  }
}

inline gboolean AddMessageConverter(NvDsConfig* config, NvDsPipeline* pipeline, GstElement** src_elem) {
  const SampleFeatureHooks* hooks = RegisteredSampleFeatureHooks();
  return !hooks || !hooks->add_message_converter || hooks->add_message_converter(config, pipeline, src_elem);
}

inline gboolean AddAndLinkBrokerSink(AppCtx* appCtx) {
  const SampleFeatureHooks* hooks = RegisteredSampleFeatureHooks();
  return !hooks || !hooks->add_and_link_broker_sink || hooks->add_and_link_broker_sink(appCtx);
}

inline gboolean StartCloudMessages(AppCtx* appCtx) {
  const SampleFeatureHooks* hooks = RegisteredSampleFeatureHooks();
  return !hooks || !hooks->start_cloud_messages || hooks->start_cloud_messages(appCtx);
}

inline void DestroySmartRecord(AppCtx* appCtx) {
  const SampleFeatureHooks* hooks = RegisteredSampleFeatureHooks();
  if (hooks && hooks->destroy_smart_record) {
    hooks->destroy_smart_record(appCtx);
  }
}

inline void StopCloudMessages(AppCtx* appCtx) {
  const SampleFeatureHooks* hooks = RegisteredSampleFeatureHooks();
  if (hooks && hooks->stop_cloud_messages) {
    hooks->stop_cloud_messages(appCtx);
  }
}

inline gboolean SampleFeatureElementMessage(AppCtx* appCtx, GstMessage* message) {
  const SampleFeatureHooks* hooks = RegisteredSampleFeatureHooks();
  return !hooks || !hooks->element_message || hooks->element_message(appCtx, message);
}

} // namespace hm::application
