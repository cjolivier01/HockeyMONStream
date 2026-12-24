#pragma once

#include <gst/gst.h>

#include <functional>
#include <memory>
#include <optional>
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
// when a selection has been saved, a game's first included.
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
  // stitched output the run is launched on. Both elements outlive the watch.
  // `opened`, where given, is called each time the selector opens, on the
  // cropper's thread and before the cropper prepares the page. It must not
  // wait for the graph, and it outlives the watch's last message.
  ScoreboardSelectionWatch(
      GstElement* graph,
      GstElement* cropper,
      std::string generation,
      std::function<void()> opened = {});
  ~ScoreboardSelectionWatch();
  ScoreboardSelectionWatch(const ScoreboardSelectionWatch&) = delete;
  ScoreboardSelectionWatch& operator=(const ScoreboardSelectionWatch&) = delete;

  // The selector is open: the cropper's worker waits for the operator, and
  // with it every pair behind the cropper.
  bool active() const;
  // The selector is open, or the cropper is to start a selection that has
  // not ended: one it was asked for, which it starts at its next picture, or
  // the one a game without chosen corners gets at its first. Until that has
  // ended anything that takes the cropper's process lock waits with it. The
  // cropper takes that lock, reads the game's configuration and saves a
  // missing snapshot before it says that a selection has begun, so only what
  // is known beforehand keeps a caller out of that wait.
  bool pending() const;
  // The cropper accepted `scoreboard-reselect`, and its next picture is of the
  // stitched output `generation`: the launch's, or the one a rotation during
  // the run has turned it to. Corners saved from here on are reported, and
  // kept for the run, for that output. The run turns no output while a
  // selection is pending.
  void Expect(std::string generation);
  // The launch has no chosen corners, so the cropper asks at its first
  // picture. Before the graph plays.
  void ExpectFirstPicture();
  // The first picture has left the cropper, with or without a selection: a
  // detached run asks nobody, and corners saved since the launch are taken.
  void FirstPictureLeft();
  // The corners of the newest saved selection that nobody has taken yet, as
  // the cropper wrote them: eight numbers. The run's own thread takes them at
  // its next turn and gives them to a stitcher that leaves the board untoned.
  // `output` is the stitched output that stitcher was last given, which is the
  // one it takes corners for: corners saved for another output, one a rotation
  // has since turned the run away from, are dropped and not returned. Empty
  // where none is waiting.
  std::optional<std::string> TakeSelected(const std::string& output);
  // Ends an open selection and refuses later ones: the cropper's
  // `cancel-pending-work`. For a run that drains, and for one that an abort
  // or a failure of the graph ends, whose own thread may be waiting on the
  // cropper. Any thread, any number of times; the property is set once.
  void Cancel();

 private:
  struct State;
  static GstBusSyncReply OnMessage(GstBus* bus, GstMessage* message, gpointer data);
  GstBus* bus_ = nullptr;
  std::shared_ptr<State> state_;
};
} // namespace hm::program
