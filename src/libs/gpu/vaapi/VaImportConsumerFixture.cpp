#include "hstream/src/libs/gpu/vaapi/VaHipFrame.h"

extern "C" bool change_to_per_use() {
  return hm::gpu::SetVaImportMode(hm::gpu::VaImportMode::kPerUse).ok();
}
