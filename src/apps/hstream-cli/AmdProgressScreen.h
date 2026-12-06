#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include "TerminalProgressUi.h"
#include "hstream/src/libs/pipeline_controller/GstPropertyService.h"

namespace hm::program {
// What the terminal progress screen shows of an AMD Program run, in the
// NVIDIA application's rows: the output's frame rate with its average, the
// video's length, how much is done and left, the time left, the speed, the
// stage, and what the run reads and writes.
struct ProgressScreenRun {
  std::string game;
  int sinks = 0;
  bool audio = false;
};
struct ProgressScreenState {
  uint64_t position_ns = 0, horizon_ns = 0;
  // The time left at the measured speed, where the speed is known.
  std::optional<uint64_t> eta_ns;
  double speed = 0, fps = 0, average_fps = 0;
};

// The screen before the first pair: the game, and that the run is starting.
TerminalProgressSnapshot StartingProgressSnapshot(const ProgressScreenRun& run);
// The screen at one playback record.
TerminalProgressSnapshot ProgressSnapshot(const ProgressScreenRun& run, const ProgressScreenState& state);

// The screen's graph panel, from a graph's elements and links: one node for
// each element directly in the pipeline, an element inside a bin standing as
// that bin, and one edge for each pair of nodes that a link joins. A node's
// degree is the length of the longest path of edges that ends at it, and the
// nodes are in the order of their degrees, then of their names.
TerminalProgressGraphSnapshot ProgressGraphSnapshot(const pipeline::GstPipelineGraphInfo& graph);
} // namespace hm::program
