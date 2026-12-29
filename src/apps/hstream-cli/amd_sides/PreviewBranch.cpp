// Program's preview as a branch of an instance's sinks (PreviewBranch.h).
// docs/gpu-backend-one-application-plan.md, unit 28.
#include "src/apps/hstream-cli/amd_sides/PreviewBranch.h"

#include <atomic>
#include <utility>

namespace hm::application::amd {
namespace {

class Branch final : public ArchiveOutput {
 public:
  Branch(GstElement* channel, std::unique_ptr<PreviewOutput> output)
      : channel_(GST_ELEMENT(gst_object_ref(channel))), output_(std::move(output)) {
    LendPreviewOutput(channel_, output_.get());
  }
  ~Branch() override {
    // The channel lets go of the output first: no call of the channel's is in it when it goes.
    TakeBackPreviewOutput(channel_, output_.get(), ended_.load());
    output_.reset();
    gst_object_unref(channel_);
  }

  absl::Status Finish() override {
    const absl::Status drawn = output_->Finish();
    ended_.store(drawn.ok());
    return drawn;
  }
  void Cancel() override {
    output_->Cancel();
  }
  absl::StatusOr<bool> SetPaused(bool paused) override {
    // Through the channel, which also pauses the output where the pipeline waits in PAUSED: the output is
    // asked once for the two.
    return PauseLentPreviewOutput(channel_, paused);
  }

 private:
  GstElement* const channel_;
  std::unique_ptr<PreviewOutput> output_;
  // Whether the output's stream ended in order: what its window had drawn is final then.
  std::atomic<bool> ended_{false};
};
} // namespace

std::unique_ptr<ArchiveOutput> ProgramPreviewBranch(GstElement* channel, std::unique_ptr<PreviewOutput> output) {
  if (!channel || !output)
    return nullptr;
  return std::make_unique<Branch>(channel, std::move(output));
}

PreviewPictureTaken TakenByBoth(GstElement* channel, ArchivePictureTaken bin) {
  PreviewPictureTaken kept = channel ? PreviewChannelPictures(channel) : PreviewPictureTaken();
  return [kept = std::move(kept), bin = std::move(bin)](uint64_t sequence, GstClockTime timestamp) {
    if (kept)
      kept(sequence, timestamp);
    if (bin)
      bin(sequence, timestamp);
  };
}

} // namespace hm::application::amd
