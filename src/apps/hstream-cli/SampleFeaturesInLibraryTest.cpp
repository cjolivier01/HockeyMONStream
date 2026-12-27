// A program linked from pipeline_application_test_library holds NVIDIA's side of the sample
// features' seam.
//
// Nothing of the application names DeepStreamSampleFeatures.cpp: the side registers its table
// from a static object before main(). A program that is linked against the library's shared
// object gets every object of the library. A static link takes from an archive only the objects
// something names, so the library is linked whole (alwayslink in its rule). This source is built
// twice, once each way, and fails when the table is not there.

#include "src/apps/hstream-cli/SampleFeatureHooks.h"

#include <iostream>

int main() {
  const hm::application::SampleFeatureHooks* hooks = hm::application::RegisteredSampleFeatureHooks();
  if (!hooks) {
    std::cerr << "FAILED: no table of hooks is registered. This program was linked without NVIDIA's side of "
                 "SampleFeatureHooks.h: DeepStreamSampleFeatures.cpp is not among the library's sources, or the "
                 "library is not linked whole.\n";
    return 1;
  }
  const bool whole = hooks->reset_generation && hooks->configure_multi_uri_source && hooks->add_message_converter &&
      hooks->add_and_link_broker_sink && hooks->start_cloud_messages && hooks->destroy_smart_record &&
      hooks->stop_cloud_messages && hooks->element_message;
  if (!whole) {
    std::cerr << "FAILED: the registered table lacks a hook: NVIDIA's side registers all eight.\n";
    return 1;
  }
  return 0;
}
