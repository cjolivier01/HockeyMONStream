#pragma once

#include <gst/gst.h>

#include <cstdint>
#include <optional>

#include "nvdsmeta.h"

namespace hm {

struct DecodedFrameSequence {
  guint source_id{0};
  uint64_t sequence{0};
  // Interned physical chapter URI and its PTS before playlist rebasing/seek synchronization.
  GQuark source_uri{0};
  GstClockTime source_pts{GST_CLOCK_TIME_NONE};
};

/**
 * Adds a decoder-output sequence number that survives nvvideoconvert and nvstreammux. The sequence starts at zero and
 * never resets at URI chapter boundaries.
 */
bool add_decoded_frame_sequence_meta(
    GstBuffer* buffer,
    guint source_id,
    uint64_t sequence,
    GQuark source_uri = 0,
    GstClockTime source_pts = GST_CLOCK_TIME_NONE);

/** Returns decoder-output sequence metadata directly from a pre-mux buffer, when present. */
std::optional<DecodedFrameSequence> decoded_frame_sequence(GstBuffer* buffer);

/** Returns the decoder-output sequence copied by nvstreammux into this frame's user metadata, when present. */
std::optional<DecodedFrameSequence> decoded_frame_sequence(const NvDsFrameMeta* frame_meta);

// Advance a private copy of a repeated frame's logical sequence. The physical
// chapter and its source PTS still identify the original decoded picture.
bool advance_decoded_frame_sequence(NvDsFrameMeta* frame, guint64 offset);

} // namespace hm
