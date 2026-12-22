#pragma once

#include <gst/gst.h>

#include <memory>
#include <string>

namespace hm::program {
// What a running graph knows of the operator's scoreboard selection.
//
// The play cropper runs the selector on its output worker, holding its
// process lock, for as long as the operator takes: at the first picture of a
// game without saved corners, and when it is asked through
// `scoreboard-reselect`. No picture leaves the cropper meanwhile, so the graph
// behind it fills and stands still. The cropper says when that begins and ends
// with `hstream-operator-selection-phase`, and says `hstream-scoreboard-selected`
// when a selection it was asked for has been saved.
//
// This reads both messages where they are posted, on the cropper's thread, so
// it depends on no reader of the bus. It is the graph's one synchronous bus
// handler while it lives.
class ScoreboardSelectionWatch {
 public:
  // `graph` is the pipeline whose bus carries the messages and `cropper` the
  // element that posts them. A null cropper is a graph that selects nothing:
  // one without a Program path, or one whose scoreboard is a camera. Then
  // nothing is ever open and Cancel does nothing. `generation` names the
  // stitched output the run produces. Both elements outlive the watch.
  ScoreboardSelectionWatch(GstElement* graph, GstElement* cropper, std::string generation);
  ~ScoreboardSelectionWatch();
  ScoreboardSelectionWatch(const ScoreboardSelectionWatch&) = delete;
  ScoreboardSelectionWatch& operator=(const ScoreboardSelectionWatch&) = delete;

  // The selector is open: the cropper's worker waits for the operator, and
  // with it every pair behind the cropper.
  bool active() const;
  // The selector is open, or the cropper has been asked for a selection that
  // has not ended. The cropper starts one at its next picture, and until it
  // has ended anything that takes the cropper's process lock waits with it.
  bool pending() const;
  // The cropper accepted `scoreboard-reselect`.
  void Expect();
  // Ends an open selection and refuses later ones, for a run that drains: the
  // cropper's `cancel-pending-work`. Any thread, any number of times; the
  // property is set once. A graph that is taken down needs no call: the
  // cropper's own stop ends its selector.
  void Cancel();

 private:
  struct State;
  static GstBusSyncReply OnMessage(GstBus* bus, GstMessage* message, gpointer data);
  GstBus* bus_ = nullptr;
  std::shared_ptr<State> state_;
};
} // namespace hm::program
