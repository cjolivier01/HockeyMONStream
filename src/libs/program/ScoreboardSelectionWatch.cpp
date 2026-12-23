#include "hstream/src/libs/program/ScoreboardSelectionWatch.h"

#include <atomic>
#include <mutex>
#include <utility>

namespace hm::program {
// The handler's own state. The bus keeps it alive through a call that is
// still running when the watch goes, so it holds nothing of the watch.
struct ScoreboardSelectionWatch::State {
  GstElement* cropper;
  // The output a saved selection is reported for. The run's thread names it
  // with each request, and the cropper's thread reads it.
  std::mutex mutex;
  std::string generation;
  std::function<void()> opened;
  std::atomic<bool> active{false}, expected{false}, first{false}, cancelled{false};
};

ScoreboardSelectionWatch::ScoreboardSelectionWatch(
    GstElement* graph,
    GstElement* cropper,
    std::string generation,
    std::function<void()> opened)
    : state_(std::make_shared<State>()) {
  state_->cropper = cropper;
  state_->generation = std::move(generation);
  state_->opened = std::move(opened);
  if (!cropper)
    return;
  bus_ = gst_element_get_bus(graph);
  gst_bus_set_sync_handler(bus_, OnMessage, new std::shared_ptr<State>(state_), [](gpointer data) {
    delete static_cast<std::shared_ptr<State>*>(data);
  });
}

ScoreboardSelectionWatch::~ScoreboardSelectionWatch() {
  if (bus_) {
    gst_bus_set_sync_handler(bus_, nullptr, nullptr, nullptr);
    gst_object_unref(bus_);
  }
}

bool ScoreboardSelectionWatch::active() const {
  return state_->active.load(std::memory_order_acquire);
}

bool ScoreboardSelectionWatch::pending() const {
  return active() || state_->expected.load(std::memory_order_acquire) || state_->first.load(std::memory_order_acquire);
}

void ScoreboardSelectionWatch::Expect(std::string generation) {
  if (!state_->cropper || state_->cancelled.load(std::memory_order_acquire))
    return;
  {
    std::lock_guard lock(state_->mutex);
    state_->generation = std::move(generation);
  }
  state_->expected.store(true, std::memory_order_release);
}

void ScoreboardSelectionWatch::ExpectFirstPicture() {
  if (state_->cropper && !state_->cancelled.load(std::memory_order_acquire))
    state_->first.store(true, std::memory_order_release);
}

void ScoreboardSelectionWatch::FirstPictureLeft() {
  state_->first.store(false, std::memory_order_release);
}

void ScoreboardSelectionWatch::Cancel() {
  if (!state_->cropper || state_->cancelled.exchange(true, std::memory_order_acq_rel))
    return;
  // A cancelled cropper opens no selector, for a request or at its first
  // picture, and then posts no phase to end the wait for one.
  state_->expected.store(false, std::memory_order_release);
  state_->first.store(false, std::memory_order_release);
  g_object_set(state_->cropper, "cancel-pending-work", TRUE, nullptr);
}

GstBusSyncReply ScoreboardSelectionWatch::OnMessage(GstBus*, GstMessage* message, gpointer data) {
  auto& state = **static_cast<std::shared_ptr<State>*>(data);
  if (GST_MESSAGE_TYPE(message) != GST_MESSAGE_ELEMENT || GST_MESSAGE_SRC(message) != GST_OBJECT_CAST(state.cropper))
    return GST_BUS_PASS;
  const GstStructure* structure = gst_message_get_structure(message);
  gboolean active = FALSE;
  if (gst_structure_has_name(structure, "hstream-operator-selection-phase") &&
      gst_structure_get_boolean(structure, "active", &active)) {
    // The phase that ends is the one a request was waiting for where a
    // request was pending, and otherwise the one the cropper opened by itself
    // at its first picture. A request that reaches a game without corners
    // before its first picture is answered at that picture, and the first
    // picture's own page follows it there: that one is still owed.
    if (!active && !state.expected.exchange(false, std::memory_order_acq_rel))
      state.first.store(false, std::memory_order_release);
    state.active.store(active, std::memory_order_release);
    if (active && state.opened)
      state.opened();
  } else if (gst_structure_has_name(structure, "hstream-scoreboard-selected")) {
    // Corners the operator asked to choose again are saved. They are
    // coordinates in the stitched output the cropper's picture belongs to:
    // the record is the NVIDIA application's, and is given for this run's
    // output and no other.
    const char* generation = gst_structure_get_string(structure, "output-generation");
    bool ours = false;
    {
      std::lock_guard lock(state.mutex);
      ours = generation && !state.generation.empty() && state.generation == generation;
    }
    if (ours)
      g_print("HSTREAM_SCOREBOARD_SELECTION status=committed generation=%s\n", generation);
  }
  return GST_BUS_PASS;
}
} // namespace hm::program
