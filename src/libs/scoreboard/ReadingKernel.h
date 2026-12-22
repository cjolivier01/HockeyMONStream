#pragma once
#include <cstdint>
#include "hstream/src/libs/gpu/VectorTypes.h"

namespace hm::scoreboard {
struct ReadingCell;
cudaError_t ClassifyCells(
    uchar4* board,
    bool red_only,
    int width,
    int height,
    const ReadingCell* cells,
    int cell_count,
    int8_t* result,
    cudaStream_t stream);
} // namespace hm::scoreboard
