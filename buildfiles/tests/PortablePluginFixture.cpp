#include <gst/gst.h>
#include <gstnvdsmeta.h>
#include <nvdsmeta.h>

#include "hstream/src/libs/gpu/Runtime.h"

// This plugin deliberately exercises both injected libraries without needing a GPU.
// Exporting the metadata type lets its host check that both use the same registry.
extern "C" GType hstream_fixture_meta_type() {
  return NVDS_META_API_TYPE;
}

static gboolean Initialize(GstPlugin*) {
  NvDsBatchMeta* batch = nvds_create_batch_meta(1);
  if (!batch)
    return FALSE;
  nvds_destroy_batch_meta(batch);
  return cudaGetErrorString(cudaSuccess) != nullptr && hstream_fixture_meta_type() != 0;
}

#define PACKAGE "hstream-test"
GST_PLUGIN_DEFINE(GST_VERSION_MAJOR, GST_VERSION_MINOR, portablefixture,
                  "Portable build-rule fixture", Initialize, "1.0", "LGPL", "hstream-test", "https://example.invalid")
