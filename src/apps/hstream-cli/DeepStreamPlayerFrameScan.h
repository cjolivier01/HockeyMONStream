#pragma once

#include <memory>

#include "PlayerFrameScan.h"

struct _AppCtx;
typedef struct _AppCtx AppCtx;

namespace hm::pipeline {

// The DeepStream application's side of the player frame scan: its stitcher,
// its primary nvinfer detector and its ds-fieldmask stage, read from the
// application where the scan asks for them. Null for a null application.
std::shared_ptr<PlayerFrameScanGraph> DeepStreamPlayerFrameScanGraph(AppCtx* app);

} // namespace hm::pipeline
