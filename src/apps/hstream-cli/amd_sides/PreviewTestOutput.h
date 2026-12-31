#pragma once

#include <gst/gst.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "absl/status/statusor.h"
#include "hstream/src/libs/program/ProgramHandoffSink.h"
#include "src/apps/hstream-cli/amd_sides/PreviewChannel.h"

// A stand-in for a preview's output (PreviewChannel.h), for the tests of what stands in front of one: a
// channel, Program's branch of the sinks' bin, the launch's sinks. A test sets what the output answers and
// reads what was asked of it. No device is needed.
// docs/gpu-backend-one-application-plan.md, unit 28.
namespace hm::application::amd::preview_test {

// What a test sets for one stand-in output and reads of it. It outlives the output.
struct Controls {
  std::mutex mutex;
  // Every call that changes the output, in its order, as a line.
  std::vector<std::string> calls;
  // What the output answers.
  bool ready = false;
  absl::Status failure, visible, layers, muted, window, whole, seek, first_pair;
  // Set by a test: the output cannot say whether it is ready, or what its window drew.
  absl::Status cannot_say_ready, cannot_say_drawn;
  absl::StatusOr<bool> paused = true, resumed = true;
  // Set by a test: run on the thread that asks the output to pause (true) or to go on, before it answers.
  std::function<void(bool)> when_paused;
  // Set by a test: run on the thread that asks the output whether it is ready, before it answers.
  std::function<void()> when_asked_ready;
  // Set by a test: run on the output's own thread when it has read the stream's end, before the output
  // ends. The element it reads has said its end by then; until this returns the output has not ended, so
  // the sinks' bin keeps its branch's end back.
  std::function<void()> when_at_end;
  // Set by a test: run on the thread that asks the output to finish, once the output has finished and
  // before it answers. What the output says of itself from then on is what it says with all it was given
  // drawn.
  std::function<void()> when_finished;
  // Set by a test: asked on the output's own thread of each thing it reads, a picture or an event of the
  // stream, before the output takes it. A status that is not OK is what an output of the AMD launcher's
  // does where its own thread cannot go on (program/VaProgramBridge.cpp, Work): it ends the element it
  // reads with an error of that element's that says the status, or, for a cancelled status, as a cancelled
  // output ends it, with no error; and reads no more.
  std::function<absl::Status(GstMiniObject*)> when_read;
  // The output's thread has ended the element it reads for such a status, and whatever that element said
  // of it has been said.
  std::atomic<bool> ended_its_sink{false};
  absl::StatusOr<hm::program::PreviewFrameCapture> capture =
      absl::NotFoundError("GPU preview has not presented a frame");
  std::optional<hm::preview::CaptureMetadata> metadata;
  PreviewDraws drawn{};
  std::pair<int, int> size{1192, 670};
  GstClockTime paused_picture = GST_CLOCK_TIME_NONE;
  // What was asked of it.
  int readies = 0, failures_asked = 0, captures = 0, holds = 0;
  size_t capture_bytes = 0;
  bool finished = false, cancelled = false, destroyed = false;
  std::atomic<int> pictures{0};

  std::vector<std::string> Calls() {
    std::lock_guard<std::mutex> lock(mutex);
    return calls;
  }
  void Clear() {
    std::lock_guard<std::mutex> lock(mutex);
    calls.clear();
  }
  void Called(const std::string& call) {
    std::lock_guard<std::mutex> lock(mutex);
    calls.push_back(call);
  }
};

// An output of the test's own. With an element it reads that element as an output of the AMD launcher's
// reads the one its branch ends in, on a thread of its own, and says each picture it takes.
class StandIn final : public PreviewOutput {
 public:
  explicit StandIn(std::shared_ptr<Controls> controls, GstElement* handoff = nullptr, PreviewPictureTaken taken = {})
      : controls_(std::move(controls)),
        handoff_(handoff ? GST_ELEMENT(gst_object_ref(handoff)) : nullptr),
        taken_(std::move(taken)) {
    if (handoff_)
      thread_ = std::thread([this] { Read(); });
  }
  ~StandIn() override {
    Stop();
    if (thread_.joinable())
      thread_.join();
    if (handoff_)
      gst_object_unref(handoff_);
    std::lock_guard<std::mutex> lock(controls_->mutex);
    controls_->destroyed = true;
  }
  std::pair<int, int> Size() const override {
    std::lock_guard<std::mutex> lock(controls_->mutex);
    return controls_->size;
  }
  absl::Status SetVisible(bool visible, GstClockTime minimum_time) override {
    controls_->Called("visible " + std::to_string(visible) + " " + std::to_string(minimum_time));
    std::lock_guard<std::mutex> lock(controls_->mutex);
    return controls_->visible;
  }
  absl::StatusOr<bool> Ready() override {
    std::function<void()> first;
    {
      std::lock_guard<std::mutex> lock(controls_->mutex);
      first = controls_->when_asked_ready;
    }
    if (first)
      first();
    std::lock_guard<std::mutex> lock(controls_->mutex);
    ++controls_->readies;
    if (!controls_->cannot_say_ready.ok())
      return controls_->cannot_say_ready;
    return controls_->ready;
  }
  absl::Status Failure() override {
    std::lock_guard<std::mutex> lock(controls_->mutex);
    ++controls_->failures_asked;
    return controls_->failure;
  }
  absl::Status SetLayers(bool players, bool play, const PreviewRinkMask* rink, const std::string& record) override {
    controls_->Called(
        "layers " + std::to_string(players) + " " + std::to_string(play) + " " +
        (rink ? "mask " + rink->file + " of " + rink->generation + "/" + rink->authorization : std::string("no mask")) +
        " record '" + record + "'");
    std::lock_guard<std::mutex> lock(controls_->mutex);
    return controls_->layers;
  }
  absl::StatusOr<hm::program::PreviewFrameCapture> Capture(
      size_t maximum_bytes,
      std::optional<hm::preview::CaptureMetadata>* metadata) override {
    std::lock_guard<std::mutex> lock(controls_->mutex);
    ++controls_->captures;
    controls_->capture_bytes = maximum_bytes;
    if (metadata)
      *metadata = controls_->metadata;
    return controls_->capture;
  }
  absl::Status SetMuted(bool muted) override {
    controls_->Called("muted " + std::to_string(muted));
    std::lock_guard<std::mutex> lock(controls_->mutex);
    return controls_->muted;
  }
  absl::Status SetWindow(uintptr_t window) override {
    controls_->Called("window " + std::to_string(window));
    std::lock_guard<std::mutex> lock(controls_->mutex);
    return controls_->window;
  }
  absl::StatusOr<bool> SetPaused(bool paused) override {
    controls_->Called("paused " + std::to_string(paused));
    std::function<void(bool)> first;
    {
      std::lock_guard<std::mutex> lock(controls_->mutex);
      first = controls_->when_paused;
    }
    if (first)
      first(paused);
    std::lock_guard<std::mutex> lock(controls_->mutex);
    return paused ? controls_->paused : controls_->resumed;
  }
  GstClockTime PausedPicture() override {
    std::lock_guard<std::mutex> lock(controls_->mutex);
    ++controls_->holds;
    return controls_->paused_picture;
  }
  absl::StatusOr<PreviewDraws> Drawn() override {
    std::lock_guard<std::mutex> lock(controls_->mutex);
    if (!controls_->cannot_say_drawn.ok())
      return controls_->cannot_say_drawn;
    return controls_->drawn;
  }
  // The pictures it reads from here on are counted from 0 again, as an output of the launcher's counts
  // them behind a seek.
  absl::Status BeginSeek(uint32_t sequence) override {
    controls_->Called("seek " + std::to_string(sequence));
    again_.store(true);
    std::lock_guard<std::mutex> lock(controls_->mutex);
    return controls_->seek;
  }
  absl::Status SetFirstPair(GstClockTime first_pair) override {
    controls_->Called("first pair " + std::to_string(first_pair));
    std::lock_guard<std::mutex> lock(controls_->mutex);
    return controls_->first_pair;
  }
  absl::Status Finish() override {
    controls_->Called("finish");
    if (thread_.joinable())
      thread_.join();
    std::function<void()> then;
    {
      std::lock_guard<std::mutex> lock(controls_->mutex);
      then = controls_->when_finished;
    }
    if (then)
      then();
    std::lock_guard<std::mutex> lock(controls_->mutex);
    controls_->finished = true;
    return controls_->whole;
  }
  void Cancel() override {
    controls_->Called("cancel");
    {
      std::lock_guard<std::mutex> lock(controls_->mutex);
      controls_->cancelled = true;
    }
    Stop();
  }

 private:
  // Ends the reading, as a cancelled output of the launcher's ends it.
  void Stop() {
    if (!stopped_.exchange(true) && handoff_)
      hm::program::EndProgramHandoff(handoff_, GST_FLOW_FLUSHING);
  }

  void Read() {
    uint64_t sequence = 0;
    for (;;) {
      GstMiniObject* item = nullptr;
      const GstFlowReturn flow = hm::program::WaitProgramHandoff(handoff_, &item);
      if (item) {
        std::function<absl::Status(GstMiniObject*)> ask;
        {
          std::lock_guard<std::mutex> lock(controls_->mutex);
          ask = controls_->when_read;
        }
        if (const absl::Status read = ask ? ask(item) : absl::OkStatus(); !read.ok()) {
          gst_mini_object_unref(item);
          if (absl::IsCancelled(read))
            Stop();
          else if (!stopped_.exchange(true))
            hm::program::EndProgramHandoff(handoff_, GST_FLOW_ERROR, read.ToString().c_str());
          controls_->ended_its_sink.store(true);
          return;
        }
      }
      if (item && GST_IS_BUFFER(item)) {
        if (again_.exchange(false))
          sequence = 0;
        if (taken_)
          taken_(sequence, GST_BUFFER_PTS(GST_BUFFER_CAST(item)));
        ++sequence;
        ++controls_->pictures;
      }
      const bool end = item && GST_IS_EVENT(item) && GST_EVENT_TYPE(GST_EVENT_CAST(item)) == GST_EVENT_EOS;
      if (item)
        gst_mini_object_unref(item);
      if (end) {
        std::function<void()> first;
        {
          std::lock_guard<std::mutex> lock(controls_->mutex);
          first = controls_->when_at_end;
        }
        if (first)
          first();
        hm::program::EndProgramHandoff(handoff_, GST_FLOW_EOS);
        return;
      }
      if (!item && (flow != GST_FLOW_FLUSHING || stopped_.load()))
        return;
    }
  }

  const std::shared_ptr<Controls> controls_;
  GstElement* const handoff_;
  const PreviewPictureTaken taken_;
  std::atomic<bool> stopped_{false};
  // A seek began: the next picture is counted as the first.
  std::atomic<bool> again_{false};
  std::thread thread_;
};

} // namespace hm::application::amd::preview_test
