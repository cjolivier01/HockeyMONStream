// The application's own header on either backend: deepstream_app.h, with
// configurator.h behind it and the four headers the application's files take
// from NVIDIA's libraries, compiles with nothing of NVIDIA's sides among its
// dependencies.
#include "deepstream_app.h"

#include "hstream/src/apps/apps-common/DetectorPreprocessingCheck.h"
#include "hstream/src/apps/apps-common/EncoderDimensions.h"
#include "hstream/src/apps/apps-common/HmGpuPreview.h"
#include "src/apps/apps-common/FactoryTable.h"
#include "src/apps/int8-calib-builder/Bf16Engine.h"

#include <iostream>

// deepstream_app.h takes the analytics bin's header, and that library asks the
// factory table for its element. This program links no backend's side of the
// table and makes no element. It defines the entry so that it links, and
// nothing asks it. The definition is this test's and nobody's default: the
// application's entry is NVIDIA's, in
// src/apps/apps-common/DeepStreamFactoryTable.cpp, and the table has no other.
const char* hm::factories::PlayerAnalytics() {
  return "no-analytics-element-in-this-program";
}

// The structs the application holds by value: the context holds the other two.
static_assert(sizeof(AppCtx) > sizeof(NvDsPipeline) + sizeof(NvDsConfig));

int main() {
  std::cout << "AppCtx " << sizeof(AppCtx) << " bytes, NvDsPipeline " << sizeof(NvDsPipeline) << ", NvDsConfig "
            << sizeof(NvDsConfig) << '\n';
  return 0;
}
