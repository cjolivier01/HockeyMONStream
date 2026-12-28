#include "hstream/src/gst-plugins/gst-scoreboard-observe/ScoreboardObserver.h"

// This source is linked into the executable and independently into the test plugin.
extern "C" bool register_test_observer() {
  return hm::scoreboard::Observer::Register();
}

extern "C" bool attach_test_board() {
  auto* buffer = gst_buffer_new();
  hm::scoreboard::BoardFrame frame{};
  frame.stream = cudaStreamLegacy;
  const bool attached = hm::scoreboard::AttachBoardFrame(buffer, frame);
  gst_buffer_unref(buffer);
  return attached;
}
