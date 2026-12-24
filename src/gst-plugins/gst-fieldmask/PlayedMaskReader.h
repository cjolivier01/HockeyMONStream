#pragma once

#include "absl/status/status.h"

#include "hstream/src/gst-plugins/gst-fieldmask/dsfieldmask_lib.h"

namespace hm::fieldmask {

// Playback's reader of the saved rink mask, for the AMD mask element: prunes
// one stitched frame's detections with the mask saved for the frame's output
// and attaches the rink's geometry, as `DsFieldMaskProcessSavedFrame` does,
// and decides first which saved mask that is while the output can be turned
// during the run.
//
// A context holds one output's mask. A frame of that output takes it, whatever
// authorization the frame carries, and the game is not read. A frame of
// another output, and a context's first frame, load: a frame that carries a
// live authorization takes the mask saved for its generation, and a frame
// without one goes through `LoadPlayedMask`. Then the shared reader prunes
// with what the context holds.
//
// It is not in dsfieldmask_lib.cpp, where the reader it calls is. NVIDIA's
// plugin compiles that file and links that file's library whole, and code
// added to either changes functions NVIDIA runs without touching a line of
// them: the compiler lays the file's functions out again, and the linker gives
// the plugin the first copy it meets of each function a header defines. This
// source and the load's are a library of their own, which the AMD mask element
// and the reader's test link and no NVIDIA product does.
absl::Status ProcessPlayedFrame(NvDsFrameMeta* frame, DsFieldMaskCtx* context);

} // namespace hm::fieldmask
