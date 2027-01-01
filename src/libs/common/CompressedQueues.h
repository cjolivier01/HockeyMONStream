#pragma once

#include <gst/gst.h>

#include "absl/status/statusor.h"

namespace YAML {
class Node;
}

namespace hm::gst {
// Trivial values also carried by the C-style source and sink configurations.
struct ReadAhead {
  GstClockTime time;
  guint bytes;
  guint buffers;
};
struct ArchiveQueue {
  guint bytes;
  guint buffers;
};
struct CompressedQueues {
  ReadAhead input;
  ArchiveQueue output;
};
absl::StatusOr<CompressedQueues> ReadCompressedQueues(const YAML::Node& config);

// decodebin's compressed multiqueue or an explicit queue before a file decoder.
void ConfigureReadAhead(GstElement* element, ReadAhead limits);

// The bin already owns mux and sink. Buffer only finished container data.
// A sink that keeps the clock, its sync set before this call, is linked to
// the muxer directly: a stop would wait for a queue before it at that pace.
bool LinkArchiveWriter(GstBin* bin, GstElement* mux, GstElement* sink, ArchiveQueue limits);
} // namespace hm::gst
