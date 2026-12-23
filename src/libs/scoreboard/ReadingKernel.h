#pragma once
#include <cstdint>
#include "hstream/src/libs/gpu/VectorTypes.h"

namespace hm::scoreboard {
struct ReadingCell;
struct ClockRegistration;
// Writes one code and two strengths for each cell: `strength` holds each cell's
// strength in the light it is read by, then each cell's in the camera's. The
// scratch holds RegistrationScratch(registration) ints; its offset pairs and
// whether the game clock's lamps were found stay there for the caller.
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
    uint8_t* strength,
    cudaStream_t stream);
} // namespace hm::scoreboard
