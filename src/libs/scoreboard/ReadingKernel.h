#pragma once
#include <cstdint>
#include "hstream/src/libs/gpu/VectorTypes.h"

namespace hm::scoreboard {
struct ReadingCell;
struct ClockRegistration;
cudaError_t ClassifyCells(
    uchar4* board,
    bool red_only,
    int width,
    int height,
    const ReadingCell* cells,
    int cell_count,
    const ClockRegistration& registration,
    int* registration_scratch,
    int8_t* result,
    cudaStream_t stream);
} // namespace hm::scoreboard
